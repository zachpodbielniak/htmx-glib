/*
 * test-session-bounds.c - the session store cannot be grown without bound
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The middleware used to store a session for every request that came
 * without a valid cookie, and the store never forgot one, so a client
 * that simply never returned its cookie grew the process by a session a
 * request.  The CSRF middleware made it worse: it stored a token, and so
 * a session, on every GET.
 *
 * These cases pin the bounds: anonymous traffic stores nothing (ids are
 * signed, CSRF tokens derived), an issued id is kept and a forged one is
 * replaced, stored sessions expire when idle or old, and the store holds
 * at most max_sessions, dropping the one used longest ago.
 */

#include <htmx-glib.h>
#include <string.h>

typedef struct {
	HtmxServer  *server;
	HtmxSession *session;
	HtmxCsrf    *csrf;
	GMainLoop   *loop;
	guint16      port;
	gchar       *set_cookie;    /* the htmx_sid cookie set by the last fetch, or NULL */
	gchar       *token;         /* the CSRF token the last page carried */
} Fixture;

/* a page that prints the CSRF token, as a form would */
static HtmxResponse *
on_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)request;
	(void)params;
	(void)user_data;

	return htmx_response_new_with_content("<p>page</p>");
}

/* the token comes from the middleware's context data: copy it into a header */
static void
token_to_header(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
){
	HtmxResponse *response;
	const gchar *token;

	(void)user_data;
	next(context, next_data);
	response = htmx_context_get_response(context);
	token = (const gchar *)htmx_context_get_data(context, "htmx_csrf_token");
	if (response != NULL && token != NULL) {
		htmx_response_add_header(response, "X-Test-Token", token);
	}
}

static void
fixture_set_up(Fixture *fix, gconstpointer user_data)
{
	g_autoptr(GError) error = NULL;
	GSList *uris;

	(void)user_data;

	fix->server = htmx_server_new();
	fix->session = htmx_session_new();
	fix->csrf = htmx_csrf_new(fix->session);
	fix->loop = g_main_loop_new(NULL, FALSE);

	htmx_router_get(htmx_server_get_router(fix->server), "/page", on_page, NULL);
	htmx_server_use(fix->server, htmx_session_middleware,
	                g_object_ref(fix->session), g_object_unref);
	htmx_server_use(fix->server, htmx_csrf_middleware,
	                g_object_ref(fix->csrf), g_object_unref);
	htmx_server_use(fix->server, token_to_header, NULL, NULL);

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
fixture_tear_down(Fixture *fix, gconstpointer user_data)
{
	(void)user_data;

	htmx_server_stop(fix->server);
	g_clear_object(&fix->server);
	g_clear_object(&fix->csrf);
	g_clear_object(&fix->session);
	g_clear_pointer(&fix->loop, g_main_loop_unref);
	g_clear_pointer(&fix->set_cookie, g_free);
	g_clear_pointer(&fix->token, g_free);
}

static void
on_body_read(GObject *source, GAsyncResult *result, gpointer user_data)
{
	Fixture *fix = user_data;
	g_autoptr(GBytes) bytes = NULL;

	bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, NULL);
	(void)bytes;
	g_main_loop_quit(fix->loop);
}

/*
 * GET /page, sending @cookie (an htmx_sid value) when given; records the
 * htmx_sid the server set (if any) and the token the page carried.
 */
static void
fetch(Fixture *fix, const gchar *cookie)
{
	g_autoptr(SoupSession) session = soup_session_new();
	g_autoptr(SoupMessage) message = NULL;
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u/page", fix->port);
	SoupMessageHeadersIter iter;
	const gchar *name;
	const gchar *value;

	soup_session_remove_feature_by_type(session, SOUP_TYPE_COOKIE_JAR);
	message = soup_message_new("GET", url);
	if (cookie != NULL) {
		g_autofree gchar *header = g_strdup_printf("htmx_sid=%s", cookie);

		soup_message_headers_replace(soup_message_get_request_headers(message), "Cookie", header);
	}
	soup_session_send_and_read_async(session, message, G_PRIORITY_DEFAULT, NULL, on_body_read, fix);
	g_main_loop_run(fix->loop);

	g_clear_pointer(&fix->set_cookie, g_free);
	g_clear_pointer(&fix->token, g_free);
	soup_message_headers_iter_init(&iter, soup_message_get_response_headers(message));
	while (soup_message_headers_iter_next(&iter, &name, &value)) {
		if (g_ascii_strcasecmp(name, "Set-Cookie") == 0 && g_str_has_prefix(value, "htmx_sid=")) {
			const gchar *start = value + strlen("htmx_sid=");
			const gchar *end = strchr(start, ';');

			fix->set_cookie = (end != NULL) ? g_strndup(start, (gsize)(end - start)) : g_strdup(start);
		} else if (g_ascii_strcasecmp(name, "X-Test-Token") == 0) {
			fix->token = g_strdup(value);
		}
	}
}

