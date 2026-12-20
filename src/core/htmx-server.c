/*
 * htmx-server.c - HTTP server wrapper implementation
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "htmx-server.h"
#include "htmx-secret.h"
#include "htmx-response-private.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>

struct _HtmxServer {
	GObject parent_instance;

	SoupServer     *soup_server;
	HtmxRouter     *router;
	HtmxConfig     *config;
	HtmxMiddleware *middleware;
	GMainLoop      *main_loop;
	gboolean        is_running;
	gboolean        explicit_listen;  /* htmx_server_listen_on() was used */
};

G_DEFINE_FINAL_TYPE(HtmxServer, htmx_server, G_TYPE_OBJECT)

/*
 * Terminal middleware: dispatches the request through the router.
 * This is called as the final step in the middleware chain.
 */
static void
router_dispatch(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
){
	(void)next;
	(void)next_data;

	htmx_router_dispatch(HTMX_ROUTER(user_data), context);
}

/*
 * Handle incoming requests through the middleware pipeline.
 */
static void
handle_request(
	SoupServer        *server,
	SoupServerMessage *msg,
	const char        *path,
	GHashTable        *query,
	gpointer           user_data
){
	HtmxServer *self = HTMX_SERVER(user_data);
	g_autoptr(HtmxRequest) request = NULL;
	g_autoptr(HtmxContext) context = NULL;
	HtmxResponse *response;

	(void)server;
	(void)path;
	(void)query;

	request = htmx_request_new_from_message(msg);

	/*
	 * Before the middleware: its form is empty because it was refused,
	 * and nothing downstream should mistake that for an empty form.
	 */
	if (htmx_request_has_too_many_fields(request)) {
		g_autoptr(HtmxResponse) too_large = htmx_response_new();

		htmx_response_set_status(too_large, 413);
		htmx_response_set_content(too_large, "Too many fields");
		htmx_response_set_content_type(too_large, "text/plain");
		htmx_response_apply(too_large, msg);
		return;
	}

	context = htmx_context_new(request);

	/* Run middleware pipeline with router dispatch as terminal handler */
	htmx_middleware_run(self->middleware, context,
	                    router_dispatch, self->router);

	response = htmx_context_get_response(context);
	if (response == NULL) {
		g_autoptr(HtmxResponse) not_found = htmx_response_not_found();
		htmx_response_apply(not_found, msg);
	} else if (htmx_response_is_deferred(response)) {
		/* Paused until the answer arrives; the loop serves others. */
		htmx_response_attach_message(response, msg);
	} else {
		htmx_response_apply(response, msg);
	}
}

/*
 * libsoup's copy of a request body -- the chunks read off the socket, and
 * the flattened buffer made from them -- is freed with the message, and
 * freeing does not clear it.  HtmxRequest's own copy wipes itself; this is
 * the other half.  "request-finished" is after the response is written,
 * when nothing reads the request again; libsoup emits "request-aborted"
 * instead for a dropped connection or a handler's 500, which is connected
 * to the same function so a failed login is no exception.
 *
 * Connected in htmx_server_new(), before anything an application adds to
 * the soup server, so it runs ahead of a handler that truncates the body:
 * truncating first would release the chunks before they were cleared.
 */
static void
wipe_request_body(
	SoupServer        *server,
	SoupServerMessage *msg,
	gpointer           user_data
){
	(void)server;
	(void)user_data;

	htmx_secret_wipe_message_body(soup_server_message_get_request_body(msg));
}

