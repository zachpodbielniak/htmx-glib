/*
 * htmx-session.c - Server-side session management implementation
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "htmx-session.h"
#include "htmx-cookie.h"
#include "htmx-secret.h"
#include <libsoup/soup.h>
#include <string.h>

/*
 * Bounds.
 *
 * The store used to keep every session it ever created, and the middleware
 * created one for every request that came without a valid cookie -- so a
 * client that never sent its cookie back (a crawler, curl in a loop, an
 * attacker) grew the process by a session per request, forever.  Three
 * things bound it now:
 *
 *  - Ids are signed (a random half and an HMAC of it under a key this
 *    store draws at creation), and an id that verifies is the visitor's
 *    whether or not anything is stored for it.  So the middleware hands a
 *    new visitor an id without storing anything; memory is spent only
 *    when a handler writes a value (htmx_session_set_value()).
 *  - Stored sessions expire: after idle_timeout seconds without a request
 *    (default a day) and, if set, lifetime seconds after they were made.
 *  - At most max_sessions are stored (default 10000); making one more
 *    first drops expired ones, then the one used longest ago.
 *
 * A key that dies with the store means ids issued before a restart no
 * longer verify; their holders get new ones, as they did before (the
 * sessions themselves were in memory and gone anyway).
 */
#define ID_RANDOM_BYTES    (16)
#define ID_MAC_BYTES       (16)
#define ID_LENGTH          ((ID_RANDOM_BYTES + ID_MAC_BYTES) * 2)
#define DEFAULT_IDLE       (24 * 60 * 60)
#define DEFAULT_MAX        (10000)

typedef struct {
	gchar      *id;          /* the key in sessions */
	GHashTable *values;      /* key -> value */
	gint64      created;     /* monotonic, microseconds */
	gint64      last_seen;   /* monotonic, microseconds */
	GList       link;        /* in lru; data is this entry */
} Entry;

struct _HtmxSession {
	GObject parent_instance;

	GHashTable *sessions;     /* session_id (gchar*, the entry's) -> Entry */
	GQueue      lru;          /* entries, most recently used first */
	guint8      key[32];      /* signs issued ids */
	gchar      *cookie_name;
	gint64      max_age;
	gboolean    secure;
	gboolean    http_only;
	gint64      idle_timeout; /* seconds; 0: never */
	gint64      lifetime;     /* seconds; 0: never */
	guint       max_sessions; /* 0: no limit */
};

G_DEFINE_FINAL_TYPE(HtmxSession, htmx_session, G_TYPE_OBJECT)

static void
entry_free(gpointer data)
{
	Entry *e = (Entry *)data;

	g_hash_table_unref(e->values);
	g_free(e->id);
	g_free(e);
}

static GHashTable *
session_data_new(void)
{
	/* values may be credentials (a CSRF token): wiped when freed */
	return g_hash_table_new_full(g_str_hash, g_str_equal, g_free, htmx_secret_free);
}

/* drops @e from the store */
static void
entry_remove(HtmxSession *self, Entry *e)
{
	g_queue_unlink(&self->lru, &e->link);
	g_hash_table_remove(self->sessions, e->id);
}

static gboolean
entry_expired(HtmxSession *self, Entry *e, gint64 now)
{
	if (self->idle_timeout > 0 &&
	    now - e->last_seen >= self->idle_timeout * G_USEC_PER_SEC) {
		return TRUE;
	}
	if (self->lifetime > 0 &&
	    now - e->created >= self->lifetime * G_USEC_PER_SEC) {
		return TRUE;
	}
	return FALSE;
}

/*
 * The stored session @session_id if it has not expired (an expired one is
 * dropped here); %NULL otherwise.  @touch counts this as a use.
 */
static Entry *
entry_lookup(HtmxSession *self, const gchar *session_id, gboolean touch)
{
	Entry *e;
	gint64 now;

	if (session_id == NULL) {
		return NULL;
	}
	e = (Entry *)g_hash_table_lookup(self->sessions, session_id);
	if (e == NULL) {
		return NULL;
	}
	now = g_get_monotonic_time();
	if (entry_expired(self, e, now)) {
		entry_remove(self, e);
		return NULL;
	}
	if (touch) {
		e->last_seen = now;
		g_queue_unlink(&self->lru, &e->link);
		g_queue_push_head_link(&self->lru, &e->link);
	}
	return e;
}

/*
 * Makes room for one more session: expired ones go first (the least
 * recently used are at the tail, where idle ones collect), then, while
 * the store is full, the one used longest ago.
 */
