/*
 * test-body-cap.c - A request body over the cap is refused while it arrives
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * libsoup reads a whole request body into memory and only then calls the
 * handler, so every middleware -- authentication included -- ran after an
 * unauthenticated client had made the server hold as much as it cared to
 * send.  htmx_config_set_max_body_size() is checked from the message's
 * got-headers and got-chunk signals instead.
 *
 * The client here is a raw socket on a thread of its own: the declared-
 * length case sends headers and no body at all, which only a server that
 * answers from got-headers can reply to.  libsoup's client would send the
 * body it was given, and the server runs on this thread's loop, so the
 * client cannot block it.  Every socket read has a timeout, and the loop
 * waiting for the client has a deadline, so nothing here can hang.
 */

#include <htmx-glib.h>

#include <string.h>

#define CAP (1024)

typedef struct {
	HtmxServer *server;
	guint16     port;
	guint       handled;
	gsize       handled_length;
} Fixture;

typedef struct {
	guint16   port;
	gchar    *request;      /* sent in one write */
	gsize     request_length;
	GString  *response;     /* everything read up to EOF */
	gboolean  saw_eof;      /* the server closed the connection */
	gint      done;         /* set last, read atomically */
} Client;

static HtmxResponse *
on_echo(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	Fixture *fix = user_data;
	GBytes *body;
	(void)params;

	fix->handled++;
	body = htmx_request_get_body_bytes(request);
	fix->handled_length = body != NULL ? g_bytes_get_size(body) : 0;

	return htmx_response_new_with_content("handled");
}

static void
fixture_set_up(
	Fixture       *fix,
	gconstpointer  user_data
){
	g_autoptr(GError) error = NULL;
	g_autoptr(HtmxConfig) config = htmx_config_new();
	GSList *uris;
	(void)user_data;

	memset(fix, 0, sizeof *fix);

	g_assert_cmpuint(htmx_config_get_max_body_size(config), ==,
	                 HTMX_CONFIG_DEFAULT_MAX_BODY_SIZE);
	htmx_config_set_max_body_size(config, CAP);
	fix->server = htmx_server_new_with_config(config);
	htmx_router_post(htmx_server_get_router(fix->server), "/echo", on_echo, fix);

	g_assert_true(htmx_server_listen_on(fix->server, "127.0.0.1", 0, &error));
	g_assert_no_error(error);
	uris = htmx_server_get_listen_uris(fix->server);
	g_assert_nonnull(uris);
	{
		g_autoptr(GUri) uri = g_uri_parse(uris->data, SOUP_HTTP_URI_FLAGS, NULL);
		fix->port = (guint16)g_uri_get_port(uri);
	}
	g_slist_free_full(uris, g_free);
}

static void
fixture_tear_down(
	Fixture       *fix,
	gconstpointer  user_data
){
	(void)user_data;

	htmx_server_stop(fix->server);
	g_clear_object(&fix->server);
}

/*
 * The client thread: connect, send the request, read the answer, then
 * shut our own write side so a server draining a refused body sees EOF,
 * and read on until the server closes.
 */
static gpointer
client_run(gpointer user_data)
{
	Client *client = user_data;
	g_autoptr(GSocketClient) socket_client = g_socket_client_new();
	g_autoptr(GSocketConnection) connection = NULL;
	GSocket *socket;
	GOutputStream *out;
	gchar buffer[4096];

	connection = g_socket_client_connect_to_host(socket_client, "127.0.0.1",
	                                             client->port, NULL, NULL);
	if (connection == NULL) {
		goto out;
	}
	socket = g_socket_connection_get_socket(connection);
	g_socket_set_timeout(socket, 5);

	out = g_io_stream_get_output_stream(G_IO_STREAM(connection));
	if (!g_output_stream_write_all(out, client->request, client->request_length,
	                               NULL, NULL, NULL)) {
		goto out;
	}

	for (;;) {
		gssize got = g_socket_receive(socket, buffer, sizeof buffer, NULL, NULL);

		if (got < 0) {
			break;          /* timed out, or reset */
		}
		if (got == 0) {
			client->saw_eof = TRUE;
			break;
		}
		g_string_append_len(client->response, buffer, got);

		/* Once a whole answer is in, stop sending so the server can close. */
		if (strstr(client->response->str, "\r\n\r\n") != NULL) {
			g_socket_shutdown(socket, FALSE, TRUE, NULL);
		}
	}

out:
	g_atomic_int_set(&client->done, 1);
	g_main_context_wakeup(NULL);
	return NULL;
}