/*
 * The request body cap (htmx_config_set_max_body_size()).
 *
 * libsoup reads a whole request body into memory and only then calls the
 * handler, so the middleware -- authentication, CSRF, rate limits -- ran
 * after the body had already cost whatever its sender chose: a single
 * unauthenticated POST of a large enough Content-Length, or a chunked body
 * that never ends, took the process's memory with it.  The cap is applied
 * from the message's own signals, while it is still being read: at
 * got-headers for a declared length, and at every got-chunk for a body
 * whose length is not declared (or is declared falsely small).
 *
 * Setting a status in got-headers does not stop libsoup reading the body
 * -- it still reads all of it and only skips the handler -- so an HTTP/1
 * request over the cap takes the connection from libsoup, answers 413 on
 * it directly and closes it.  Before closing, the write side is shut and
 * what the client is still sending is read and discarded for a bounded
 * time: closing a socket with unread data makes the kernel send a reset,
 * and a client still writing its body would then see "connection reset"
 * instead of the 413.  HTTP/2 cannot give its stream up that way; there
 * the body stops being kept (accumulate off) and the 413 goes out when
 * libsoup has finished reading.
 */

#define BODY_REFUSAL_RESPONSE                                           \
	"HTTP/1.1 413 Payload Too Large\r\n"                            \
	"Content-Type: text/plain\r\n"                                  \
	"Content-Length: 17\r\n"                                        \
	"Connection: close\r\n"                                         \
	"\r\n"                                                          \
	"Payload too large"

/* How long, and how much, a refused client may keep sending before close. */
#define BODY_REFUSAL_LINGER_SECONDS (2)
#define BODY_REFUSAL_LINGER_BYTES   ((gsize)1024 * 1024)

typedef struct {
	GIOStream    *stream;
	GCancellable *cancellable;
	GSource      *timer;
	gsize         discarded;
	guint8        buffer[4096];
} BodyRefusal;

static void
body_refusal_finish(BodyRefusal *refusal)
{
	if (refusal->timer != NULL) {
		g_source_destroy(refusal->timer);
		g_source_unref(refusal->timer);
	}
	g_io_stream_close(refusal->stream, NULL, NULL);
	g_object_unref(refusal->stream);
	g_object_unref(refusal->cancellable);
	g_free(refusal);
}

/* The linger ran out of time: the pending read ends with CANCELLED. */
static gboolean
body_refusal_timed_out(gpointer user_data)
{
	BodyRefusal *refusal = user_data;

	g_cancellable_cancel(refusal->cancellable);

	return G_SOURCE_CONTINUE;
}

static void
body_refusal_discarded(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	BodyRefusal *refusal = user_data;
	gssize got;

	got = g_input_stream_read_finish(G_INPUT_STREAM(source), result, NULL);
	if (got <= 0) {
		/* End of stream, an error, or the timer's cancel. */
		body_refusal_finish(refusal);
		return;
	}

	refusal->discarded += (gsize)got;
	if (refusal->discarded >= BODY_REFUSAL_LINGER_BYTES) {
		body_refusal_finish(refusal);
		return;
	}

	g_input_stream_read_async(g_io_stream_get_input_stream(refusal->stream),
	                          refusal->buffer, sizeof refusal->buffer,
	                          G_PRIORITY_DEFAULT, refusal->cancellable,
	                          body_refusal_discarded, refusal);
}

static void
body_refusal_written(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	BodyRefusal *refusal = user_data;
	GSocket *socket;

	if (!g_output_stream_write_all_finish(G_OUTPUT_STREAM(source), result,
	                                      NULL, NULL)) {
		body_refusal_finish(refusal);
		return;
	}

	/* The answer is out; say so with a FIN, then drain what is in flight. */
	socket = g_object_get_data(G_OBJECT(refusal->stream), "GSocket");
	if (socket != NULL) {
		g_socket_shutdown(socket, FALSE, TRUE, NULL);
	}

	refusal->timer = g_timeout_source_new_seconds(BODY_REFUSAL_LINGER_SECONDS);
	g_source_set_callback(refusal->timer, body_refusal_timed_out, refusal, NULL);
	g_source_attach(refusal->timer, g_main_context_get_thread_default());

	g_input_stream_read_async(g_io_stream_get_input_stream(refusal->stream),
	                          refusal->buffer, sizeof refusal->buffer,
	                          G_PRIORITY_DEFAULT, refusal->cancellable,
	                          body_refusal_discarded, refusal);
}