/* fifty visitors that never return their cookie store nothing */
static void
test_anonymous_stores_nothing(Fixture *fix, gconstpointer user_data)
{
	guint i;

	(void)user_data;

	for (i = 0; i < 50; i++) {
		fetch(fix, NULL);
		g_assert_nonnull(fix->set_cookie);
		g_assert_nonnull(fix->token);
	}
	g_assert_cmpuint(htmx_session_get_count(fix->session), ==, 0);
}

/* an issued id is kept without being stored; its token stays the same */
static void
test_issued_id_is_kept(Fixture *fix, gconstpointer user_data)
{
	g_autofree gchar *id = NULL;
	g_autofree gchar *token = NULL;

	(void)user_data;

	fetch(fix, NULL);
	id = g_strdup(fix->set_cookie);
	token = g_strdup(fix->token);
	g_assert_true(htmx_session_id_is_valid(fix->session, id));

	fetch(fix, id);
	g_assert_null(fix->set_cookie);
	g_assert_cmpstr(fix->token, ==, token);
	g_assert_true(htmx_csrf_validate_token(fix->csrf, id, token));
	g_assert_cmpuint(htmx_session_get_count(fix->session), ==, 0);
}

/* an id this store did not issue is replaced, however it looks */
static void
test_forged_id_is_replaced(Fixture *fix, gconstpointer user_data)
{
	g_autofree gchar *real = NULL;
	g_autofree gchar *upper = NULL;
	g_autofree gchar *flipped = NULL;
	static const gchar random_hex[] =
		"00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";

	(void)user_data;

	fetch(fix, random_hex);
	g_assert_nonnull(fix->set_cookie);
	g_assert_cmpstr(fix->set_cookie, !=, random_hex);

	/* a real id with its MAC altered, or in capitals, does not verify */
	fetch(fix, NULL);
	real = g_strdup(fix->set_cookie);
	flipped = g_strdup(real);
	flipped[63] = (flipped[63] == '0') ? '1' : '0';
	g_assert_false(htmx_session_id_is_valid(fix->session, flipped));
	upper = g_ascii_strup(real, -1);
	if (strcmp(upper, real) != 0) {
		g_assert_false(htmx_session_id_is_valid(fix->session, upper));
	}
	fetch(fix, flipped);
	g_assert_nonnull(fix->set_cookie);
	g_assert_cmpstr(fix->set_cookie, !=, flipped);
	g_assert_false(htmx_session_id_is_valid(fix->session, ""));
	g_assert_false(htmx_session_id_is_valid(fix->session, NULL));
}

/* the cap: storing one more drops the one used longest ago */
static void
test_cap_drops_least_recently_used(void)
{
	g_autoptr(HtmxSession) s = htmx_session_new();
	g_autofree gchar *a = NULL;
	g_autofree gchar *b = NULL;
	g_autofree gchar *c = NULL;
	g_autofree gchar *d = NULL;
	guint i;

	g_assert_cmpuint(htmx_session_get_max_sessions(s), ==, 10000);
	htmx_session_set_max_sessions(s, 3);
	a = htmx_session_create(s);
	b = htmx_session_create(s);
	c = htmx_session_create(s);
	g_assert_cmpuint(htmx_session_get_count(s), ==, 3);

	/* a is used again: b is now the oldest */
	htmx_session_set_value(s, a, "user", "alice");
	d = htmx_session_create(s);
	g_assert_cmpuint(htmx_session_get_count(s), ==, 3);
	g_assert_true(htmx_session_exists(s, a));
	g_assert_false(htmx_session_exists(s, b));
	g_assert_true(htmx_session_exists(s, c));
	g_assert_true(htmx_session_exists(s, d));
	g_assert_cmpstr(htmx_session_get_value(s, a, "user"), ==, "alice");

	/* a flood of writes never grows it past the cap */
	for (i = 0; i < 1000; i++) {
		g_autofree gchar *id = htmx_session_create(s);

		htmx_session_set_value(s, id, "k", "v");
	}
	g_assert_cmpuint(htmx_session_get_count(s), ==, 3);

	/* lowering the cap shrinks the store at once */
	htmx_session_set_max_sessions(s, 1);
	g_assert_cmpuint(htmx_session_get_count(s), ==, 1);

	/* 0: no limit */
	htmx_session_set_max_sessions(s, 0);
	for (i = 0; i < 20; i++) {
		g_autofree gchar *id = htmx_session_create(s);

		(void)id;
	}
	g_assert_cmpuint(htmx_session_get_count(s), ==, 21);
}