static gboolean
watchdog_fired(gpointer user_data)
{
	gboolean *expired = user_data;

	*expired = TRUE;
	return G_SOURCE_REMOVE;
}

/* Run one request on a thread while this thread serves it. */
static void
exchange(
	Fixture     *fix,
	Client      *client,
	const gchar *head,
	const gchar *body,
	gsize        body_length
){
	GThread *thread;
	GSource *watchdog;
	gboolean expired = FALSE;
	GString *request = g_string_new(head);

	g_string_append_len(request, body, (gssize)body_length);

	memset(client, 0, sizeof *client);
	client->port = fix->port;
	client->request_length = request->len;
	client->request = g_string_free(request, FALSE);
	client->response = g_string_new(NULL);

	thread = g_thread_new("body-cap-client", client_run, client);

	/* The client wakes the context when it is done; the watchdog bounds it. */
	watchdog = g_timeout_source_new_seconds(15);
	g_source_set_callback(watchdog, watchdog_fired, &expired, NULL);
	g_source_attach(watchdog, NULL);
	while (!g_atomic_int_get(&client->done) && !expired) {
		g_main_context_iteration(NULL, TRUE);
	}
	g_source_destroy(watchdog);
	g_source_unref(watchdog);
	g_assert_true(g_atomic_int_get(&client->done));
	g_thread_join(thread);

	/* Let the server finish whatever the close started. */
	while (g_main_context_iteration(NULL, FALSE)) {
	}
}

static void
client_clear(Client *client)
{
	g_free(client->request);
	g_string_free(client->response, TRUE);
}

/*
 * A declared Content-Length over the cap is answered before any of the
 * body is sent.  Before the cap, the server waited for a gigabyte that
 * never came and the client's read timed out with nothing.
 */
static void
test_declared_length_is_refused_from_the_headers(
	Fixture       *fix,
	gconstpointer  user_data
){
	Client client;
	(void)user_data;

	exchange(fix, &client,
	         "POST /echo HTTP/1.1\r\n"
	         "Host: 127.0.0.1\r\n"
	         "Content-Type: application/octet-stream\r\n"
	         "Content-Length: 1000000000\r\n"
	         "\r\n", "", 0);

	g_assert_true(g_str_has_prefix(client.response->str, "HTTP/1.1 413"));
	g_assert_true(client.saw_eof);
	g_assert_cmpuint(fix->handled, ==, 0);

	client_clear(&client);
}

/*
 * A chunked body declares nothing, so it is measured as it arrives.
 * Before the cap the whole body was read and the handler answered 200.
 */
static void
test_chunked_body_is_refused_as_it_grows(
	Fixture       *fix,
	gconstpointer  user_data
){
	Client client;
	GString *body = g_string_new(NULL);
	guint i;
	(void)user_data;

	for (i = 0; i < 8; i++) {
		g_string_append(body, "200\r\n");       /* 512 bytes */
		{
			gchar block[512];

			memset(block, 'x', sizeof block);
			g_string_append_len(body, block, sizeof block);
		}
		g_string_append(body, "\r\n");
	}
	g_string_append(body, "0\r\n\r\n");

	exchange(fix, &client,
	         "POST /echo HTTP/1.1\r\n"
	         "Host: 127.0.0.1\r\n"
	         "Content-Type: application/octet-stream\r\n"
	         "Transfer-Encoding: chunked\r\n"
	         "\r\n", body->str, body->len);

	g_assert_true(g_str_has_prefix(client.response->str, "HTTP/1.1 413"));
	g_assert_true(client.saw_eof);
	g_assert_cmpuint(fix->handled, ==, 0);

	g_string_free(body, TRUE);
	client_clear(&client);
}