static void
make_room(HtmxSession *self)
{
	gint64 now = g_get_monotonic_time();
	GList *l;

	l = (self->idle_timeout > 0 || self->lifetime > 0) ? self->lru.tail : NULL;
	while (l != NULL) {
		GList *prev = l->prev;
		Entry *e = (Entry *)l->data;

		if (entry_expired(self, e, now)) {
			entry_remove(self, e);
		} else if (self->lifetime <= 0) {
			/*
			 * Only idleness expires sessions and the queue is in order
			 * of use: nothing nearer the head has been idle longer.
			 */
			break;
		}
		l = prev;
	}
	while (self->max_sessions > 0 &&
	       g_hash_table_size(self->sessions) >= self->max_sessions &&
	       self->lru.tail != NULL) {
		entry_remove(self, (Entry *)self->lru.tail->data);
	}
}

/* stores an empty session under @session_id (which has none) */
static Entry *
entry_create(HtmxSession *self, const gchar *session_id)
{
	Entry *e;

	make_room(self);
	e = g_new0(Entry, 1);
	e->id = g_strdup(session_id);
	e->values = session_data_new();
	e->created = g_get_monotonic_time();
	e->last_seen = e->created;
	e->link.data = e;
	g_hash_table_insert(self->sessions, e->id, e);
	g_queue_push_head_link(&self->lru, &e->link);
	return e;
}

/* the HMAC half of an id whose random half is @random_hex */
static gchar *
id_mac(HtmxSession *self, const gchar *random_hex)
{
	g_autoptr(GHmac) hmac = NULL;
	guint8 digest[32];
	gsize len = sizeof digest;
	GString *hex;
	guint i;

	hmac = g_hmac_new(G_CHECKSUM_SHA256, self->key, sizeof self->key);
	g_hmac_update(hmac, (const guchar *)random_hex, (gssize)strlen(random_hex));
	g_hmac_get_digest(hmac, digest, &len);
	hex = g_string_sized_new(ID_MAC_BYTES * 2 + 1);
	for (i = 0; i < ID_MAC_BYTES; i++) {
		g_string_append_printf(hex, "%02x", digest[i]);
	}
	htmx_secret_wipe(digest, sizeof digest);
	return g_string_free(hex, FALSE);
}

/* a new signed id: random hex, then its HMAC */
static gchar *
id_mint(HtmxSession *self)
{
	/*
	 * From the kernel, not from g_uuid_string_random().
	 *
	 * That call is a pure function of GLib's global GRand -- MT19937 --
	 * and this value goes out in a Set-Cookie, so an attacker collects
	 * the generator's output simply by asking for pages.  A few hundred
	 * of them recover its state, and every session id it has issued and
	 * will issue with it.
	 */
	g_autofree gchar *random_hex = htmx_secret_new_hex(ID_RANDOM_BYTES);
	g_autofree gchar *mac = id_mac(self, random_hex);

	return g_strconcat(random_hex, mac, NULL);
}

/* whether this store issued @session_id (the MAC compared in constant time) */
static gboolean
id_verifies(HtmxSession *self, const gchar *session_id)
{
	g_autofree gchar *random_hex = NULL;
	g_autofree gchar *mac = NULL;
	gsize i;

	if (session_id == NULL || strlen(session_id) != ID_LENGTH) {
		return FALSE;
	}
	for (i = 0; i < ID_LENGTH; i++) {
		if (!g_ascii_isxdigit(session_id[i]) || g_ascii_isupper(session_id[i])) {
			return FALSE;
		}
	}
	random_hex = g_strndup(session_id, ID_RANDOM_BYTES * 2);
	mac = id_mac(self, random_hex);
	return htmx_secret_equals(mac, session_id + ID_RANDOM_BYTES * 2);
}

static void
htmx_session_finalize(GObject *object)
{
	HtmxSession *self = HTMX_SESSION(object);

	/* the queue's links live in the entries the table frees */
	g_queue_init(&self->lru);
	g_hash_table_unref(self->sessions);
	htmx_secret_wipe(self->key, sizeof self->key);
	g_free(self->cookie_name);

	G_OBJECT_CLASS(htmx_session_parent_class)->finalize(object);
}

static void
htmx_session_class_init(HtmxSessionClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);

	object_class->finalize = htmx_session_finalize;
}

static void
htmx_session_init(HtmxSession *self)
{
	g_autofree gchar *key_hex = htmx_secret_new_hex(sizeof self->key);
	guint i;

	/* the entry owns its id, which is also the table's key */
	self->sessions = g_hash_table_new_full(g_str_hash, g_str_equal,
	                                       NULL, entry_free);
	g_queue_init(&self->lru);
	for (i = 0; i < sizeof self->key; i++) {
		self->key[i] = (guint8)((g_ascii_xdigit_value(key_hex[2 * i]) << 4) |
		                        g_ascii_xdigit_value(key_hex[2 * i + 1]));
	}
	htmx_secret_wipe(key_hex, strlen(key_hex));
	self->cookie_name = g_strdup("htmx_sid");
	self->max_age = -1;
	self->secure = FALSE;
	self->http_only = TRUE;
	self->idle_timeout = DEFAULT_IDLE;
	self->lifetime = 0;
	self->max_sessions = DEFAULT_MAX;
}