/*
 * Refuse @msg for its body's size.  Called from the message's got-headers
 * or got-chunk signal, on libsoup's own stack: stealing the connection
 * there is what libsoup's WebSocket upgrade does from wrote-informational,
 * and io_read() touches nothing of the message's I/O after either signal
 * returns.
 */
static void
refuse_body(SoupServerMessage *msg)
{
	SoupMessageBody *body;
	GIOStream *stream;
	BodyRefusal *refusal;

	body = soup_server_message_get_request_body(msg);

	/* What was read is a request nobody will handle; it may hold a secret. */
	soup_message_body_set_accumulate(body, FALSE);
	htmx_secret_wipe_message_body(body);

	if (soup_server_message_get_http_version(msg) >= SOUP_HTTP_2_0) {
		soup_server_message_set_status(msg, 413, NULL);
		return;
	}

	stream = soup_server_message_steal_connection(msg);
	if (stream == NULL) {
		soup_server_message_set_status(msg, 413, NULL);
		return;
	}

	refusal = g_new0(BodyRefusal, 1);
	refusal->stream = stream;
	refusal->cancellable = g_cancellable_new();

	g_output_stream_write_all_async(g_io_stream_get_output_stream(stream),
	                                BODY_REFUSAL_RESPONSE,
	                                strlen(BODY_REFUSAL_RESPONSE),
	                                G_PRIORITY_DEFAULT, refusal->cancellable,
	                                body_refusal_written, refusal);
}

static void
check_body_declared(
	SoupServerMessage *msg,
	gpointer           user_data
){
	HtmxServer *self = HTMX_SERVER(user_data);
	SoupMessageHeaders *headers;
	guint64 cap;

	cap = htmx_config_get_max_body_size(self->config);
	if (cap == 0 || soup_server_message_get_status(msg) != 0) {
		return;
	}

	headers = soup_server_message_get_request_headers(msg);
	if (soup_message_headers_get_encoding(headers) == SOUP_ENCODING_CONTENT_LENGTH &&
	    (guint64)soup_message_headers_get_content_length(headers) > cap) {
		refuse_body(msg);
	}
}

static void
check_body_so_far(
	SoupServerMessage *msg,
	GBytes            *chunk,
	gpointer           user_data
){
	HtmxServer *self = HTMX_SERVER(user_data);
	SoupMessageBody *body;
	guint64 cap;

	(void)chunk;

	cap = htmx_config_get_max_body_size(self->config);
	if (cap == 0 || soup_server_message_get_status(msg) != 0) {
		return;
	}

	body = soup_server_message_get_request_body(msg);
	if (body != NULL && body->length > 0 && (guint64)body->length > cap) {
		refuse_body(msg);
	}
}

/* Every message, before its headers are parsed: arm the body cap. */
static void
arm_body_cap(
	SoupServer        *server,
	SoupServerMessage *msg,
	gpointer           user_data
){
	(void)server;

	g_signal_connect_object(msg, "got-headers",
	                        G_CALLBACK(check_body_declared), user_data, 0);
	g_signal_connect_object(msg, "got-chunk",
	                        G_CALLBACK(check_body_so_far), user_data, 0);
}

static void
htmx_server_finalize(GObject *object)
{
	HtmxServer *self = HTMX_SERVER(object);

	g_clear_object(&self->soup_server);
	g_clear_object(&self->router);
	g_clear_object(&self->config);
	g_clear_object(&self->middleware);
	g_clear_pointer(&self->main_loop, g_main_loop_unref);

	G_OBJECT_CLASS(htmx_server_parent_class)->finalize(object);
}

static void
htmx_server_class_init(HtmxServerClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);

	object_class->finalize = htmx_server_finalize;
}

