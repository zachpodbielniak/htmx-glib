/*
 * test-require.c - A guard built from a predicate
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every combination of yes or no, redirect or not, htmx or not, through
 * a real server: a refusal's headers only exist once applied.
 */

#include <htmx-glib.h>

static HtmxResponse *
on_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)request;
	(void)params;
	(void)user_data;

	return htmx_response_new_with_content("page");
}

/* "Signed in" stands in as ?ok=1. */
static gboolean
signed_in(HtmxContext *context, gpointer user_data)
{
	(void)user_data;

	return g_strcmp0(htmx_request_get_query_param(
		htmx_context_get_request(context), "ok"), "1") == 0;
}

static void
on_read(GObject *source, GAsyncResult *result, gpointer user_data)
{
	GBytes **body = user_data;

	*body = soup_session_send_and_read_finish(SOUP_SESSION(source), result, NULL);
	g_assert_nonnull(*body);
}

static void
check(guint16 port, const gchar *redirect, gboolean ok, gboolean htmx)
{
	g_autoptr(SoupSession) session = soup_session_new();
	g_autoptr(SoupMessage) message = NULL;
	g_autoptr(GBytes) body = NULL;
	g_autofree gchar *url = NULL;
	SoupMessageHeaders *headers;

	url = g_strdup_printf("http://127.0.0.1:%u/page?ok=%d", port, ok);
	message = soup_message_new("GET", url);
	soup_message_add_flags(message, SOUP_MESSAGE_NO_REDIRECT);
	if (htmx) {
		soup_message_headers_append(soup_message_get_request_headers(message),
		                            "HX-Request", "true");
	}

	/* Async: the server answers on this same thread's loop. */
	soup_session_send_and_read_async(session, message, G_PRIORITY_DEFAULT,
	                                 NULL, on_read, &body);
	while (body == NULL) {
		g_main_context_iteration(NULL, TRUE);
	}
	headers = soup_message_get_response_headers(message);

	if (ok) {
		g_assert_cmpuint(soup_message_get_status(message), ==, 200);
		g_assert_cmpmem(g_bytes_get_data(body, NULL), g_bytes_get_size(body), "page", 4);
	} else if (redirect == NULL) {
		g_assert_cmpuint(soup_message_get_status(message), ==, 401);
	} else if (htmx) {
		g_assert_cmpuint(soup_message_get_status(message), ==, 200);
		g_assert_cmpstr(soup_message_headers_get_one(headers, "HX-Redirect"), ==, redirect);
	} else {
		g_assert_cmpuint(soup_message_get_status(message), ==, 303);
		g_assert_cmpstr(soup_message_headers_get_one(headers, "Location"), ==, redirect);
	}

	if (!ok) {
		g_assert_cmpuint(g_bytes_get_size(body), ==, 0);
	}
}

static void
test_every_answer(void)
{
	const gchar *redirects[] = { NULL, "/signin" };
	gsize r;
	gint ok, htmx;

	for (r = 0; r < G_N_ELEMENTS(redirects); r++) {
		g_autoptr(HtmxServer) server = htmx_server_new();
		g_autoptr(GError) error = NULL;
		g_autoptr(GUri) uri = NULL;
		GSList *uris;

		htmx_router_get(htmx_server_get_router(server), "/page", on_page, NULL);
		htmx_server_use(server, htmx_require_middleware,
		                htmx_require_new(signed_in, NULL, NULL, redirects[r]),
		                (GDestroyNotify)htmx_require_free);
		g_assert_true(htmx_server_listen_on(server, "127.0.0.1", 0, &error));

		uris = htmx_server_get_listen_uris(server);
		uri = g_uri_parse(uris->data, SOUP_HTTP_URI_FLAGS, NULL);
		g_slist_free_full(uris, g_free);

		for (ok = 0; ok <= 1; ok++) {
			for (htmx = 0; htmx <= 1; htmx++) {
				check((guint16)g_uri_get_port(uri), redirects[r], ok, htmx);
			}
		}
		htmx_server_stop(server);
	}
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/require/every-answer", test_every_answer);

	return g_test_run();
}
