/*
 * htmx-require.h - A guard built from a predicate
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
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
 * @user_data: data given to htmx_require_new()
 *
 * Returns: %TRUE to let the request through
 */
typedef gboolean (*HtmxRequireFunc)(HtmxContext *context,
                                    gpointer     user_data);

typedef struct _HtmxRequire HtmxRequire;

/**
 * htmx_require_new: (skip)
 * @func: (scope notified) (closure user_data) (destroy destroy): the predicate
 * @user_data: (nullable): data for @func
 * @destroy: (nullable): frees @user_data
 * @status: the status of a refusal, e.g. 401 or 403; with @redirect_to,
 *   a redirect status, e.g. 303
 * @redirect_to: (nullable): where to send a refused request
 *
 * Skipped by introspection: the result is an opaque struct that is only
 * ever the user data of a C middleware function, so a binding could do
 * nothing with it, and g-ir-scanner refuses a bare struct return.
 *
 * Returns: (transfer full): a guard for htmx_require_middleware()
 */
HtmxRequire *
htmx_require_new(
	HtmxRequireFunc  func,
	gpointer         user_data,
	GDestroyNotify   destroy,
	guint            status,
	const gchar     *redirect_to
);

/**
 * htmx_require_free:
 * @self: (nullable): an #HtmxRequire
 *
 * Frees a guard and calls the destroy notify given to htmx_require_new().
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
 * it, with the guard's status and an empty body.  With a redirect it
 * adds `Location`, except for an htmx request, which gets 200 and
 * `HX-Redirect` instead -- an XMLHttpRequest follows a redirect itself
 * and would swap the target page into the element.
 *
 *   htmx_server_use(server, htmx_require_middleware,
 *                   htmx_require_new(my_predicate, NULL, NULL, 403, NULL),
 *                   (GDestroyNotify)htmx_require_free);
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
