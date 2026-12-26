/*
 * test-deferred-middleware.c - the library's own middleware on late answers
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * What middleware does to a response after next() is lost on a deferred
 * one: the placeholder is never sent, the answer is.  The session cookie
 * was set on the placeholder, so a visitor whose first page was a late
 * one never got an id; the metrics recorded the placeholder's 200 and the
 * time until it was returned; and compression saw no body.  Each has to
 * act on the answer, whether it comes after the handler returned or was
 * completed inside it.
 */

#include <htmx-glib.h>
#include <string.h>

typedef struct {
	HtmxServer  *server;
	HtmxSession *session;
	HtmxMetrics *metrics;
	GMainLoop   *loop;
	gchar       *base;
	gchar       *set_cookie;    /* all Set-Cookie headers of the last answer */
	gchar       *encoding;      /* its Content-Encoding */
	guint        status;
} Fixture;

/* ── Handlers: one answer, given in three ways ────────────────────── */

static HtmxResponse *
make_answer(void)
{
	HtmxResponse *answer;
	g_autofree gchar *body = g_strnfill(4096, 'x');

	answer = htmx_response_new_with_content(body);
	htmx_response_set_status(answer, 418);
	htmx_response_append_header(answer, "Set-Cookie", "own=1");
	return answer;
}

static HtmxResponse *
on_plain(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)request;
	(void)params;
	(void)user_data;

	return make_answer();
}

/* completed inside the handler, before any middleware sees it */
static HtmxResponse *
on_now(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	g_autoptr(HtmxResponse) answer = make_answer();
	HtmxResponse *deferred = htmx_response_new_deferred();

	(void)request;
	(void)params;
	(void)user_data;

	htmx_response_complete(deferred, answer);
	return deferred;
}

static gboolean
complete_later(gpointer user_data)
{
	HtmxResponse *deferred = HTMX_RESPONSE(user_data);
	g_autoptr(HtmxResponse) answer = make_answer();

	htmx_response_complete(deferred, answer);
	return G_SOURCE_REMOVE;
}

/* completed by the main loop, after the handler returned */
static HtmxResponse *
on_late(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	HtmxResponse *deferred = htmx_response_new_deferred();

	(void)request;
	(void)params;
	(void)user_data;

	g_timeout_add_full(G_PRIORITY_DEFAULT, 30, complete_later,
	                   g_object_ref(deferred), g_object_unref);
	return deferred;
}

/* ── Fixture ──────────────────────────────────────────────────────── */

static void
fixture_set_up(Fixture *fix, gconstpointer user_data)
{
	g_autoptr(GError) error = NULL;
	HtmxRouter *router;
	GSList *uris;

	(void)user_data;

	fix->server = htmx_server_new();
	fix->session = htmx_session_new();
	fix->metrics = htmx_metrics_new();
	fix->loop = g_main_loop_new(NULL, FALSE);

	router = htmx_server_get_router(fix->server);
	htmx_router_get(router, "/plain", on_plain, NULL);
	htmx_router_get(router, "/now", on_now, NULL);
	htmx_router_get(router, "/late", on_late, NULL);
	htmx_server_use(fix->server, htmx_metrics_middleware,
	                g_object_ref(fix->metrics), g_object_unref);
	htmx_server_use(fix->server, htmx_compression_middleware,
	                htmx_compression_new(), g_object_unref);
	htmx_server_use(fix->server, htmx_session_middleware,
	                g_object_ref(fix->session), g_object_unref);

	g_assert_true(htmx_server_listen_on(fix->server, "127.0.0.1", 0, &error));
	g_assert_no_error(error);
	uris = htmx_server_get_listen_uris(fix->server);
	g_assert_nonnull(uris);
	fix->base = g_strdup((const gchar *)uris->data);
	if (g_str_has_suffix(fix->base, "/")) {
		fix->base[strlen(fix->base) - 1] = '\0';
	}
	g_slist_free_full(uris, g_free);
}

static void
fixture_tear_down(Fixture *fix, gconstpointer user_data)
{
	(void)user_data;

	htmx_server_stop(fix->server);
	g_clear_object(&fix->server);
	g_clear_object(&fix->session);
	g_clear_object(&fix->metrics);
	g_clear_pointer(&fix->loop, g_main_loop_unref);
	g_clear_pointer(&fix->base, g_free);
	g_clear_pointer(&fix->set_cookie, g_free);
	g_clear_pointer(&fix->encoding, g_free);
}

static void
on_body_read(GObject *source, GAsyncResult *result, gpointer user_data)
{
	Fixture *fix = (Fixture *)user_data;
	g_autoptr(GBytes) bytes = NULL;

	bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, NULL);
	g_assert_nonnull(bytes);
	g_main_loop_quit(fix->loop);
}