HtmxSession *
htmx_session_new(void)
{
	return g_object_new(HTMX_TYPE_SESSION, NULL);
}

void
htmx_session_set_cookie_name(HtmxSession *self, const gchar *name)
{
	g_return_if_fail(HTMX_IS_SESSION(self));
	g_return_if_fail(name != NULL);

	g_free(self->cookie_name);
	self->cookie_name = g_strdup(name);
}

const gchar *
htmx_session_get_cookie_name(HtmxSession *self)
{
	g_return_val_if_fail(HTMX_IS_SESSION(self), NULL);

	return self->cookie_name;
}

void
htmx_session_set_max_age(HtmxSession *self, gint64 max_age)
{
	g_return_if_fail(HTMX_IS_SESSION(self));

	self->max_age = max_age;
}

void
htmx_session_set_secure(HtmxSession *self, gboolean secure)
{
	g_return_if_fail(HTMX_IS_SESSION(self));

	self->secure = secure;
}

void
htmx_session_set_idle_timeout(HtmxSession *self, gint64 seconds)
{
	g_return_if_fail(HTMX_IS_SESSION(self));
	g_return_if_fail(seconds >= 0);

	self->idle_timeout = seconds;
}

gint64
htmx_session_get_idle_timeout(HtmxSession *self)
{
	g_return_val_if_fail(HTMX_IS_SESSION(self), 0);

	return self->idle_timeout;
}

void
htmx_session_set_lifetime(HtmxSession *self, gint64 seconds)
{
	g_return_if_fail(HTMX_IS_SESSION(self));
	g_return_if_fail(seconds >= 0);

	self->lifetime = seconds;
}

gint64
htmx_session_get_lifetime(HtmxSession *self)
{
	g_return_val_if_fail(HTMX_IS_SESSION(self), 0);

	return self->lifetime;
}

void
htmx_session_set_max_sessions(HtmxSession *self, guint max_sessions)
{
	g_return_if_fail(HTMX_IS_SESSION(self));

	self->max_sessions = max_sessions;
	/* lowered below what is stored: shrink now */
	while (max_sessions > 0 && g_hash_table_size(self->sessions) > max_sessions &&
	       self->lru.tail != NULL) {
		entry_remove(self, (Entry *)self->lru.tail->data);
	}
}

guint
htmx_session_get_max_sessions(HtmxSession *self)
{
	g_return_val_if_fail(HTMX_IS_SESSION(self), 0);

	return self->max_sessions;
}

guint
htmx_session_get_count(HtmxSession *self)
{
	g_return_val_if_fail(HTMX_IS_SESSION(self), 0);

	return g_hash_table_size(self->sessions);
}

gboolean
htmx_session_id_is_valid(HtmxSession *self, const gchar *session_id)
{
	g_return_val_if_fail(HTMX_IS_SESSION(self), FALSE);

	return id_verifies(self, session_id);
}

gchar *
htmx_session_create(HtmxSession *self)
{
	gchar *session_id;

	g_return_val_if_fail(HTMX_IS_SESSION(self), NULL);

	session_id = id_mint(self);
	entry_create(self, session_id);
	return session_id;
}

void
htmx_session_destroy(HtmxSession *self, const gchar *session_id)
{
	Entry *e;

	g_return_if_fail(HTMX_IS_SESSION(self));
	g_return_if_fail(session_id != NULL);

	e = (Entry *)g_hash_table_lookup(self->sessions, session_id);
	if (e != NULL) {
		entry_remove(self, e);
	}
}

gboolean
htmx_session_exists(HtmxSession *self, const gchar *session_id)
{
	g_return_val_if_fail(HTMX_IS_SESSION(self), FALSE);

	return entry_lookup(self, session_id, FALSE) != NULL;
}

void
htmx_session_set_value(
	HtmxSession *self,
	const gchar *session_id,
	const gchar *key,
	const gchar *value
){
	Entry *e;

	g_return_if_fail(HTMX_IS_SESSION(self));
	g_return_if_fail(session_id != NULL);
	g_return_if_fail(key != NULL);

	/* the first value is what stores a session */
	e = entry_lookup(self, session_id, TRUE);
	if (e == NULL) {
		e = entry_create(self, session_id);
	}

	g_hash_table_insert(e->values, g_strdup(key), g_strdup(value));
}

