/*
 * test-request-log.c - One log line per request
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A pending g_test_expect_message() fails on any other line, so each
 * test also proves nothing else was logged first -- for a deferred
 * answer, not the placeholder's status before the answer exists.  The
 * tests use different domains and levels: both are the caller's.  No
 * response at all is the 404 the server answers.
 */

#include <htmx-glib.h>

static void
answer(HtmxContext *context, HtmxMiddlewareNext next, gpointer next_data,
       gpointer user_data)
{
	(void)next;
	(void)next_data;

	htmx_context_set_response(context, g_object_ref(user_data));
}

/* The server answers 404 when the chain sets nothing.  The line says so. */
static void
answer_nothing(HtmxContext *context, HtmxMiddlewareNext next,
               gpointer next_data, gpointer user_data)
{
	(void)context;
	(void)next;
	(void)next_data;
	(void)user_data;
}

static void
run(const gchar *domain, GLogLevelFlags level, const gchar *path,
    HtmxResponse *response)
{
	g_autoptr(HtmxMiddleware) mw = htmx_middleware_new();
	g_autoptr(HtmxRequest) request = htmx_request_new_for_path(HTMX_METHOD_POST, path);
	g_autoptr(HtmxContext) context = htmx_context_new(request);

	htmx_middleware_use(mw, htmx_request_log_middleware,
	                    htmx_request_log_new(domain, level),
	                    (GDestroyNotify)htmx_request_log_free);
	htmx_middleware_run(mw, context, answer, response);
}

static void
test_logs_method_path_status_duration(void)
{
	g_autoptr(HtmxResponse) response = htmx_response_new_with_content("ok");

	htmx_response_set_status(response, 201);
	g_test_expect_message("app-one", G_LOG_LEVEL_INFO,
	                      "POST /things 201 *.* ms");
	run("app-one", G_LOG_LEVEL_INFO, "/things", response);
	g_test_assert_expected_messages();
}

static void
test_no_response_is_the_servers_404(void)
{
	g_autoptr(HtmxMiddleware) mw = htmx_middleware_new();
	g_autoptr(HtmxRequest) request = NULL;
	g_autoptr(HtmxContext) context = NULL;

	request = htmx_request_new_for_path(HTMX_METHOD_GET, "/missing");
	context = htmx_context_new(request);
	htmx_middleware_use(mw, htmx_request_log_middleware,
	                    htmx_request_log_new("app-404", G_LOG_LEVEL_INFO),
	                    (GDestroyNotify)htmx_request_log_free);

	g_test_expect_message("app-404", G_LOG_LEVEL_INFO,
	                      "GET /missing 404 *.* ms");
	htmx_middleware_run(mw, context, answer_nothing, NULL);
	g_test_assert_expected_messages();
}

static void
test_a_deferred_answer_is_logged_when_it_arrives(void)
{
	g_autoptr(HtmxResponse) deferred = htmx_response_new_deferred();
	g_autoptr(HtmxResponse) late = htmx_response_new_with_content("late");

	htmx_response_set_status(late, 202);
	g_test_expect_message("app-two", G_LOG_LEVEL_MESSAGE,
	                      "POST /later 202 *");
	run("app-two", G_LOG_LEVEL_MESSAGE, "/later", deferred);
	htmx_response_complete(deferred, late);
	g_test_assert_expected_messages();
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/request-log/method-path-status-duration",
	                test_logs_method_path_status_duration);
	g_test_add_func("/request-log/no-response-is-404",
	                test_no_response_is_the_servers_404);
	g_test_add_func("/request-log/deferred-logged-on-completion",
	                test_a_deferred_answer_is_logged_when_it_arrives);

	return g_test_run();
}