/* an idle session expires; its values are gone, a busy one stays */
static void
test_idle_expiry(void)
{
	g_autoptr(HtmxSession) s = htmx_session_new();
	g_autofree gchar *idle = NULL;
	g_autofree gchar *busy = NULL;
	guint i;

	g_assert_cmpint(htmx_session_get_idle_timeout(s), ==, 24 * 60 * 60);
	htmx_session_set_idle_timeout(s, 1);
	idle = htmx_session_create(s);
	busy = htmx_session_create(s);
	htmx_session_set_value(s, idle, "user", "alice");
	htmx_session_set_value(s, busy, "user", "bob");
	for (i = 0; i < 4; i++) {
		g_usleep(G_USEC_PER_SEC * 3 / 10);
		htmx_session_set_value(s, busy, "seen", "yes");
	}
	g_assert_false(htmx_session_exists(s, idle));
	g_assert_null(htmx_session_get_value(s, idle, "user"));
	g_assert_true(htmx_session_exists(s, busy));
	g_assert_cmpstr(htmx_session_get_value(s, busy, "user"), ==, "bob");
	g_assert_cmpuint(htmx_session_get_count(s), ==, 1);

	/* making room drops expired sessions before live ones */
	htmx_session_set_max_sessions(s, 2);
	{
		g_autofree gchar *fresh = NULL;

		g_usleep(G_USEC_PER_SEC * 11 / 10);
		fresh = htmx_session_create(s);
		g_assert_cmpuint(htmx_session_get_count(s), ==, 1);
		g_assert_true(htmx_session_exists(s, fresh));
	}
}

/* a lifetime ends even a busy session */
static void
test_lifetime(void)
{
	g_autoptr(HtmxSession) s = htmx_session_new();
	g_autofree gchar *id = NULL;
	guint i;

	htmx_session_set_idle_timeout(s, 0);
	htmx_session_set_lifetime(s, 1);
	g_assert_cmpint(htmx_session_get_lifetime(s), ==, 1);
	id = htmx_session_create(s);
	for (i = 0; i < 4; i++) {
		g_usleep(G_USEC_PER_SEC * 3 / 10);
		if (i < 2) {
			htmx_session_set_value(s, id, "seen", "yes");
			g_assert_true(htmx_session_exists(s, id));
		}
	}
	g_assert_false(htmx_session_exists(s, id));
}

/* derived CSRF tokens: one per session, rotation replaces them */
static void
test_csrf_tokens(void)
{
	g_autoptr(HtmxSession) s = htmx_session_new();
	g_autoptr(HtmxSession) other_store = htmx_session_new();
	g_autoptr(HtmxCsrf) csrf = htmx_csrf_new(s);
	g_autoptr(HtmxCsrf) other_csrf = htmx_csrf_new(other_store);
	g_autofree gchar *a = htmx_session_create(s);
	g_autofree gchar *b = htmx_session_create(s);
	g_autofree gchar *foreign = htmx_session_create(other_store);
	const gchar *rotated;

	/* ids from another store do not verify here */
	g_assert_true(htmx_session_id_is_valid(s, a));
	g_assert_false(htmx_session_id_is_valid(s, foreign));
	g_assert_false(htmx_session_id_is_valid(other_store, a));

	/* nothing stored yet: no token is taken from nothing */
	g_assert_false(htmx_csrf_validate_token(csrf, a, ""));
	g_assert_false(htmx_csrf_validate_token(csrf, a, NULL));
	g_assert_false(htmx_csrf_validate_token(other_csrf, a, "anything"));

	/* rotation stores a random token, which then is the only one */
	rotated = htmx_csrf_generate_token(csrf, b);
	g_assert_nonnull(rotated);
	g_assert_true(htmx_csrf_validate_token(csrf, b, rotated));
	g_assert_false(htmx_csrf_validate_token(csrf, a, rotated));
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	g_test_add("/session-bounds/anonymous-stores-nothing", Fixture, NULL, fixture_set_up,
	           test_anonymous_stores_nothing, fixture_tear_down);
	g_test_add("/session-bounds/issued-id-is-kept", Fixture, NULL, fixture_set_up,
	           test_issued_id_is_kept, fixture_tear_down);
	g_test_add("/session-bounds/forged-id-is-replaced", Fixture, NULL, fixture_set_up,
	           test_forged_id_is_replaced, fixture_tear_down);
	g_test_add_func("/session-bounds/cap-drops-least-recently-used", test_cap_drops_least_recently_used);
	g_test_add_func("/session-bounds/idle-expiry", test_idle_expiry);
	g_test_add_func("/session-bounds/lifetime", test_lifetime);
	g_test_add_func("/session-bounds/csrf-tokens", test_csrf_tokens);

	return g_test_run();
}
