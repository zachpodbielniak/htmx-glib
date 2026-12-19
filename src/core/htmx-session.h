/*
 * htmx-session.h - Server-side session management
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * HtmxSession provides in-memory server-side session management.
 * It stores per-user state across requests using cookie-based
 * session IDs.
 *
 * Memory is bounded: ids are signed, so the middleware gives a new
 * visitor an id without storing anything, and a session is stored only
 * once a value is written to it.  Stored sessions expire after
 * htmx_session_set_idle_timeout() seconds unused (a day by default) and,
 * optionally, htmx_session_set_lifetime() seconds after they were made;
 * at most htmx_session_set_max_sessions() are kept (10000 by default),
 * the one used longest ago making room for a new one.
 *
 * Use htmx_session_middleware() with htmx_server_use() to
 * automatically load/save sessions for each request. Session
 * data is available via htmx_context_get_data(ctx, "htmx_session").
 */

#ifndef HTMX_SESSION_H
#define HTMX_SESSION_H

#include <glib-object.h>
#include "htmx-context.h"
#include "../htmx-types.h"

G_BEGIN_DECLS

#define HTMX_TYPE_SESSION (htmx_session_get_type())
G_DECLARE_FINAL_TYPE(HtmxSession, htmx_session, HTMX, SESSION, GObject)

/**
 * htmx_session_new:
 *
 * Creates a new in-memory session store with default settings.
 * Default cookie name is "htmx_sid", HttpOnly, SameSite=Lax.
 *
 * Returns: (transfer full): a new #HtmxSession
 */
HtmxSession *
htmx_session_new(void);

/**
 * htmx_session_set_cookie_name:
 * @self: an #HtmxSession
 * @name: the cookie name for session IDs
 *
 * Sets the cookie name used for session tracking.
 */
void
htmx_session_set_cookie_name(HtmxSession *self, const gchar *name);

/**
 * htmx_session_get_cookie_name:
 * @self: an #HtmxSession
 *
 * Gets the cookie name used for session tracking.
 *
 * Returns: (transfer none): the cookie name
 */
const gchar *
htmx_session_get_cookie_name(HtmxSession *self);

/**
 * htmx_session_set_max_age:
 * @self: an #HtmxSession
 * @max_age: cookie max age in seconds (-1 for session cookie)
 *
 * Sets the Max-Age attribute for session cookies.
 */
void
htmx_session_set_max_age(HtmxSession *self, gint64 max_age);

/**
 * htmx_session_set_secure:
 * @self: an #HtmxSession
 * @secure: whether to set the Secure flag on session cookies
 *
 * Sets the Secure attribute for session cookies.
 */
void
htmx_session_set_secure(HtmxSession *self, gboolean secure);

/**
 * htmx_session_set_idle_timeout:
 * @self: an #HtmxSession
 * @seconds: how long a stored session may go unused; 0 for ever
 *
 * Sets how long a stored session lives without a request (a day by
 * default).  An expired session's values are gone; its id still works
 * and starts empty.
 */
void
htmx_session_set_idle_timeout(HtmxSession *self, gint64 seconds);

/**
 * htmx_session_get_idle_timeout:
 * @self: an #HtmxSession
 *
 * Returns: the idle timeout in seconds; 0 means never
 */
gint64
htmx_session_get_idle_timeout(HtmxSession *self);

/**
 * htmx_session_set_lifetime:
 * @self: an #HtmxSession
 * @seconds: how long a stored session lives at most; 0 for ever
 *
 * Sets an absolute limit on a stored session's life, counted from when
 * it was stored, however busy it is (none by default).
 */
void
htmx_session_set_lifetime(HtmxSession *self, gint64 seconds);

/**
 * htmx_session_get_lifetime:
 * @self: an #HtmxSession
 *
 * Returns: the lifetime in seconds; 0 means no limit
 */
gint64
htmx_session_get_lifetime(HtmxSession *self);

/**
 * htmx_session_set_max_sessions:
 * @self: an #HtmxSession
 * @max_sessions: how many sessions are stored at most; 0 for no limit
 *
 * Caps the store (10000 by default).  Storing one more first drops
 * expired sessions, then the one used longest ago.  Lowering the cap
 * below the number stored drops the least recently used at once.
 */