static void
fetch(Fixture *fix, const gchar *path)
{
	g_autoptr(SoupSession) session = soup_session_new();
	g_autoptr(SoupMessage) message = NULL;
	g_autofree gchar *url = g_strconcat(fix->base, path, NULL);
	SoupMessageHeaders *headers;

	/* the decoder would undo the encoding before it can be seen */
	soup_session_remove_feature_by_type(session, SOUP_TYPE_CONTENT_DECODER);
	message = soup_message_new("GET", url);
	soup_message_headers_replace(soup_message_get_request_headers(message),
	                             "Accept-Encoding", "gzip");
	soup_session_send_and_read_async(session, message, G_PRIORITY_DEFAULT,
	                                 NULL, on_body_read, fix);
	g_main_loop_run(fix->loop);

	headers = soup_message_get_response_headers(message);
	g_free(fix->set_cookie);
	g_free(fix->encoding);
	fix->set_cookie = g_strdup(soup_message_headers_get_list(headers, "Set-Cookie"));
	fix->encoding = g_strdup(soup_message_headers_get_one(headers, "Content-Encoding"));
	fix->status = soup_message_get_status(message);
}

/* ── Tests ────────────────────────────────────────────────────────── */

/* however the answer was given, the same things were done to it */
static void
test_middleware_acts_on_the_answer(Fixture *fix, gconstpointer user_data)
{
	const gchar *path = (const gchar *)user_data;

	fetch(fix, path);

	g_assert_cmpuint(fix->status, ==, 418);

	/* the visitor's id, beside the cookie of the handler's own */
	g_assert_nonnull(fix->set_cookie);
	g_assert_nonnull(strstr(fix->set_cookie, "htmx_sid="));
	g_assert_nonnull(strstr(fix->set_cookie, "own=1"));

	g_assert_cmpstr(fix->encoding, ==, "gzip");

	/* counted once, under the answer's status */
	g_assert_cmpuint(htmx_metrics_get_total_requests(fix->metrics), ==, 1);
	g_assert_cmpuint(htmx_metrics_get_status_count(fix->metrics, 418), ==, 1);
	g_assert_cmpuint(htmx_metrics_get_status_count(fix->metrics, 200), ==, 0);
	g_assert_cmpuint(htmx_metrics_get_path_count(fix->metrics, path), ==, 1);
	if (g_str_equal(path, "/late")) {
		/* the answer took 30 ms; the placeholder took none of them */
		g_assert_cmpuint(htmx_metrics_get_average_latency_us(fix->metrics), >=, 20000);
	}
}

/* what a pipeline with no handler behind it does */
static void
no_response(HtmxContext *context, gpointer user_data)
{
	(void)context;
	(void)user_data;
}

static void
count_request(HtmxMetrics *metrics, const gchar *path)
{
	g_autoptr(HtmxRequest) request = htmx_request_new_for_path(HTMX_METHOD_GET, path);
	g_autoptr(HtmxContext) context = htmx_context_new(request);

	htmx_metrics_middleware(context, no_response, NULL, metrics);
}

/*
 * The path table does not grow with the paths clients make up, and such a
 * flood does not push out the pages that are really used.
 */
static void
test_paths_are_bounded(void)
{
	g_autoptr(HtmxMetrics) metrics = htmx_metrics_new();
	g_autofree gchar *long_path = g_strnfill(HTMX_METRICS_MAX_PATH_LENGTH + 1, '/');
	guint i;

	for (i = 0; i < 5; i++) {
		count_request(metrics, "/home");
	}
	for (i = 0; i < 2 * HTMX_METRICS_MAX_PATHS; i++) {
		g_autofree gchar *path = g_strdup_printf("/made-up/%u", i);

		count_request(metrics, path);
		g_assert_cmpuint(htmx_metrics_get_path_count(metrics, path), ==, 1);
	}
	count_request(metrics, "/home");
	count_request(metrics, long_path);

	g_assert_cmpuint(htmx_metrics_get_n_paths(metrics), ==, HTMX_METRICS_MAX_PATHS);
	g_assert_cmpuint(htmx_metrics_get_path_count(metrics, "/home"), ==, 6);
	g_assert_cmpuint(htmx_metrics_get_path_count(metrics, long_path), ==, 0);
	g_assert_cmpuint(htmx_metrics_get_total_requests(metrics), ==,
	                 2 * HTMX_METRICS_MAX_PATHS + 7);
	/* no response is what the server answers with a 404 */
	g_assert_cmpuint(htmx_metrics_get_status_count(metrics, 404), ==,
	                 2 * HTMX_METRICS_MAX_PATHS + 7);

	htmx_metrics_reset(metrics);
	g_assert_cmpuint(htmx_metrics_get_n_paths(metrics), ==, 0);
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	g_test_add("/deferred-middleware/plain", Fixture, "/plain", fixture_set_up,
	           test_middleware_acts_on_the_answer, fixture_tear_down);
	g_test_add("/deferred-middleware/completed-in-handler", Fixture, "/now", fixture_set_up,
	           test_middleware_acts_on_the_answer, fixture_tear_down);
	g_test_add("/deferred-middleware/completed-later", Fixture, "/late", fixture_set_up,
	           test_middleware_acts_on_the_answer, fixture_tear_down);
	g_test_add_func("/metrics/paths-are-bounded", test_paths_are_bounded);

	return g_test_run();
}
