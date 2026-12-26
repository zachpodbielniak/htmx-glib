/*
 * htmx-metrics.h - Request metrics and observability
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * HtmxMetrics collects request metrics (count, latency, status codes)
 * and exposes them via accessors and signals. Use as middleware for
 * automatic instrumentation.
 *
 * Signals:
 *   "request-completed" — emitted after each request with path, method,
 *                          status code, and latency in microseconds.
 */

#ifndef HTMX_METRICS_H
#define HTMX_METRICS_H

#include <glib-object.h>
#include "htmx-context.h"
#include "htmx-middleware.h"

G_BEGIN_DECLS

/**
 * HTMX_METRICS_MAX_PATHS:
 *
 * How many different paths are counted by htmx_metrics_get_path_count().
 * Paths are the clients' choice, so the table is bounded: past this many a
 * new path replaces the one asked for least.
 */
#define HTMX_METRICS_MAX_PATHS (1024)

/**
 * HTMX_METRICS_MAX_PATH_LENGTH:
 *
 * The longest path, in bytes, that is counted by itself.  A request to a
 * longer one is still in the totals and the status counts.
 */
#define HTMX_METRICS_MAX_PATH_LENGTH (1024)

#define HTMX_TYPE_METRICS (htmx_metrics_get_type())
G_DECLARE_FINAL_TYPE(HtmxMetrics, htmx_metrics, HTMX, METRICS, GObject)

/**
 * htmx_metrics_new:
 *
 * Creates a new metrics collector.
 *
 * Returns: (transfer full): a new #HtmxMetrics
 */
HtmxMetrics *
htmx_metrics_new(void);

/**
 * htmx_metrics_get_total_requests:
 * @self: an #HtmxMetrics
 *
 * Returns: the total number of requests processed
 */
guint64
htmx_metrics_get_total_requests(HtmxMetrics *self);

/**
 * htmx_metrics_get_average_latency_us:
 * @self: an #HtmxMetrics
 *
 * Returns: the average request latency in microseconds, or 0 if no requests
 */
guint64
htmx_metrics_get_average_latency_us(HtmxMetrics *self);

/**
 * htmx_metrics_get_status_count:
 * @self: an #HtmxMetrics
 * @status_code: the HTTP status code
 *
 * Returns: the number of responses with this status code
 */
guint64
htmx_metrics_get_status_count(HtmxMetrics *self,
                               guint        status_code);

/**
 * htmx_metrics_get_path_count:
 * @self: an #HtmxMetrics
 * @path: the request path
 *
 * At most %HTMX_METRICS_MAX_PATHS paths are kept, those asked for least
 * making room for new ones, so this is 0 for a path that was dropped.
 *
 * Returns: the number of requests to this path
 */
guint64
htmx_metrics_get_path_count(HtmxMetrics *self,
                             const gchar *path);

/**
 * htmx_metrics_get_n_paths:
 * @self: an #HtmxMetrics
 *
 * Returns: how many different paths have a count now; never more than
 *   %HTMX_METRICS_MAX_PATHS
 */
guint
htmx_metrics_get_n_paths(HtmxMetrics *self);

/**
 * htmx_metrics_reset:
 * @self: an #HtmxMetrics
 *
 * Resets all counters to zero.
 */
void
htmx_metrics_reset(HtmxMetrics *self);

/**
 * htmx_metrics_middleware:
 * @context: the request context
 * @next: continuation
 * @next_data: (closure next): continuation data
 * @user_data: (closure): the #HtmxMetrics instance
 *
 * Middleware function. Records timing, status codes, and path hits.
 * Emits "request-completed" after each request.  A deferred response is
 * recorded when its answer comes, with the answer's status and the whole
 * time it took.
 */
void
htmx_metrics_middleware(HtmxContext        *context,
                         HtmxMiddlewareNext  next,
                         gpointer            next_data,
                         gpointer            user_data);

G_END_DECLS

#endif /* HTMX_METRICS_H */
