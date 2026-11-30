/*
 * test-request.c - Decoding application/x-www-form-urlencoded
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A query string and a POST body are the same encoding, and only one of
 * the two readers knew it.  The '+' substitution was added to
 * parse_form_data(), with a careful comment about doing it before
 * unescaping so that a genuine plus sent as %2B survives -- and
 * parse_query_string(), which is what every GET form and every hx-get
 * goes through, was left as it was.  So ?q=a+b came back as the literal
 * "a+b" while q=a+b in a POST body came back as "a b", from the same
 * server, for the same form, depending on its method.
 */

#include <htmx-glib.h>
/* Not installed; the hash is checked directly. */
#include "core/htmx-str-hash-private.h"
#include <string.h>

static void
test_a_plus_in_a_query_is_a_space(void)
{
	g_autoptr(HtmxRequest) request =
		htmx_request_new_for_path(HTMX_METHOD_GET, "/s?q=a+b");

	g_assert_cmpstr(htmx_request_get_query_param(request, "q"), ==, "a b");
}

/*
 * And a plus that was meant survives, because the substitution happens
 * before the %XX unescaping rather than after it.  Doing it the other way
 * round turns every %2B into a space, which is the bug this ordering was
 * written to avoid and which no test had ever pinned.
 */
static void
test_an_escaped_plus_stays_a_plus(void)
{
	g_autoptr(HtmxRequest) request =
		htmx_request_new_for_path(HTMX_METHOD_GET,
		                          "/s?plus=%2B&both=a+%2Bb");

	g_assert_cmpstr(htmx_request_get_query_param(request, "plus"), ==, "+");
	g_assert_cmpstr(htmx_request_get_query_param(request, "both"), ==,
	                "a +b");
}

/* The key is encoded the same way as the value. */
static void
test_a_plus_in_a_key_is_a_space(void)
{
	g_autoptr(HtmxRequest) request =
		htmx_request_new_for_path(HTMX_METHOD_GET, "/s?first+name=ada");

	g_assert_cmpstr(htmx_request_get_query_param(request, "first name"),
	                ==, "ada");
	g_assert_null(htmx_request_get_query_param(request, "first+name"));
}

/* A percent-encoded space keeps working. */
static void
test_a_percent_twenty_is_still_a_space(void)
{
	g_autoptr(HtmxRequest) request =
		htmx_request_new_for_path(HTMX_METHOD_GET, "/s?q=a%20b");

	g_assert_cmpstr(htmx_request_get_query_param(request, "q"), ==, "a b");
}

/* ── The POST body, which is the half that already worked ────────── */

typedef struct {
	HtmxServer *server;
	GMainLoop  *loop;
	gchar      *seen;      /* the "q" the handler was given */
	gboolean    handler_ran;
	gboolean    middleware_ran;
	guint16     port;
} Fixture;

static HtmxResponse *
on_submit(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	Fixture *fix = user_data;

	(void)params;

	fix->handler_ran = TRUE;
	g_clear_pointer(&fix->seen, g_free);
	fix->seen = g_strdup(htmx_request_get_form_value(request, "q"));

	return htmx_response_new_with_content("<p>ok</p>");
}

static void
record_middleware(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
){
	Fixture *fix = (Fixture *)user_data;

	fix->middleware_ran = TRUE;
	next(context, next_data);
}

static void
fixture_set_up(Fixture *fix, gconstpointer user_data)
{
	g_autoptr(GError) error = NULL;
	GSList *uris;

	(void)user_data;

	fix->server = htmx_server_new();
	fix->loop = g_main_loop_new(NULL, FALSE);
	fix->seen = NULL;
	fix->handler_ran = FALSE;
	fix->middleware_ran = FALSE;

	htmx_server_use(fix->server, record_middleware, fix, NULL);

	htmx_router_post(htmx_server_get_router(fix->server), "/submit",
	                 on_submit, fix);

	g_assert_true(htmx_server_listen_on(fix->server, "127.0.0.1", 0,
	                                    &error));
	g_assert_no_error(error);

	uris = htmx_server_get_listen_uris(fix->server);
	g_assert_nonnull(uris);
	{
		g_autoptr(GUri) uri = g_uri_parse(uris->data,
		                                  SOUP_HTTP_URI_FLAGS, NULL);
		fix->port = (guint16)g_uri_get_port(uri);
	}
	g_slist_free_full(uris, g_free);
}

static void
fixture_tear_down(Fixture *fix, gconstpointer user_data)
{
	(void)user_data;

	htmx_server_stop(fix->server);
	g_clear_object(&fix->server);
	g_clear_pointer(&fix->loop, g_main_loop_unref);
	g_clear_pointer(&fix->seen, g_free);
}

static void
on_body_read(GObject *source, GAsyncResult *result, gpointer user_data)
{
	Fixture *fix = user_data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) bytes = NULL;

	bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result,
	                                          &error);
	(void)bytes;

	g_main_loop_quit(fix->loop);
}

