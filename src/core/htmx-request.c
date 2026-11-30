/*
 * htmx-request.c - Parsed HTMX request implementation
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "htmx-request.h"
#include "htmx-error.h"
#include "htmx-secret.h"
#include "htmx-str-hash-private.h"
#include <json-glib/json-glib.h>
#include <string.h>

struct _HtmxRequest {
	GObject parent_instance;

	SoupServerMessage  *message;       /* The underlying soup message */
	HtmxMethod          method;        /* Parsed HTTP method */
	gchar              *path;          /* Request path */
	gchar              *query;         /* Query string */
	GHashTable         *query_params;  /* Parsed query parameters */
	HtmxRequestHeaders *htmx_headers;  /* Parsed HTMX headers */
	const gchar        *body;          /* body_bytes read as a C string */
	GBytes             *body_bytes;    /* Request body, wiped when freed */
	GHashTable         *form_data;     /* Parsed form data */
	gchar              *content_type;  /* Content-Type header */
	gboolean            too_many_fields; /* A reader refused its input */
};

G_DEFINE_FINAL_TYPE(HtmxRequest, htmx_request, G_TYPE_OBJECT)

/*
 * Parse an application/x-www-form-urlencoded string into a hash table.
 *
 * Both readers come here: a URL's query string and a POST body in that
 * media type are the same encoding, and the difference between them is
 * where they arrive, not how they are written.  The '+' substitution
 * below used to live in a separate parse_form_data() that wrapped this
 * function, so a GET form and an hx-get -- which produce exactly this
 * encoding in the query -- came back with literal '+' characters where
 * the spaces were, while the same form submitted as a POST came back
 * correct.  Two spellings of one rule, and only one of them had it.
 *
 * More than HTMX_REQUEST_MAX_FIELDS fields sets @too_many and leaves the
 * table empty.  A prefix of the fields would be worse than none: a handler
 * cannot tell it from a form that was submitted that way.
 */
static GHashTable *
parse_query_string(
	const gchar *query,
	gboolean    *too_many
){
	GHashTable *params;
	g_autofree gchar *decoded = NULL;
	g_auto(GStrv) pairs = NULL;
	const gchar *amp;
	gchar *p;
	gint i;
	guint n_fields = 1;

	/*
	 * Freed through htmx_secret_free(): a POST body comes through here,
	 * and a login form's password is one of its values.  The query string
	 * shares the reader, and a token in a URL is no less a secret.
	 *
	 * Hashed with htmx_str_hash(): the names are the client's, and
	 * g_str_hash() has no seed, so a body of names that all collide can
	 * be written in advance and costs the square of its field count.
	 */
	params = g_hash_table_new_full(htmx_str_hash, g_str_equal,
	                               htmx_secret_free, htmx_secret_free);

	if (query == NULL || query[0] == '\0') {
		return params;
	}

	/* Counted before anything is copied, so a refusal allocates nothing. */
	for (amp = strchr(query, '&'); amp != NULL; amp = strchr(amp + 1, '&')) {
		if (++n_fields > HTMX_REQUEST_MAX_FIELDS) {
			*too_many = TRUE;
			return params;
		}
	}

	/*
	 * In this encoding a '+' means a space.  Substituted BEFORE the %XX
	 * unescaping below, so a genuine plus sent as %2B still decodes to
	 * '+' rather than being turned into a space -- the other order
	 * cannot tell the two apart, because by then they are both '+'.
	 *
	 * Whole-string rather than per-field: neither separator this is
	 * split on, '&' or '=', can be a '+'.
	 */
	decoded = g_strdup(query);
	for (p = decoded; *p != '\0'; p++) {
		if (*p == '+') {
			*p = ' ';
		}
	}

	pairs = g_strsplit(decoded, "&", -1);
	for (i = 0; pairs[i] != NULL; i++) {
		gchar *eq;
		gchar *key;
		gchar *value;

		eq = strchr(pairs[i], '=');
		if (eq != NULL) {
			key = g_uri_unescape_segment(pairs[i], eq, NULL);
			value = g_uri_unescape_string(eq + 1, NULL);
		} else {
			key = g_uri_unescape_string(pairs[i], NULL);
			value = g_strdup("");
		}

		if (key != NULL) {
			g_hash_table_insert(params, key, value != NULL ? value : g_strdup(""));
		} else {
			htmx_secret_free(value);
		}

		/* The still-escaped pair is the same secret in another spelling. */
		htmx_secret_wipe(pairs[i], strlen(pairs[i]));
	}

	/* So is the '+'-substituted whole; the split copied it, not moved it. */
	htmx_secret_wipe(decoded, strlen(decoded));

	return params;
}

