/*
 * htmx-require.c - A guard built from a predicate
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "htmx-require.h"
#include "htmx-request.h"
#include "htmx-response.h"

struct _HtmxRequire {
	HtmxRequireFunc  func;
	gpointer         user_data;
	GDestroyNotify   destroy;
	guint            status;
	gchar           *redirect_to;
};

HtmxRequire *
htmx_require_new(
	HtmxRequireFunc  func,
	gpointer         user_data,
	GDestroyNotify   destroy,
	guint            status,
	const gchar     *redirect_to
){
	HtmxRequire *self;

	g_return_val_if_fail(func != NULL, NULL);
	g_return_val_if_fail(status >= 100 && status <= 599, NULL);
	g_return_val_if_fail(redirect_to == NULL || (status >= 300 && status <= 399), NULL);

	self = g_slice_new0(HtmxRequire);
	self->func = func;
	self->user_data = user_data;
	self->destroy = destroy;
	self->status = status;
	self->redirect_to = g_strdup(redirect_to);

	return self;
}

void
htmx_require_free(HtmxRequire *self)
{
	if (self == NULL) {
		return;
	}

	if (self->destroy != NULL) {
		self->destroy(self->user_data);
	}
	g_free(self->redirect_to);
	g_slice_free(HtmxRequire, self);
}

void
htmx_require_middleware(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
){
	HtmxRequire *self = user_data;
	HtmxResponse *refused;

	if (self->func(context, self->user_data)) {
		next(context, next_data);
		return;
	}

	refused = htmx_response_new();

	if (self->redirect_to != NULL &&
	    htmx_request_is_htmx(htmx_context_get_request(context))) {
		htmx_response_redirect(refused, self->redirect_to);
	} else {
		htmx_response_set_status(refused, self->status);
		if (self->redirect_to != NULL) {
			htmx_response_add_header(refused, "Location", self->redirect_to);
		}
	}

	htmx_context_set_response(context, refused);
}
