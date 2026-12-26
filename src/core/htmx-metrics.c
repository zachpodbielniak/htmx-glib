/*
 * htmx-metrics.c - Request metrics and observability implementation
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "htmx-metrics.h"
#include "htmx-str-hash-private.h"
#include "htmx-request.h"
#include "htmx-response.h"
#include <string.h>

enum {
	SIGNAL_REQUEST_COMPLETED,
	N_SIGNALS
};

static guint signals[N_SIGNALS] = { 0 };

struct _HtmxMetrics {
	GObject     parent_instance;
	guint64     total_requests;
	guint64     total_latency_us;
	GHashTable *status_counts;  /* GUINT_TO_POINTER(status) -> GUINT_TO_POINTER(count) */
	GHashTable *path_counts;    /* gchar* -> GSIZE_TO_POINTER(count); bounded */
	GMutex      lock;
};

G_DEFINE_FINAL_TYPE(HtmxMetrics, htmx_metrics, G_TYPE_OBJECT)

static void
htmx_metrics_finalize(GObject *object)
{
	HtmxMetrics *self = HTMX_METRICS(object);

	g_hash_table_unref(self->status_counts);
	g_hash_table_unref(self->path_counts);
	g_mutex_clear(&self->lock);

	G_OBJECT_CLASS(htmx_metrics_parent_class)->finalize(object);
}

static void
htmx_metrics_class_init(HtmxMetricsClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	object_class->finalize = htmx_metrics_finalize;

	/**
	 * HtmxMetrics::request-completed:
	 * @metrics: the metrics instance
	 * @path: the request path
	 * @method: the HTTP method string
	 * @status_code: the response status code
	 * @latency_us: the request latency in microseconds
	 *
	 * Emitted after each request completes.
	 */
	signals[SIGNAL_REQUEST_COMPLETED] = g_signal_new(
		"request-completed",
		G_TYPE_FROM_CLASS(klass),
		G_SIGNAL_RUN_LAST,
		0,
		NULL, NULL,
		NULL,
		G_TYPE_NONE,
		4,
		G_TYPE_STRING,   /* path */
		G_TYPE_STRING,   /* method */
		G_TYPE_UINT,     /* status_code */
		G_TYPE_UINT64    /* latency_us */
	);
}

static void
htmx_metrics_init(HtmxMetrics *self)
{
	self->total_requests = 0;
	self->total_latency_us = 0;
	self->status_counts = g_hash_table_new(g_direct_hash, g_direct_equal);
	self->path_counts = g_hash_table_new_full(htmx_str_hash, g_str_equal, g_free, NULL);
	g_mutex_init(&self->lock);
}

HtmxMetrics *
htmx_metrics_new(void)
{
	return g_object_new(HTMX_TYPE_METRICS, NULL);
}

guint64
htmx_metrics_get_total_requests(HtmxMetrics *self)
{
	guint64 val;

	g_return_val_if_fail(HTMX_IS_METRICS(self), 0);

	g_mutex_lock(&self->lock);
	val = self->total_requests;
	g_mutex_unlock(&self->lock);

	return val;
}

guint64
htmx_metrics_get_average_latency_us(HtmxMetrics *self)
{
	guint64 val;

	g_return_val_if_fail(HTMX_IS_METRICS(self), 0);

	g_mutex_lock(&self->lock);
	val = (self->total_requests > 0)
		? self->total_latency_us / self->total_requests
		: 0;
	g_mutex_unlock(&self->lock);

	return val;
}

guint64
htmx_metrics_get_status_count(HtmxMetrics *self,
                               guint        status_code)
{
	guint64 val;

	g_return_val_if_fail(HTMX_IS_METRICS(self), 0);

	g_mutex_lock(&self->lock);
	val = GPOINTER_TO_SIZE(g_hash_table_lookup(self->status_counts,
	                                            GUINT_TO_POINTER(status_code)));
	g_mutex_unlock(&self->lock);

	return val;
}

guint64
htmx_metrics_get_path_count(HtmxMetrics *self,
                             const gchar *path)
{
	guint64 val;

	g_return_val_if_fail(HTMX_IS_METRICS(self), 0);
	g_return_val_if_fail(path != NULL, 0);

	g_mutex_lock(&self->lock);
	val = GPOINTER_TO_SIZE(g_hash_table_lookup(self->path_counts, path));
	g_mutex_unlock(&self->lock);

	return val;
}

guint
htmx_metrics_get_n_paths(HtmxMetrics *self)
{
	guint val;

	g_return_val_if_fail(HTMX_IS_METRICS(self), 0);

	g_mutex_lock(&self->lock);
	val = g_hash_table_size(self->path_counts);
	g_mutex_unlock(&self->lock);

	return val;
}