static void
htmx_server_init(HtmxServer *self)
{
	self->soup_server = NULL;
	self->explicit_listen = FALSE;
	self->router = htmx_router_new();
	self->config = htmx_config_new();
	self->middleware = htmx_middleware_new();
	self->main_loop = NULL;
	self->is_running = FALSE;
}

HtmxServer *
htmx_server_new(void)
{
	HtmxServer *self;

	self = g_object_new(HTMX_TYPE_SERVER, NULL);
	self->soup_server = soup_server_new(NULL, NULL);

	soup_server_add_handler(self->soup_server, NULL, handle_request, self, NULL);
	g_signal_connect(self->soup_server, "request-finished",
	                 G_CALLBACK(wipe_request_body), NULL);
	g_signal_connect(self->soup_server, "request-aborted",
	                 G_CALLBACK(wipe_request_body), NULL);
	g_signal_connect(self->soup_server, "request-started",
	                 G_CALLBACK(arm_body_cap), self);

	return self;
}

HtmxServer *
htmx_server_new_with_port(guint16 port)
{
	HtmxServer *self;

	self = htmx_server_new();
	htmx_config_set_port(self->config, port);

	return self;
}

HtmxServer *
htmx_server_new_with_config(HtmxConfig *config)
{
	HtmxServer *self;

	g_return_val_if_fail(HTMX_IS_CONFIG(config), NULL);

	self = htmx_server_new();
	g_object_unref(self->config);
	self->config = g_object_ref(config);

	return self;
}

HtmxRouter *
htmx_server_get_router(HtmxServer *self)
{
	g_return_val_if_fail(HTMX_IS_SERVER(self), NULL);

	return self->router;
}

SoupServer *
htmx_server_get_soup_server(HtmxServer *self)
{
	g_return_val_if_fail(HTMX_IS_SERVER(self), NULL);

	return self->soup_server;
}

HtmxMiddleware *
htmx_server_get_middleware(HtmxServer *self)
{
	g_return_val_if_fail(HTMX_IS_SERVER(self), NULL);

	return self->middleware;
}

void
htmx_server_use(
	HtmxServer         *self,
	HtmxMiddlewareFunc  func,
	gpointer            user_data,
	GDestroyNotify      destroy
){
	g_return_if_fail(HTMX_IS_SERVER(self));
	g_return_if_fail(func != NULL);

	htmx_middleware_use(self->middleware, func, user_data, destroy);
}

/*
 * Give every listening socket the configured backlog.
 *
 * libsoup binds with GSocket's default of 10 and offers no way to ask for
 * more, and GSocket refuses g_socket_set_listen_backlog() once a socket
 * listens.  So the descriptor is told to listen again: on Linux and the
 * BSDs a second listen() on a listening socket changes only its backlog,
 * and every other choice libsoup made about binding stands.
 */
void
htmx_server_apply_listen_backlog(HtmxServer *self)
{
	GSList *listeners;
	GSList *iter;
	gint backlog;

	g_return_if_fail(HTMX_IS_SERVER(self));

	backlog = htmx_config_get_listen_backlog(self->config);
	listeners = soup_server_get_listeners(self->soup_server);
	for (iter = listeners; iter != NULL; iter = iter->next) {
		GSocket *socket = G_SOCKET(iter->data);

		if (listen(g_socket_get_fd(socket), backlog) != 0) {
			gint saved = errno;

			g_message("htmx-server: could not raise the listen backlog to %d: %s",
			          backlog, g_strerror(saved));
		}
	}
	g_slist_free(listeners);
}

/*
 * Bind one address, in whichever of soup's three forms fits it.
 */