/*
 * The POST path, unchanged: the substitution moved into the one function
 * both readers go through, so this is what says the move did not lose it.
 */
static void
test_a_plus_in_a_form_body_is_still_a_space(Fixture *fix,
                                            gconstpointer user_data)
{
	g_autoptr(SoupSession) session = soup_session_new();
	g_autoptr(SoupMessage) message = NULL;
	g_autofree gchar *url = NULL;
	g_autoptr(GBytes) body = NULL;

	(void)user_data;

	url = g_strdup_printf("http://127.0.0.1:%u/submit", fix->port);
	message = soup_message_new("POST", url);

	body = g_bytes_new_static("q=a+b&plus=%2B", strlen("q=a+b&plus=%2B"));
	soup_message_set_request_body_from_bytes(
		message, "application/x-www-form-urlencoded", body);

	soup_session_send_and_read_async(session, message, G_PRIORITY_DEFAULT,
	                                 NULL, on_body_read, fix);
	g_main_loop_run(fix->loop);

	g_assert_cmpstr(fix->seen, ==, "a b");
}

/* @n fields, the last of which is "q=a+b". */
static gchar *
fields_new(guint n)
{
	GString *text = g_string_new(NULL);
	guint i;

	for (i = 1; i < n; i++) {
		g_string_append_printf(text, "f%u=1&", i);
	}
	g_string_append(text, "q=a+b");

	return g_string_free(text, FALSE);
}

/* The limit itself is read, and one field past it reads none of them. */
static void
test_the_query_field_limit(void)
{
	g_autofree gchar *at = fields_new(HTMX_REQUEST_MAX_FIELDS);
	g_autofree gchar *past = fields_new(HTMX_REQUEST_MAX_FIELDS + 1);
	g_autofree gchar *at_path = g_strconcat("/s?", at, NULL);
	g_autofree gchar *past_path = g_strconcat("/s?", past, NULL);
	g_autoptr(HtmxRequest) ok = NULL;
	g_autoptr(HtmxRequest) refused = NULL;

	ok = htmx_request_new_for_path(HTMX_METHOD_GET, at_path);
	g_assert_false(htmx_request_has_too_many_fields(ok));
	g_assert_cmpuint(g_hash_table_size(htmx_request_get_query_params(ok)),
	                 ==, HTMX_REQUEST_MAX_FIELDS);

	refused = htmx_request_new_for_path(HTMX_METHOD_GET, past_path);
	g_assert_true(htmx_request_has_too_many_fields(refused));
	g_assert_cmpuint(
		g_hash_table_size(htmx_request_get_query_params(refused)), ==, 0);
}

/*
 * Over a socket: at the limit the handler has the form, past it the
 * server answers 413 and neither the middleware nor the handler runs.
 */
static void
test_the_body_field_limit(Fixture *fix, gconstpointer user_data)
{
	guint extra;

	(void)user_data;

	for (extra = 0; extra < 2; extra++) {
		g_autoptr(SoupSession) session = soup_session_new();
		g_autoptr(SoupMessage) message = NULL;
		g_autoptr(GBytes) body = NULL;
		g_autofree gchar *url = NULL;
		gchar *text = fields_new(HTMX_REQUEST_MAX_FIELDS + extra);

		fix->handler_ran = FALSE;
		fix->middleware_ran = FALSE;

		url = g_strdup_printf("http://127.0.0.1:%u/submit", fix->port);
		message = soup_message_new("POST", url);
		body = g_bytes_new_take(text, strlen(text));
		soup_message_set_request_body_from_bytes(
			message, "application/x-www-form-urlencoded", body);

		soup_session_send_and_read_async(session, message,
		                                 G_PRIORITY_DEFAULT, NULL,
		                                 on_body_read, fix);
		g_main_loop_run(fix->loop);

		g_assert_cmpuint(soup_message_get_status(message), ==,
		                 extra == 0 ? 200 : 413);
		g_assert_true(fix->handler_ran == (extra == 0));
		g_assert_true(fix->middleware_ran == (extra == 0));
		if (extra == 0) {
			g_assert_cmpstr(fix->seen, ==, "a b");
		}
	}
}

/*
 * The vectors published with SipHash-2-4: key 00..0f, message 00..(n-1).
 * The lengths are an empty message, a partial word, one whole word, and
 * the fifteen bytes the paper works through.
 */
