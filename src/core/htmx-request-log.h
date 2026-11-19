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

/**
 * HTMX_REQUEST_LOG_DOMAIN:
 *
 * The log domain of htmx_request_log_middleware()'s lines.
 */
#define HTMX_REQUEST_LOG_DOMAIN "htmx-request"

/**
 * htmx_request_log_middleware:
 * @context: the request context
 * @next: (scope call) (closure next_data): continuation function
 * @next_data: continuation data
 * @user_data: unused
 *
 * Logs "METHOD /path STATUS 1.234 ms" through g_log() at
 * %G_LOG_LEVEL_INFO in %HTMX_REQUEST_LOG_DOMAIN, so it is silent unless
 * `G_MESSAGES_DEBUG` names the domain.  A deferred answer is logged
 * when it is completed; no response at all is logged as the 404 the
 * server answers.
 *
 * Register with: htmx_server_use(server, htmx_request_log_middleware,
 *                                NULL, NULL)
 * or put it in one route's middleware.
 */
void
htmx_request_log_middleware(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
);

G_END_DECLS

#endif /* HTMX_REQUEST_LOG_H */
