/*
 * htmx-request-log.c - One log line per request
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "htmx-request-log.h"
#include "htmx-request.h"
#include "htmx-response.h"

typedef struct {
	gchar  *method;
	gchar  *path;
	gint64  start;
} LogLine;

static void
log_line_free(gpointer data)
{
	LogLine *line = data;

	g_free(line->method);
	g_free(line->path);
	g_slice_free(LogLine, line);
}

static void
log_line_write(const LogLine *line, guint status)
{
	g_log(HTMX_REQUEST_LOG_DOMAIN, G_LOG_LEVEL_INFO, "%s %s %u %.3f ms",
	      line->method, line->path, status,
	      (g_get_monotonic_time() - line->start) / 1000.0);
}

static void
on_complete(HtmxResponse *deferred, HtmxResponse *response, gpointer data)
{
	(void)deferred;

	log_line_write(data, htmx_response_get_status(response));
}

void
htmx_request_log_middleware(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
){
	HtmxRequest *request = htmx_context_get_request(context);
	HtmxResponse *response;
	LogLine *line;

	(void)user_data;

	line = g_slice_new0(LogLine);
	line->method = g_strdup(htmx_method_to_string(htmx_request_get_method(request)));
	line->path = g_strdup(htmx_request_get_path(request));
	line->start = g_get_monotonic_time();

	next(context, next_data);

	/*
	 * A placeholder's own status is not the answer's.  The hook runs
	 * at once if the handler already completed it.
	 */
	response = htmx_context_get_response(context);
	if (response != NULL && htmx_response_is_deferred(response)) {
		htmx_response_on_complete(response, on_complete, line, log_line_free);
		return;
	}

	log_line_write(line, response != NULL ? htmx_response_get_status(response) : 404);
	log_line_free(line);
}