/*
 * Parse HTMX headers from message
 */
static HtmxRequestHeaders *
parse_htmx_headers(SoupServerMessage *message)
{
	HtmxRequestHeaders *headers;
	SoupMessageHeaders *msg_headers;
	const gchar *value;

	headers = htmx_request_headers_new();
	msg_headers = soup_server_message_get_request_headers(message);

	/* HX-Request */
	value = soup_message_headers_get_one(msg_headers, "HX-Request");
	headers->is_htmx_request = (value != NULL && g_ascii_strcasecmp(value, "true") == 0);

	/* HX-Boosted */
	value = soup_message_headers_get_one(msg_headers, "HX-Boosted");
	headers->is_boosted = (value != NULL && g_ascii_strcasecmp(value, "true") == 0);

	/* HX-History-Restore-Request */
	value = soup_message_headers_get_one(msg_headers, "HX-History-Restore-Request");
	headers->is_history_restore = (value != NULL && g_ascii_strcasecmp(value, "true") == 0);

	/* HX-Current-URL */
	value = soup_message_headers_get_one(msg_headers, "HX-Current-URL");
	headers->current_url = g_strdup(value);

	/* HX-Trigger */
	value = soup_message_headers_get_one(msg_headers, "HX-Trigger");
	headers->trigger_id = g_strdup(value);

	/* HX-Trigger-Name */
	value = soup_message_headers_get_one(msg_headers, "HX-Trigger-Name");
	headers->trigger_name = g_strdup(value);

	/* HX-Target */
	value = soup_message_headers_get_one(msg_headers, "HX-Target");
	headers->target_id = g_strdup(value);

	/* HX-Prompt */
	value = soup_message_headers_get_one(msg_headers, "HX-Prompt");
	headers->prompt_response = g_strdup(value);

	return headers;
}

/*
 * Object finalization
 */
static void
htmx_request_finalize(GObject *object)
{
	HtmxRequest *self = HTMX_REQUEST(object);

	g_clear_object(&self->message);
	g_clear_pointer(&self->path, g_free);
	g_clear_pointer(&self->query, g_free);
	g_clear_pointer(&self->query_params, g_hash_table_unref);
	g_clear_pointer(&self->htmx_headers, htmx_request_headers_free);
	/* body points into body_bytes, whose storage wipes itself. */
	self->body = NULL;
	g_clear_pointer(&self->body_bytes, g_bytes_unref);
	g_clear_pointer(&self->form_data, g_hash_table_unref);
	g_clear_pointer(&self->content_type, g_free);

	G_OBJECT_CLASS(htmx_request_parent_class)->finalize(object);
}

/*
 * Class initialization
 */
static void
htmx_request_class_init(HtmxRequestClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);

	object_class->finalize = htmx_request_finalize;
}

/*
 * Instance initialization
 */
static void
htmx_request_init(HtmxRequest *self)
{
	self->message = NULL;
	self->method = HTMX_METHOD_GET;
	self->path = NULL;
	self->query = NULL;
	self->query_params = NULL;
	self->htmx_headers = NULL;
	self->body = NULL;
	self->body_bytes = NULL;
	self->form_data = NULL;
	self->content_type = NULL;
	self->too_many_fields = FALSE;
}