static gboolean
bind_one(
	HtmxServer  *self,
	const gchar *host,
	guint16      port,
	GError     **error
){
	gboolean all = (host == NULL ||
	                g_strcmp0(host, "0.0.0.0") == 0 ||
	                g_strcmp0(host, "::") == 0);

	if (all) {
		return soup_server_listen_all(self->soup_server, port, 0, error);
	}

	if (g_strcmp0(host, "127.0.0.1") == 0 ||
	    g_strcmp0(host, "::1") == 0 ||
	    g_strcmp0(host, "localhost") == 0) {
		return soup_server_listen_local(self->soup_server, port, 0, error);
	}

	{
		GInetAddress   *inet_addr;
		GSocketAddress *sock_addr;
		gboolean        ok;

		inet_addr = g_inet_address_new_from_string(host);
		if (inet_addr == NULL) {
			g_set_error(error,
			            G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
			            "Invalid host address: %s", host);
			return FALSE;
		}

		sock_addr = g_inet_socket_address_new(inet_addr, port);
		ok = soup_server_listen(self->soup_server, sock_addr, 0, error);
		g_object_unref(sock_addr);
		g_object_unref(inet_addr);

		return ok;
	}
}

static gboolean
listen_one(
	HtmxServer  *self,
	const gchar *host,
	guint16      port,
	GError     **error
){
	if (!bind_one(self, host, port, error)) {
		return FALSE;
	}
	htmx_server_apply_listen_backlog(self);
	return TRUE;
}

gboolean
htmx_server_listen_on(
	HtmxServer  *self,
	const gchar *host,
	guint16      port,
	GError     **error
){
	g_return_val_if_fail(HTMX_IS_SERVER(self), FALSE);

	if (!listen_one(self, host, port, error)) {
		return FALSE;
	}

	/*
	 * Recorded so that start() does not then bind the configured address
	 * as well.  A server told exactly where to listen must not also
	 * acquire a port nobody asked for -- which for the default host of
	 * "0.0.0.0" would be every interface on the machine.
	 */
	self->explicit_listen = TRUE;
	self->is_running = TRUE;

	return TRUE;
}

GSList *
htmx_server_get_listen_uris(HtmxServer *self)
{
	GSList *uris;
	GSList *out = NULL;
	GSList *iter;

	g_return_val_if_fail(HTMX_IS_SERVER(self), NULL);

	uris = soup_server_get_uris(self->soup_server);

	for (iter = uris; iter != NULL; iter = iter->next) {
		out = g_slist_prepend(out, g_uri_to_string(iter->data));
	}

	g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);

	return g_slist_reverse(out);
}

gboolean
htmx_server_start(
	HtmxServer *self,
	GError    **error
){
	g_return_val_if_fail(HTMX_IS_SERVER(self), FALSE);

	if (self->is_running) {
		return TRUE;
	}

	if (!listen_one(self,
	                htmx_config_get_host(self->config),
	                htmx_config_get_port(self->config),
	                error)) {
		return FALSE;
	}

	self->is_running = TRUE;

	return TRUE;
}

void
htmx_server_stop(HtmxServer *self)
{
	g_return_if_fail(HTMX_IS_SERVER(self));

	if (!self->is_running) {
		return;
	}

	soup_server_disconnect(self->soup_server);
	self->is_running = FALSE;
	self->explicit_listen = FALSE;

	if (self->main_loop != NULL && g_main_loop_is_running(self->main_loop)) {
		g_main_loop_quit(self->main_loop);
	}
}

void
htmx_server_run(HtmxServer *self)
{
	GError *error = NULL;

	g_return_if_fail(HTMX_IS_SERVER(self));

	if (!htmx_server_start(self, &error)) {
		g_warning("Failed to start server: %s", error->message);
		g_error_free(error);
		return;
	}

	self->main_loop = g_main_loop_new(NULL, FALSE);
	g_main_loop_run(self->main_loop);
}

gboolean
htmx_server_is_running(HtmxServer *self)
{
	g_return_val_if_fail(HTMX_IS_SERVER(self), FALSE);

	return self->is_running;
}
