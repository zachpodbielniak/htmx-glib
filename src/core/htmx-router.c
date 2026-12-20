/*
 * htmx-router.c - URL router implementation
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "htmx-router.h"
#include "htmx-path.h"
#include <string.h>
#include <gio/gio.h>

typedef struct {
	HtmxMethod        method;
	gchar            *pattern;
	GRegex           *regex;
	gchar           **param_names;
	gint              param_count;
	HtmxRouteCallback callback;
	gpointer          user_data;
	HtmxMiddleware   *middleware; /* nullable: wraps this route alone */
} Route;

typedef struct {
	gchar *url_prefix;
	gchar *directory;
} StaticRoute;

struct _HtmxRouter {
	GObject parent_instance;

	GList *routes;        /* List of Route* */
	GList *static_routes; /* List of StaticRoute* */
};

G_DEFINE_FINAL_TYPE(HtmxRouter, htmx_router, G_TYPE_OBJECT)

static void
route_free(Route *route)
{
	if (route == NULL) {
		return;
	}

	g_free(route->pattern);
	g_regex_unref(route->regex);
	g_strfreev(route->param_names);
	g_clear_object(&route->middleware);
	g_slice_free(Route, route);
}

static void
static_route_free(StaticRoute *route)
{
	if (route == NULL) {
		return;
	}

	g_free(route->url_prefix);
	g_free(route->directory);
	g_slice_free(StaticRoute, route);
}

/*
 * Convert a pattern like "/users/:id/posts/:post_id" to a regex
 */
static Route *
route_new(
	HtmxMethod        method,
	const gchar      *pattern,
	HtmxRouteCallback callback,
	gpointer          user_data
){
	Route *route;
	GString *regex_str;
	GPtrArray *params;
	const gchar *p;
	GError *error = NULL;

	route = g_slice_new0(Route);
	route->method = method;
	route->pattern = g_strdup(pattern);
	route->callback = callback;
	route->user_data = user_data;

	regex_str = g_string_new("^");
	params = g_ptr_array_new();

	p = pattern;
	while (*p != '\0') {
		if (*p == ':') {
			/* Parameter placeholder */
			const gchar *start = p + 1;
			const gchar *end = start;

			while (*end != '\0' && *end != '/') {
				end++;
			}

			g_ptr_array_add(params, g_strndup(start, end - start));
			g_string_append(regex_str, "([^/]+)");
			p = end;
		} else if (*p == '*') {
			/* Wildcard */
			g_string_append(regex_str, ".*");
			p++;
		} else {
			/* Literal character (escape regex special chars) */
			if (*p == '.' || *p == '?' || *p == '+' || *p == '[' || *p == ']' ||
			    *p == '(' || *p == ')' || *p == '{' || *p == '}' || *p == '^' ||
			    *p == '$' || *p == '|' || *p == '\\') {
				g_string_append_c(regex_str, '\\');
			}
			g_string_append_c(regex_str, *p);
			p++;
		}
	}

	g_string_append_c(regex_str, '$');

	route->regex = g_regex_new(regex_str->str, 0, 0, &error);
	if (route->regex == NULL) {
		g_warning("Failed to compile route regex: %s", error->message);
		g_error_free(error);
		route_free(route);
		g_string_free(regex_str, TRUE);
		g_ptr_array_free(params, TRUE);
		return NULL;
	}

	g_ptr_array_add(params, NULL);
	route->param_names = (gchar **)g_ptr_array_free(params, FALSE);
	route->param_count = g_strv_length(route->param_names);

	g_string_free(regex_str, TRUE);

	return route;
}

static void
htmx_router_finalize(GObject *object)
{
	HtmxRouter *self = HTMX_ROUTER(object);

	g_list_free_full(self->routes, (GDestroyNotify)route_free);
	g_list_free_full(self->static_routes, (GDestroyNotify)static_route_free);

	G_OBJECT_CLASS(htmx_router_parent_class)->finalize(object);
}