/*
 * Create a new request from a SoupServerMessage
 */
HtmxRequest *
htmx_request_new_for_path(HtmxMethod method, const gchar *path)
{
	HtmxRequest *self;
	const gchar *question;

	g_return_val_if_fail(path != NULL, NULL);

	self = g_object_new(HTMX_TYPE_REQUEST, NULL);
	self->method = method;

	question = strchr(path, '?');

	if (question != NULL) {
		self->path = g_strndup(path, (gsize)(question - path));
		self->query = g_strdup(question + 1);
	} else {
		self->path = g_strdup(path);
		self->query = NULL;
	}

	self->query_params = parse_query_string(self->query,
	                                        &self->too_many_fields);
	self->htmx_headers = htmx_request_headers_new();

	return self;
}

HtmxRequest *
htmx_request_new_from_message(SoupServerMessage *message)
{
	HtmxRequest *self;
	GUri *uri;
	const gchar *method_str;
	SoupMessageHeaders *headers;
	SoupMessageBody *body;

	g_return_val_if_fail(SOUP_IS_SERVER_MESSAGE(message), NULL);

	self = g_object_new(HTMX_TYPE_REQUEST, NULL);
	self->message = g_object_ref(message);

	/*
	 * htmx_method_from_string(), which answers HTMX_METHOD_UNKNOWN for a
	 * name it does not have.  There was a parse_method() here that
	 * repeated the same five comparisons and ended `return
	 * HTMX_METHOD_GET`, so `FROB /page` arrived at the router as a GET:
	 * it matched GET routes, it was served static files, and
	 * htmx_request_get_method() reported GET to everything downstream
	 * with nothing to distinguish it from a real one.  The CSRF
	 * middleware's fail-open was one consequence of that and was fixed
	 * where the wait was, by reading the method string; this is the
	 * value itself.
	 */
	method_str = soup_server_message_get_method(message);
	self->method = htmx_method_from_string(method_str);

	/* Parse URI */
	uri = soup_server_message_get_uri(message);
	self->path = g_strdup(g_uri_get_path(uri));
	self->query = g_strdup(g_uri_get_query(uri));
	self->query_params = parse_query_string(self->query,
	                                        &self->too_many_fields);

	/* Parse HTMX headers */
	self->htmx_headers = parse_htmx_headers(message);

	/*
	 * Get Content-Type. The raw header, not
	 * soup_message_headers_get_content_type(): that accessor strips the
	 * parameters, and for multipart/form-data the boundary parameter IS
	 * the payload framing -- htmx_uploaded_file_parse_multipart() cannot
	 * parse a body whose boundary was thrown away here. Prefix checks on
	 * the media type work unchanged either way.
	 */
	headers = soup_server_message_get_request_headers(message);
	self->content_type = g_strdup(soup_message_headers_get_one(headers,
	                                                           "Content-Type"));

	/* Get body */
	body = soup_server_message_get_request_body(message);
	if (body != NULL && body->length > 0) {
		/*
		 * One copy, not two, and one that wipes itself.  This used to be
		 * g_bytes_new() plus g_strndup() -- two plaintext copies of every
		 * body, a login form's password included, both handed back to
		 * the allocator uncleared.  htmx_secret_bytes_new() NUL-terminates
		 * its storage, so the string view is the same memory and reads
		 * exactly as g_strndup()'s did: up to the first NUL.  A caller
		 * holding a reference to the bytes keeps them alive, and the wipe
		 * happens when the last reference goes.
		 *
		 * libsoup's own copy of the body (its chunks, and the flattened
		 * buffer) is wiped by the server when the request finishes;
		 * see htmx_secret_wipe_message_body().
		 */
		self->body_bytes = htmx_secret_bytes_new(body->data, (gsize)body->length);
		self->body = (const gchar *)g_bytes_get_data(self->body_bytes, NULL);

		/* Parse form data if applicable */
		if (self->content_type != NULL &&
		    g_str_has_prefix(self->content_type, "application/x-www-form-urlencoded")) {
			/*
			 * The same reader as the query string, because it is
			 * the same encoding.  There was a parse_form_data()
			 * here that differed from it by one substitution,
			 * which is how the query string came to be missing
			 * that substitution.
			 */
			self->form_data = parse_query_string(self->body,
			                                     &self->too_many_fields);
		} else {
			self->form_data = parse_query_string(NULL, &self->too_many_fields);
		}
	} else {
		self->form_data = parse_query_string(NULL, &self->too_many_fields);
	}

	return self;
}

