/*
 * htmx-request-log.h - One log line per request
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef HTMX_REQUEST_LOG_H
#define HTMX_REQUEST_LOG_H

#include <glib-object.h>
#include "htmx-context.h"
#include "../htmx-types.h"

G_BEGIN_DECLS

typedef struct _HtmxRequestLog HtmxRequestLog;

/**
 * htmx_request_log_new: (skip)
 * @log_domain: (nullable): the g_log() domain of each line
 * @log_level: one non-fatal level, e.g. %G_LOG_LEVEL_INFO
 *
 * Skipped by introspection: the result is an opaque struct that is only
 * ever the user data of a C middleware function, so a binding could do
 * nothing with it, and g-ir-scanner refuses a bare struct return.
 *
 * Returns: (transfer full): a request log for htmx_request_log_middleware()
 */
HtmxRequestLog *
htmx_request_log_new(
	const gchar    *log_domain,
	GLogLevelFlags  log_level
);

/**
 * htmx_request_log_free:
 * @self: (nullable): an #HtmxRequestLog
 */
void
htmx_request_log_free(HtmxRequestLog *self);

/**
 * htmx_request_log_middleware:
 * @context: the request context
 * @next: (scope call) (closure next_data): continuation function
 * @next_data: continuation data
 * @user_data: an #HtmxRequestLog
 *
 * Logs "METHOD /path STATUS 1.234 ms" through g_log() in the log's
 * domain and level.  A deferred answer is logged when it is completed;
 * no response at all is logged as the 404 the server answers.
 *
 *   htmx_server_use(server, htmx_request_log_middleware,
 *                   htmx_request_log_new("my-app", G_LOG_LEVEL_INFO),
 *                   (GDestroyNotify)htmx_request_log_free);
 */
void
htmx_request_log_middleware(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(HtmxRequestLog, htmx_request_log_free)

G_END_DECLS

#endif /* HTMX_REQUEST_LOG_H */