static void
test_siphash_vectors(void)
{
	static const struct {
		gsize   length;
		guint64 hash;
	} vectors[] = {
		{ 0,  G_GUINT64_CONSTANT(0x726fdb47dd0e0e31) },
		{ 1,  G_GUINT64_CONSTANT(0x74f839c593dc67fd) },
		{ 8,  G_GUINT64_CONSTANT(0x93f5f5799a932462) },
		{ 15, G_GUINT64_CONSTANT(0xa129ca6149be45e5) }
	};
	guint8 message[16];
	gsize i;

	for (i = 0; i < sizeof(message); i++) {
		message[i] = (guint8)i;
	}

	for (i = 0; i < G_N_ELEMENTS(vectors); i++) {
		g_assert_cmphex(
			htmx_siphash24(message, vectors[i].length,
			               G_GUINT64_CONSTANT(0x0706050403020100),
			               G_GUINT64_CONSTANT(0x0f0e0d0c0b0a0908)),
			==, vectors[i].hash);
	}
}

/*
 * "Ez" and "FY" are one value to djb2, and so is every string of the same
 * number of either: 4096 names g_str_hash() cannot tell apart.  A keyed
 * hash spreads them.  The bound is loose because a 32-bit value may
 * collide by chance; not timed, because a clock is not a test.
 */
static void
test_colliding_names_do_not_collide(void)
{
	g_autoptr(GHashTable) hashes = g_hash_table_new(g_direct_hash,
	                                                g_direct_equal);
	guint reference = 0;
	guint i;
	guint bit;

	for (i = 0; i < 4096; i++) {
		gchar name[25];

		for (bit = 0; bit < 12; bit++) {
			memcpy(name + bit * 2, ((i >> bit) & 1) ? "Ez" : "FY", 2);
		}
		name[24] = '\0';

		if (i == 0) {
			reference = g_str_hash(name);
		}
		g_assert_cmpuint(g_str_hash(name), ==, reference);
		g_hash_table_add(hashes, GUINT_TO_POINTER(htmx_str_hash(name)));
	}

	g_assert_cmpuint(g_hash_table_size(hashes), >, 4080);
}

/*
 * A GHashTable does not say which hash it uses, but its order does: two
 * tables given the same names in the same order iterate alike only when
 * they hash alike.  So this is what says @table uses htmx_str_hash().
 */
static void
assert_keyed_order(
	GHashTable *table,
	guint       n_names
){
	g_autoptr(GHashTable) reference = g_hash_table_new_full(
		htmx_str_hash, g_str_equal, g_free, g_free);
	GHashTableIter left;
	GHashTableIter right;
	gpointer left_key;
	gpointer right_key;
	guint i;

	for (i = 0; i < n_names; i++) {
		g_hash_table_insert(reference, g_strdup_printf("f%u", i),
		                    g_strdup("v"));
	}

	g_assert_cmpuint(g_hash_table_size(table), ==, n_names);

	g_hash_table_iter_init(&left, table);
	g_hash_table_iter_init(&right, reference);
	while (g_hash_table_iter_next(&right, &right_key, NULL)) {
		g_assert_true(g_hash_table_iter_next(&left, &left_key, NULL));
		g_assert_cmpstr((const gchar *)left_key, ==,
		                (const gchar *)right_key);
	}
}

/* The reader's table, query string and body alike, uses the keyed hash. */
static void
test_the_fields_are_hashed_with_a_key(void)
{
	GString *path = g_string_new("/s?");
	g_autofree gchar *text = NULL;
	g_autoptr(HtmxRequest) request = NULL;
	guint i;

	for (i = 0; i < 200; i++) {
		g_string_append_printf(path, "%sf%u=v", i > 0 ? "&" : "", i);
	}
	text = g_string_free(path, FALSE);

	request = htmx_request_new_for_path(HTMX_METHOD_GET, text);
	assert_keyed_order(htmx_request_get_query_params(request), 200);
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/request/a-plus-in-a-query-is-a-space",
	                test_a_plus_in_a_query_is_a_space);
	g_test_add_func("/request/an-escaped-plus-stays-a-plus",
	                test_an_escaped_plus_stays_a_plus);
	g_test_add_func("/request/a-plus-in-a-key-is-a-space",
	                test_a_plus_in_a_key_is_a_space);
	g_test_add_func("/request/a-percent-twenty-is-still-a-space",
	                test_a_percent_twenty_is_still_a_space);
	g_test_add("/request/a-plus-in-a-form-body-is-still-a-space",
	           Fixture, NULL, fixture_set_up,
	           test_a_plus_in_a_form_body_is_still_a_space,
	           fixture_tear_down);

	g_test_add_func("/request/the-query-field-limit",
	                test_the_query_field_limit);
	g_test_add("/request/the-body-field-limit",
	           Fixture, NULL, fixture_set_up,
	           test_the_body_field_limit, fixture_tear_down);
	g_test_add_func("/request/siphash-vectors", test_siphash_vectors);
	g_test_add_func("/request/colliding-names-do-not-collide",
	                test_colliding_names_do_not_collide);

	g_test_add_func("/request/the-fields-are-hashed-with-a-key",
	                test_the_fields_are_hashed_with_a_key);

	return g_test_run();
}