void
htmx_metrics_reset(HtmxMetrics *self)
{
	g_return_if_fail(HTMX_IS_METRICS(self));

	g_mutex_lock(&self->lock);
	self->total_requests = 0;
	self->total_latency_us = 0;
	g_hash_table_remove_all(self->status_counts);
	g_hash_table_remove_all(self->path_counts);
	g_mutex_unlock(&self->lock);
}

/*
 * Counts one request to @path; called with the lock held.
 *
 * The path is the client's choice, so the table is bounded in both
 * directions: a path longer than HTMX_METRICS_MAX_PATH_LENGTH is not
 * counted by itself, and once HTMX_METRICS_MAX_PATHS are known a new one
 * replaces the path asked for least.  A flood of made-up paths then
 * pushes out its own entries (each asked for once), not those of the
 * pages that are really used.
 */
static void
count_path(HtmxMetrics *self, const gchar *path)
{
	gsize count;

	if (path == NULL || strlen(path) > HTMX_METRICS_MAX_PATH_LENGTH) {
		return;
	}

	count = GPOINTER_TO_SIZE(g_hash_table_lookup(self->path_counts, path));
	if (count == 0 &&
	    g_hash_table_size(self->path_counts) >= HTMX_METRICS_MAX_PATHS) {
		GHashTableIter iter;
		gpointer key;
		gpointer value;
		const gchar *least = NULL;
		gsize least_count = G_MAXSIZE;

		/* no count is lower than one, so the first of those will do */
		g_hash_table_iter_init(&iter, self->path_counts);
		while (least_count > 1 && g_hash_table_iter_next(&iter, &key, &value)) {
			if (GPOINTER_TO_SIZE(value) < least_count) {
				least = (const gchar *)key;
				least_count = GPOINTER_TO_SIZE(value);
			}
		}
		if (least != NULL) {
			g_hash_table_remove(self->path_counts, least);
		}
	}
	g_hash_table_insert(self->path_counts, g_strdup(path),
	                    GSIZE_TO_POINTER(count + 1));
}

/* One request on its way: what is recorded when its answer is known. */
typedef struct {
	HtmxMetrics *metrics;
	gchar       *path;
	const gchar *method;   /* static */
	gint64       start;
} Pending;

static void
pending_free(gpointer data)
{
	Pending *pending = (Pending *)data;

	g_object_unref(pending->metrics);
	g_free(pending->path);
	g_free(pending);
}

/* Counts @pending, answered now with @status_code, and tells listeners. */
static void
record(Pending *pending, guint status_code)
{
	HtmxMetrics *self = pending->metrics;
	guint64 latency_us;
	gsize old_count;

	latency_us = (guint64)(g_get_monotonic_time() - pending->start);

	g_mutex_lock(&self->lock);

	self->total_requests++;
	self->total_latency_us += latency_us;

	/* Increment status count */
	old_count = GPOINTER_TO_SIZE(g_hash_table_lookup(self->status_counts,
	                                                  GUINT_TO_POINTER(status_code)));
	g_hash_table_insert(self->status_counts,
	                    GUINT_TO_POINTER(status_code),
	                    GSIZE_TO_POINTER(old_count + 1));

	count_path(self, pending->path);

	g_mutex_unlock(&self->lock);

	/* Emit signal (outside lock) */
	g_signal_emit(self, signals[SIGNAL_REQUEST_COMPLETED], 0,
	              pending->path, pending->method, status_code, latency_us);
}

/* The answer to a deferred response has come: its status is the real one. */
static void
on_complete(HtmxResponse *deferred, HtmxResponse *response, gpointer user_data)
{
	(void)deferred;

	record((Pending *)user_data, htmx_response_get_status(response));
}

void
htmx_metrics_middleware(HtmxContext        *context,
                         HtmxMiddlewareNext  next,
                         gpointer            next_data,
                         gpointer            user_data)
{
	HtmxRequest *request;
	HtmxResponse *response;
	Pending *pending;

	request = htmx_context_get_request(context);

	pending = g_new0(Pending, 1);
	pending->metrics = g_object_ref(HTMX_METRICS(user_data));
	pending->path = g_strdup(htmx_request_get_path(request));
	pending->method = htmx_method_to_string(htmx_request_get_method(request));
	pending->start = g_get_monotonic_time();

	/* Run the rest of the pipeline */
	next(context, next_data);

	/*
	 * A placeholder's status and the time until it was returned are not
	 * the answer's: count the request when the answer comes.
	 */
	response = htmx_context_get_response(context);
	if (response != NULL && htmx_response_is_deferred(response)) {
		htmx_response_on_complete(response, on_complete, pending, pending_free);
		return;
	}

	/* no response at all is what the server answers with a 404 */
	record(pending, (response != NULL) ? htmx_response_get_status(response) : 404);
	pending_free(pending);
}