void
htmx_session_set_max_sessions(HtmxSession *self, guint max_sessions);

/**
 * htmx_session_get_max_sessions:
 * @self: an #HtmxSession
 *
 * Returns: the cap; 0 means no limit
 */
guint
htmx_session_get_max_sessions(HtmxSession *self);

/**
 * htmx_session_get_count:
 * @self: an #HtmxSession
 *
 * How many sessions are stored now (some may have expired and not been
 * dropped yet).  Ids issued to visitors with nothing stored are not
 * counted: they cost nothing.
 *
 * Returns: the number of stored sessions
 */
guint
htmx_session_get_count(HtmxSession *self);

/**
 * htmx_session_id_is_valid:
 * @self: an #HtmxSession
 * @session_id: (nullable): an id, typically from a cookie
 *
 * Whether this store issued @session_id: its HMAC verifies under the
 * store's key, compared in constant time.  Ids from another process (or
 * before a restart) do not.
 *
 * Returns: %TRUE for an id this store issued
 */
gboolean
htmx_session_id_is_valid(HtmxSession *self, const gchar *session_id);

/**
 * htmx_session_create:
 * @self: an #HtmxSession
 *
 * Creates a new session, stored at once (empty), and returns its ID.
 * The middleware does not call this: it issues ids without storing.
 *
 * Returns: (transfer full): the new session ID
 */
gchar *
htmx_session_create(HtmxSession *self);

/**
 * htmx_session_destroy:
 * @self: an #HtmxSession
 * @session_id: the session ID to destroy
 *
 * Destroys a session, removing all its data.
 */
void
htmx_session_destroy(HtmxSession *self, const gchar *session_id);

/**
 * htmx_session_exists:
 * @self: an #HtmxSession
 * @session_id: the session ID to check
 *
 * Checks if a session is stored (and has not expired).  An id the
 * middleware issued with nothing written to it is not stored.
 *
 * Returns: %TRUE if the session exists
 */
gboolean
htmx_session_exists(HtmxSession *self, const gchar *session_id);

/**
 * htmx_session_set_value:
 * @self: an #HtmxSession
 * @session_id: the session ID
 * @key: the data key
 * @value: (nullable): the data value
 *
 * Sets a value in a session, storing the session if it is not stored
 * yet (which may drop the least recently used one, see
 * htmx_session_set_max_sessions()).
 */
void
htmx_session_set_value(
	HtmxSession *self,
	const gchar *session_id,
	const gchar *key,
	const gchar *value
);

/**
 * htmx_session_get_value:
 * @self: an #HtmxSession
 * @session_id: the session ID
 * @key: the data key
 *
 * Gets a value from a session.
 *
 * Returns: (transfer none) (nullable): the value, or %NULL
 */
const gchar *
htmx_session_get_value(
	HtmxSession *self,
	const gchar *session_id,
	const gchar *key
);

/**
 * htmx_session_remove_value:
 * @self: an #HtmxSession
 * @session_id: the session ID
 * @key: the data key to remove
 *
 * Removes a value from a session.
 */
void
htmx_session_remove_value(
	HtmxSession *self,
	const gchar *session_id,
	const gchar *key
);

/**
 * htmx_session_middleware:
 * @context: the request context
 * @next: (scope call) (closure next_data): continuation function
 * @next_data: continuation data
 * @user_data: (type HtmxSession): the session store
 *
 * Middleware function for session management.
 * Loads session data from cookies and stores it on the context.
 * After the handler runs, sets the session cookie on the response.
 *
 * Session data is accessible via:
 * - htmx_context_get_data(ctx, "htmx_session_id") — session ID string
 * - htmx_context_get_data(ctx, "htmx_session") — the HtmxSession store
 *
 * Register with: htmx_server_use(server, htmx_session_middleware,
 *                                g_object_ref(session), g_object_unref)
 */
void
htmx_session_middleware(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
);

G_END_DECLS

#endif /* HTMX_SESSION_H */