const gchar *
htmx_session_get_value(
	HtmxSession *self,
	const gchar *session_id,
	const gchar *key
){
	Entry *e;

	g_return_val_if_fail(HTMX_IS_SESSION(self), NULL);
	g_return_val_if_fail(session_id != NULL, NULL);
	g_return_val_if_fail(key != NULL, NULL);

	e = entry_lookup(self, session_id, FALSE);
	if (e == NULL) {
		return NULL;
	}

	return (const gchar *)g_hash_table_lookup(e->values, key);
}

void
htmx_session_remove_value(
	HtmxSession *self,
	const gchar *session_id,
	const gchar *key
){
	Entry *e;

	g_return_if_fail(HTMX_IS_SESSION(self));
	g_return_if_fail(session_id != NULL);
	g_return_if_fail(key != NULL);

	e = entry_lookup(self, session_id, FALSE);
	if (e != NULL) {
		g_hash_table_remove(e->values, key);
	}
}

/*
 * Extract session ID from the Cookie request header.
 */
static gchar *
get_session_id_from_request(HtmxRequest *request, const gchar *cookie_name)
{
	SoupServerMessage *msg;
	SoupMessageHeaders *headers;
	const gchar *cookie_header;
	g_autoptr(GHashTable) cookies = NULL;
	const gchar *session_id;

	msg = htmx_request_get_message(request);
	headers = soup_server_message_get_request_headers(msg);
	cookie_header = soup_message_headers_get_one(headers, "Cookie");

	if (cookie_header == NULL) {
		return NULL;
	}

	cookies = htmx_cookie_parse_request(cookie_header);
	session_id = (const gchar *)g_hash_table_lookup(cookies, cookie_name);

	if (session_id != NULL) {
		return g_strdup(session_id);
	}

	return NULL;
}

/* the Set-Cookie value that gives the visitor @session_id */
static gchar *
make_set_cookie(HtmxSession *self, const gchar *session_id)
{
	g_autoptr(HtmxCookie) cookie = NULL;

	cookie = htmx_cookie_new(self->cookie_name, session_id);
	htmx_cookie_set_max_age(cookie, self->max_age);
	htmx_cookie_set_secure(cookie, self->secure);
	htmx_cookie_set_http_only(cookie, self->http_only);

	return htmx_cookie_to_set_cookie(cookie);
}

/*
 * Appended, not added.  htmx_response_add_header() inserts into a hash
 * table keyed by name, so the last writer for "Set-Cookie" wins -- and
 * this middleware runs after the handler on the way out, so a handler
 * that set a cookie of its own lost it here, silently, with no second
 * header to notice missing.  Set-Cookie is the header in HTTP whose whole
 * design is that there is more than one of it;
 * htmx_response_append_header() is what says so, and this is the only
 * place in the library that needs it.
 */
static void
append_set_cookie(HtmxResponse *response, const gchar *cookie_str)
{
	htmx_response_append_header(response, "Set-Cookie", cookie_str);
}

/* the answer to a deferred response has come: the cookie goes on it */
static void
on_complete(HtmxResponse *deferred, HtmxResponse *response, gpointer user_data)
{
	(void)deferred;

	append_set_cookie(response, (const gchar *)user_data);
}

void
htmx_session_middleware(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
){
	HtmxSession *self = HTMX_SESSION(user_data);
	HtmxRequest *request;
	HtmxResponse *response;
	g_autofree gchar *session_id = NULL;
	gboolean is_new = FALSE;

	request = htmx_context_get_request(context);

	/*
	 * The visitor's id: a stored session (counted as used), or an id this
	 * store issued that has nothing stored yet, or else a new id.  A new
	 * id stores nothing: the cookie carries it, and memory is spent only
	 * if a handler writes a value.
	 */
	session_id = get_session_id_from_request(request, self->cookie_name);

	if (entry_lookup(self, session_id, TRUE) == NULL &&
	    !id_verifies(self, session_id)) {
		g_free(session_id);
		session_id = id_mint(self);
		is_new = TRUE;
	}

	/* Store session info on context */
	htmx_context_set_data(context, "htmx_session_id",
	                      g_strdup(session_id), g_free);
	htmx_context_set_data(context, "htmx_session",
	                      g_object_ref(self), g_object_unref);

	/* Continue pipeline */
	next(context, next_data);

	/*
	 * After handler: set the session cookie if the id is new.  A deferred
	 * response is only a placeholder whose headers are never sent, so for
	 * one the cookie waits and goes on the answer.
	 */
	response = htmx_context_get_response(context);
	if (is_new && response != NULL) {
		gchar *cookie_str = make_set_cookie(self, session_id);

		if (htmx_response_is_deferred(response)) {
			htmx_response_on_complete(response, on_complete,
			                          cookie_str, g_free);
		} else {
			append_set_cookie(response, cookie_str);
			g_free(cookie_str);
		}
	}
}