static void
htmx_router_class_init(HtmxRouterClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);

	object_class->finalize = htmx_router_finalize;
}

static void
htmx_router_init(HtmxRouter *self)
{
	self->routes = NULL;
	self->static_routes = NULL;
}

HtmxRouter *
htmx_router_new(void)
{
	return g_object_new(HTMX_TYPE_ROUTER, NULL);
}

void
htmx_router_add_route(
	HtmxRouter       *self,
	HtmxMethod        method,
	const gchar      *pattern,
	HtmxRouteCallback callback,
	gpointer          user_data
){
	htmx_router_add_route_full(self, method, pattern, NULL,
	                           callback, user_data);
}

void
htmx_router_add_route_full(
	HtmxRouter       *self,
	HtmxMethod        method,
	const gchar      *pattern,
	HtmxMiddleware   *middleware,
	HtmxRouteCallback callback,
	gpointer          user_data
){
	Route *route;

	g_return_if_fail(HTMX_IS_ROUTER(self));
	g_return_if_fail(pattern != NULL);
	g_return_if_fail(callback != NULL);

	/*
	 * HTMX_METHOD_UNKNOWN is what every unrecognised method parses to,
	 * so a route registered for it is a route every unrecognised method
	 * reaches at once -- the thing appending the member was meant to
	 * stop, rebuilt one call up.  Refused here rather than filtered in
	 * htmx_router_match(), so the caller hears about it.
	 */
	g_return_if_fail(method != HTMX_METHOD_UNKNOWN);
	g_return_if_fail(middleware == NULL || HTMX_IS_MIDDLEWARE(middleware));

	route = route_new(method, pattern, callback, user_data);
	if (route != NULL) {
		if (middleware != NULL) {
			route->middleware = g_object_ref(middleware);
		}
		self->routes = g_list_append(self->routes, route);
	}
}

void
htmx_router_get(
	HtmxRouter       *self,
	const gchar      *pattern,
	HtmxRouteCallback callback,
	gpointer          user_data
){
	htmx_router_add_route(self, HTMX_METHOD_GET, pattern, callback, user_data);
}

void
htmx_router_post(
	HtmxRouter       *self,
	const gchar      *pattern,
	HtmxRouteCallback callback,
	gpointer          user_data
){
	htmx_router_add_route(self, HTMX_METHOD_POST, pattern, callback, user_data);
}

void
htmx_router_put(
	HtmxRouter       *self,
	const gchar      *pattern,
	HtmxRouteCallback callback,
	gpointer          user_data
){
	htmx_router_add_route(self, HTMX_METHOD_PUT, pattern, callback, user_data);
}

void
htmx_router_patch(
	HtmxRouter       *self,
	const gchar      *pattern,
	HtmxRouteCallback callback,
	gpointer          user_data
){
	htmx_router_add_route(self, HTMX_METHOD_PATCH, pattern, callback, user_data);
}

void
htmx_router_delete(
	HtmxRouter       *self,
	const gchar      *pattern,
	HtmxRouteCallback callback,
	gpointer          user_data
){
	htmx_router_add_route(self, HTMX_METHOD_DELETE, pattern, callback, user_data);
}

void
htmx_router_serve_static(
	HtmxRouter  *self,
	const gchar *url_prefix,
	const gchar *directory
){
	StaticRoute *route;

	g_return_if_fail(HTMX_IS_ROUTER(self));
	g_return_if_fail(url_prefix != NULL);
	g_return_if_fail(directory != NULL);

	route = g_slice_new0(StaticRoute);
	route->url_prefix = g_strdup(url_prefix);
	route->directory = g_strdup(directory);

	self->static_routes = g_list_append(self->static_routes, route);
}