/*
 * Get the underlying SoupServerMessage
 */
SoupServerMessage *
htmx_request_get_message(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	return self->message;
}

/*
 * Get the HTTP method
 */
HtmxMethod
htmx_request_get_method(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), HTMX_METHOD_GET);

	return self->method;
}

/*
 * Get the request path
 */
const gchar *
htmx_request_get_path(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	return self->path;
}

/*
 * Get the query string
 */
const gchar *
htmx_request_get_query(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	return self->query;
}

/*
 * Get query parameters
 */
GHashTable *
htmx_request_get_query_params(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	return self->query_params;
}

/*
 * Get a specific query parameter
 */
const gchar *
htmx_request_get_query_param(
	HtmxRequest *self,
	const gchar *name
){
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);
	g_return_val_if_fail(name != NULL, NULL);

	return g_hash_table_lookup(self->query_params, name);
}

/*
 * Get HTMX headers
 */
HtmxRequestHeaders *
htmx_request_get_headers(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	return self->htmx_headers;
}

/*
 * Check if this is an HTMX request
 */
gboolean
htmx_request_is_htmx(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), FALSE);

	return htmx_request_headers_is_htmx_request(self->htmx_headers);
}

/*
 * Check if this is a boosted request
 */
gboolean
htmx_request_is_boosted(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), FALSE);

	return htmx_request_headers_is_boosted(self->htmx_headers);
}

/*
 * Get the trigger element ID
 */
const gchar *
htmx_request_get_trigger_id(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	return htmx_request_headers_get_trigger_id(self->htmx_headers);
}

/*
 * Get the target element ID
 */
const gchar *
htmx_request_get_target_id(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	return htmx_request_headers_get_target_id(self->htmx_headers);
}

/*
 * Get the request body as string
 */
const gchar *
htmx_request_get_body(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	return self->body;
}

/*
 * Get the request body as bytes
 */
GBytes *
htmx_request_get_body_bytes(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	return self->body_bytes;
}

/*
 * Get form data
 */
GHashTable *
htmx_request_get_form_data(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	return self->form_data;
}

/*
 * Get a specific form value
 */
const gchar *
htmx_request_get_form_value(
	HtmxRequest *self,
	const gchar *name
){
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);
	g_return_val_if_fail(name != NULL, NULL);

	return g_hash_table_lookup(self->form_data, name);
}

/*
 * Get the request body as JSON
 */
JsonNode *
htmx_request_get_json(
	HtmxRequest *self,
	GError     **error
){
	g_autoptr(JsonParser) parser = NULL;

	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	if (self->body == NULL || self->body[0] == '\0') {
		g_set_error(error, HTMX_ERROR, HTMX_ERROR_INVALID_REQUEST,
		            "Request body is empty");
		return NULL;
	}

	parser = json_parser_new();
	if (!json_parser_load_from_data(parser, self->body, -1, error)) {
		return NULL;
	}

	return json_node_ref(json_parser_get_root(parser));
}

/*
 * Get the Content-Type header
 */
const gchar *
htmx_request_get_content_type(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), NULL);

	return self->content_type;
}

/*
 * Whether a reader refused its input for having too many fields
 */
gboolean
htmx_request_has_too_many_fields(HtmxRequest *self)
{
	g_return_val_if_fail(HTMX_IS_REQUEST(self), FALSE);

	return self->too_many_fields;
}
