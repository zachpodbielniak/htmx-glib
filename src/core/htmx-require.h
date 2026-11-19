/*
 * htmx-require.h - A guard built from a predicate
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A yes-or-no about the request ("signed in") as a middleware, so the
 * rule is one wrapper instead of the first lines of every handler.
 *
 *   htmx_server_use(server, htmx_require_middleware,
 *                   htmx_require_new(signed_in, NULL, NULL, "/signin"),
 *                   (GDestroyNotify)htmx_require_free);
 */

#ifndef HTMX_REQUIRE_H
#define HTMX_REQUIRE_H

#include <glib-object.h>
#include "htmx-context.h"
#include "../htmx-types.h"

G_BEGIN_DECLS

/**
 * HtmxRequireFunc:
 * @context: the request context
 * @user_data: (closure): data given to htmx_require_new()
 *
 * Returns: %TRUE to let the request through
 */
typedef gboolean (*HtmxRequireFunc)(HtmxContext *context,
                                    gpointer     user_data);

typedef struct _HtmxRequire HtmxRequire;

/**
 * htmx_require_new:
 * @func: (scope notified) (closure user_data) (destroy destroy): the predicate
 * @user_data: (nullable): data for @func
 * @destroy: (nullable): frees @user_data
 * @redirect_to: (nullable): where to send a refused request, or %NULL for 401
 *
 * Returns: (transfer full): a guard for htmx_require_middleware()
 */
HtmxRequire *
htmx_require_new(
	HtmxRequireFunc  func,
	gpointer         user_data,
	GDestroyNotify   destroy,
	const gchar     *redirect_to
);

/**
 * htmx_require_free:
 * @self: (nullable): an #HtmxRequire
 */
void
htmx_require_free(HtmxRequire *self);

/**
 * htmx_require_middleware:
 * @context: the request context
 * @next: (scope call) (closure next_data): continuation function
 * @next_data: continuation data
 * @user_data: an #HtmxRequire
 *
 * Calls next() when the predicate says yes.  Otherwise answers without
 * it: 401 with no redirect; with one, 303 and `Location`, or for an
 * htmx request 200 and `HX-Redirect` -- an XMLHttpRequest follows a 303
 * itself and would swap the sign-in page into the target.
 */
void
htmx_require_middleware(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(HtmxRequire, htmx_require_free)

G_END_DECLS

#endif /* HTMX_REQUIRE_H */