/*
 * Whether @path, once every ".." and "." is resolved, is still inside
 * @root -- htmx_path_is_inside(), which the template engine also uses.
 *
 * It lived here as a static function, which is why load_template() went
 * without it for as long as it did: the check was a property of this
 * call site rather than of the operation both perform.  Its own limit is
 * stated where it is now defined -- the canonicalisation is lexical, so
 * a symlink out of the tree is not what it catches.
 *
 * Nothing has reached this with a traversal in it -- libsoup normalises a
 * literal "../" out of the request path and answers an encoded one with
 * 400 -- but that is libsoup's guarantee rather than ours, made by a
 * version of it we do not pin, about a function whose whole job is
 * turning a request into a filename.  Measured against libsoup 3.6.6:
 * every traversal form tried was already stopped before this code ran.
 */

/*
 * Whether a request made with @request_method should be answered by a
 * route registered for @route_method.
 *
 * The only asymmetry is HEAD, which RFC 9110 section 9.3.2 defines as
 * identical to GET but for the content -- libsoup drops the body on the
 * way out, so a GET route answering a HEAD is the correct thing and not
 * a leak.  It was already the behaviour, arrived at by accident: the
 * method parser answered HTMX_METHOD_GET for every name it did not know,
 * so HEAD matched GET routes for the same reason FROB did.  Naming HEAD
 * keeps the half of that which was right.
 *
 * HTMX_METHOD_UNKNOWN matches nothing, including itself -- a route
 * cannot be registered for it, so the equality below can never be
 * reached with it on both sides.
 */
static gboolean
route_method_matches(HtmxMethod route_method, HtmxMethod request_method)
{
	if (route_method == request_method) {
		return TRUE;
	}

	return route_method == HTMX_METHOD_GET &&
	       request_method == HTMX_METHOD_HEAD;
}

/*
 * Try to serve a static file
 */
static HtmxResponse *
try_serve_static(HtmxRouter *self, const gchar *path)
{
	GList *l;

	for (l = self->static_routes; l != NULL; l = l->next) {
		StaticRoute *route = (StaticRoute *)l->data;

		if (g_str_has_prefix(path, route->url_prefix)) {
			g_autofree gchar *relative = NULL;
			g_autofree gchar *full_path = NULL;
			g_autofree gchar *content = NULL;
			const gchar *rel;
			gsize length;
			GError *error = NULL;

			relative = g_strdup(path + strlen(route->url_prefix));
			rel = relative;
			if (rel[0] == '/')
				rel++;

			full_path = g_build_filename(route->directory, rel, NULL);

			if (!htmx_path_is_inside(route->directory, full_path)) {
				g_warning("htmx: refusing %s: outside %s",
				          path, route->directory);
				return htmx_response_not_found();
			}

			if (g_file_get_contents(full_path, &content, &length, &error)) {
				g_autoptr(GBytes) bytes = NULL;
				HtmxResponse *response;
				const gchar *mime_type = "application/octet-stream";

				/* Detect MIME type */
				if (g_str_has_suffix(full_path, ".html")) {
					mime_type = "text/html";
				} else if (g_str_has_suffix(full_path, ".css")) {
					mime_type = "text/css";
				} else if (g_str_has_suffix(full_path, ".js")) {
					mime_type = "application/javascript";
				} else if (g_str_has_suffix(full_path, ".json")) {
					mime_type = "application/json";
				} else if (g_str_has_suffix(full_path, ".png")) {
					mime_type = "image/png";
				} else if (g_str_has_suffix(full_path, ".jpg") ||
				           g_str_has_suffix(full_path, ".jpeg")) {
					mime_type = "image/jpeg";
				} else if (g_str_has_suffix(full_path, ".svg")) {
					mime_type = "image/svg+xml";
				}

				/*
				 * Bytes, not a string.  This called
				 * htmx_response_new_with_content(), which
				 * g_strdup()s and is written out with
				 * strlen() -- so every binary file was
				 * truncated at its first NUL, which for a
				 * PNG is eight bytes in.  The length was
				 * read from g_file_get_contents() and
				 * thrown away, beside a MIME table that
				 * names image/png, image/jpeg and
				 * image/svg+xml.
				 */
				/*
				 * set_bytes() takes its own reference, so
				 * the one g_bytes_new_take() returned is
				 * ours to drop: passing it inline leaked
				 * every static file served, whole
				 * (VENTURE #836).
				 */
				bytes = g_bytes_new_take(g_steal_pointer(&content),
				                         length);
				response = htmx_response_new();
				htmx_response_set_bytes(response, bytes);
				htmx_response_set_content_type(response, mime_type);
				return response;
			}

			if (error != NULL) {
				g_error_free(error);
			}
		}
	}

	return NULL;
}

