/*
 * test-route-middleware.c - Middleware that wraps one route
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * htmx_server_use() wraps every request; a concern of one route --
 * "signed in" -- had nowhere to go but inside the handler.
 */

#include <htmx-glib.h>

static HtmxResponse *
on_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	GString *trace = user_data;
	(void)request;

	g_string_append_printf(trace, "handler(%s) ",
	                       (const gchar *)g_hash_table_lookup(params, "id"));
	return htmx_response_new_with_content("page");
}

/* Writes its name around next(), and what an outer layer stored. */
static void
mw_trace(HtmxContext *context, HtmxMiddlewareNext next, gpointer next_data,
         gpointer user_data)
{
	GString *trace = user_data;
	const gchar *outer = htmx_context_get_data(context, "outer");

	g_string_append_printf(trace, "in(%s) ", outer != NULL ? outer : "-");
	next(context, next_data);
	g_string_append(trace, "out ");
}

static void
mw_refuse(HtmxContext *context, HtmxMiddlewareNext next, gpointer next_data,
          gpointer user_data)
{
	HtmxResponse *refused = htmx_response_new();
	(void)next;
	(void)next_data;
	(void)user_data;

	htmx_response_set_status(refused, 401);
	htmx_context_set_response(context, refused);
}

/*
 * Through the server's terminal step, on a context an outer layer has
 * already written to: the route's middleware sees it, the plain route
 * is not wrapped.
 */
static void
test_wraps_its_route_on_the_outer_context(void)
{
	g_autoptr(HtmxRouter) router = htmx_router_new();
	g_autoptr(HtmxMiddleware) mw = htmx_middleware_new();
	g_autoptr(GString) trace = g_string_new(NULL);
	const gchar *paths[] = { "/wrapped/3", "/plain/4" };
	gsize i;

	htmx_middleware_use(mw, mw_trace, trace, NULL);
	htmx_router_add_route_full(router, HTMX_METHOD_GET, "/wrapped/:id",
	                           mw, on_page, trace);
	htmx_router_get(router, "/plain/:id", on_page, trace);

	for (i = 0; i < G_N_ELEMENTS(paths); i++) {
		g_autoptr(HtmxRequest) request = NULL;
		g_autoptr(HtmxContext) context = NULL;

		request = htmx_request_new_for_path(HTMX_METHOD_GET, paths[i]);
		context = htmx_context_new(request);
		htmx_context_set_data(context, "outer", g_strdup("session"), g_free);
		htmx_router_dispatch(router, context);
		g_assert_nonnull(htmx_context_get_response(context));
	}

	g_assert_cmpstr(trace->str, ==, "in(session) handler(3) out handler(4) ");
}

/* htmx_router_match() applies it too, or a guard is one call from gone. */
static void
test_a_refusal_answers_for_the_route(void)
{
	g_autoptr(HtmxRouter) router = htmx_router_new();
	g_autoptr(HtmxMiddleware) mw = htmx_middleware_new();
	g_autoptr(GString) trace = g_string_new(NULL);
	g_autoptr(HtmxRequest) request = NULL;
	g_autoptr(GHashTable) params = NULL;
	g_autoptr(HtmxResponse) response = NULL;

	htmx_middleware_use(mw, mw_refuse, NULL, NULL);
	htmx_router_add_route_full(router, HTMX_METHOD_GET, "/private/:id",
	                           mw, on_page, trace);

	request = htmx_request_new_for_path(HTMX_METHOD_GET, "/private/1");
	response = htmx_router_match(router, request, &params);

	g_assert_nonnull(response);
	g_assert_cmpuint(htmx_response_get_status(response), ==, 401);
	g_assert_cmpstr(trace->str, ==, "");
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/route-middleware/wraps-its-route-only",
	                test_wraps_its_route_on_the_outer_context);
	g_test_add_func("/route-middleware/refusal-answers",
	                test_a_refusal_answers_for_the_route);

	return g_test_run();
}