/* A body at the cap is an ordinary request; the cap is not a guess. */
static void
test_body_at_the_cap_reaches_the_handler(
	Fixture       *fix,
	gconstpointer  user_data
){
	Client client;
	gchar body[CAP];
	g_autofree gchar *head = NULL;
	(void)user_data;

	memset(body, 'y', sizeof body);
	head = g_strdup_printf("POST /echo HTTP/1.1\r\n"
	                       "Host: 127.0.0.1\r\n"
	                       "Content-Type: application/octet-stream\r\n"
	                       "Content-Length: %u\r\n"
	                       "Connection: close\r\n"
	                       "\r\n", (guint)CAP);
	exchange(fix, &client, head, body, sizeof body);

	g_assert_true(g_str_has_prefix(client.response->str, "HTTP/1.1 200"));
	g_assert_cmpuint(fix->handled, ==, 1);
	g_assert_cmpuint(fix->handled_length, ==, CAP);

	client_clear(&client);
}

/* Zero turns the cap off. */
static void
test_zero_is_no_limit(
	Fixture       *fix,
	gconstpointer  user_data
){
	Client client;
	gchar body[CAP * 4];
	g_autofree gchar *head = NULL;
	HtmxServer *server;
	(void)user_data;

	/* A fresh server whose config says 0; the fixture's port is reused. */
	{
		g_autoptr(HtmxConfig) config = htmx_config_new();
		g_autoptr(GError) error = NULL;
		GSList *uris;

		htmx_server_stop(fix->server);
		g_clear_object(&fix->server);

		htmx_config_set_max_body_size(config, 0);
		server = htmx_server_new_with_config(config);
		htmx_router_post(htmx_server_get_router(server), "/echo", on_echo, fix);
		g_assert_true(htmx_server_listen_on(server, "127.0.0.1", 0, &error));
		g_assert_no_error(error);
		uris = htmx_server_get_listen_uris(server);
		{
			g_autoptr(GUri) uri = g_uri_parse(uris->data, SOUP_HTTP_URI_FLAGS, NULL);
			fix->port = (guint16)g_uri_get_port(uri);
		}
		g_slist_free_full(uris, g_free);
		fix->server = server;
	}

	memset(body, 'z', sizeof body);
	head = g_strdup_printf("POST /echo HTTP/1.1\r\n"
	                       "Host: 127.0.0.1\r\n"
	                       "Content-Type: application/octet-stream\r\n"
	                       "Content-Length: %u\r\n"
	                       "Connection: close\r\n"
	                       "\r\n", (guint)sizeof body);
	exchange(fix, &client, head, body, sizeof body);

	g_assert_true(g_str_has_prefix(client.response->str, "HTTP/1.1 200"));
	g_assert_cmpuint(fix->handled_length, ==, sizeof body);

	client_clear(&client);
}

int
main(
	int   argc,
	char *argv[]
){
	g_test_init(&argc, &argv, NULL);

	g_test_add("/body-cap/declared-length-is-refused-from-the-headers",
	           Fixture, NULL, fixture_set_up,
	           test_declared_length_is_refused_from_the_headers,
	           fixture_tear_down);
	g_test_add("/body-cap/chunked-body-is-refused-as-it-grows",
	           Fixture, NULL, fixture_set_up,
	           test_chunked_body_is_refused_as_it_grows,
	           fixture_tear_down);
	g_test_add("/body-cap/body-at-the-cap-reaches-the-handler",
	           Fixture, NULL, fixture_set_up,
	           test_body_at_the_cap_reaches_the_handler,
	           fixture_tear_down);
	g_test_add("/body-cap/zero-is-no-limit",
	           Fixture, NULL, fixture_set_up,
	           test_zero_is_no_limit,
	           fixture_tear_down);

	return g_test_run();
}