/*
 * The terminal step of a route's own middleware: the route itself.
 */
static void
route_terminal(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
){
	Route *route = (Route *)user_data;
	HtmxResponse *response;

	(void)next;
	(void)next_data;

	response = route->callback(htmx_context_get_request(context),
	                           htmx_context_get_params(context),
	                           route->user_data);
	if (response != NULL) {
		htmx_context_set_response(context, response);
	}
}

void
htmx_router_dispatch(
	HtmxRouter  *self,
	HtmxContext *context
){
	HtmxRequest *request;
	HtmxMethod method;
	const gchar *path;
	GHashTable *params;
	HtmxResponse *response;
	GList *l;

	g_return_if_fail(HTMX_IS_ROUTER(self));
	g_return_if_fail(HTMX_IS_CONTEXT(context));

	request = htmx_context_get_request(context);
	method = htmx_request_get_method(request);
	path = htmx_request_get_path(request);

	params = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

	/* Try dynamic routes first */
	for (l = self->routes; l != NULL; l = l->next) {
		Route *route = (Route *)l->data;
		GMatchInfo *match_info;

		if (!route_method_matches(route->method, method)) {
			continue;
		}

		if (g_regex_match(route->regex, path, 0, &match_info)) {
			gint i;

			/* Extract parameters */
			for (i = 0; i < route->param_count; i++) {
				gchar *value = g_match_info_fetch(match_info, i + 1);
				if (value != NULL) {
					g_hash_table_insert(params, g_strdup(route->param_names[i]), value);
				}
			}

			g_match_info_free(match_info);
			htmx_context_set_params(context, params);

			/* The server's context: what its middleware stored is here. */
			if (route->middleware != NULL) {
				htmx_middleware_run(route->middleware, context,
				                    route_terminal, route);
			} else {
				route_terminal(context, NULL, NULL, route);
			}
			return;
		}

		g_match_info_free(match_info);
	}

	/*
	 * Try static routes.  The same GET-or-HEAD question as above, asked
	 * of the same function: this gate was a bare `== HTMX_METHOD_GET`,
	 * so every unrecognised method was handed the file too.
	 */
	if (route_method_matches(HTMX_METHOD_GET, method)) {
		response = try_serve_static(self, path);
		if (response != NULL) {
			htmx_context_set_params(context, params);
			htmx_context_set_response(context, response);
			return;
		}
	}

	/* No match found */
	g_hash_table_unref(params);
}

/*
 * Through htmx_router_dispatch(), so a route's middleware -- a guard --
 * holds here too and not only behind the server.
 */
HtmxResponse *
htmx_router_match(
	HtmxRouter  *self,
	HtmxRequest *request,
	GHashTable **params
){
	g_autoptr(HtmxContext) context = NULL;
	HtmxResponse *response;
	GHashTable *matched;

	g_return_val_if_fail(HTMX_IS_ROUTER(self), NULL);
	g_return_val_if_fail(HTMX_IS_REQUEST(request), NULL);

	context = htmx_context_new(request);
	htmx_router_dispatch(self, context);

	response = htmx_context_get_response(context);
	matched = htmx_context_get_params(context);
	*params = (matched != NULL) ? g_hash_table_ref(matched) : NULL;

	return (response != NULL) ? g_object_ref(response) : NULL;
}
