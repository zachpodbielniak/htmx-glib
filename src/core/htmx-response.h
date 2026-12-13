/*
 * htmx-response.h - HTMX response builder
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * This file defines the HtmxResponse GObject which provides a fluent
 * interface for building HTTP responses with HTMX headers.
 */

#ifndef HTMX_RESPONSE_H
#define HTMX_RESPONSE_H

#include <glib-object.h>
#include <libsoup/soup.h>
#include "htmx-enums.h"
#include "model/htmx-headers.h"
#include "model/htmx-swap.h"

G_BEGIN_DECLS

#define HTMX_TYPE_RESPONSE (htmx_response_get_type())
G_DECLARE_FINAL_TYPE(HtmxResponse, htmx_response, HTMX, RESPONSE, GObject)

/**
 * htmx_response_new:
 *
 * Creates a new empty #HtmxResponse.
 *
 * Returns: (transfer full): a new #HtmxResponse
 */
HtmxResponse *
htmx_response_new(void);

/**
 * htmx_response_new_with_content:
 * @content: HTML content
 *
 * Creates a new #HtmxResponse with the given HTML content.
 *
 * Returns: (transfer full): a new #HtmxResponse
 */
HtmxResponse *
htmx_response_new_with_content(const gchar *content);

/**
 * htmx_response_new_streaming:
 *
 * Creates a response meaning "the handler has taken this message over".
 *
 * A route handler that streams -- Server-Sent Events, or a body written a
 * chunk at a time -- has already set the status, the headers and the body
 * on the #SoupServerMessage it took from htmx_request_get_message().
 * htmx_response_apply() leaves such a response entirely alone, which is
 * what makes streaming reachable from the router at all: applying an
 * ordinary response replaces Content-Type and appends a body, and
 * returning %NULL is the 404 path.
 *
 * Returns: (transfer full): a new #HtmxResponse
 */
HtmxResponse *
htmx_response_new_streaming(void);

/**
 * htmx_response_is_streaming:
 * @self: an #HtmxResponse
 *
 * Whether @self means the handler owns the message.
 *
 * Returns: %TRUE if htmx_response_apply() will do nothing
 */
gboolean
htmx_response_is_streaming(HtmxResponse *self);

/**
 * HtmxResponseCompleteFunc:
 * @deferred: the placeholder being completed
 * @response: the final response, which the hook may still change
 * @user_data: (closure): data given to htmx_response_on_complete()
 *
 * Called when a deferred response is completed, before the answer is
 * written.  This is where middleware does what it would otherwise have
 * done after next() returned -- set a header, record the status.
 */
typedef void (*HtmxResponseCompleteFunc)(HtmxResponse *deferred,
                                         HtmxResponse *response,
                                         gpointer      user_data);

/**
 * HtmxResponseThreadFunc:
 * @cancellable: cancelled when the client is known to have gone (see
 *   htmx_response_get_cancellable())
 * @user_data: (closure): data given to htmx_response_new_threaded()
 *
 * Computes a response on a worker thread.  It must not touch anything
 * that belongs to the main thread.
 *
 * Returns: (transfer full) (nullable): the response; %NULL answers 500
 */
typedef HtmxResponse *(*HtmxResponseThreadFunc)(GCancellable *cancellable,
                                                gpointer      user_data);

/**
 * htmx_response_new_deferred:
 *
 * Creates a placeholder for an answer that is not ready yet.
 *
 * A route handler returns it and keeps a reference.  The server pauses
 * the message instead of answering, so the main loop goes on serving
 * other requests, and writes whatever is later passed to
 * htmx_response_complete().  Complete it on the thread that runs the
 * server's main loop.  A placeholder finalized without being completed
 * answers 500 and warns.
 *
 * Middleware that looks at the response after next() sees the
 * placeholder; it should check htmx_response_is_deferred() and register
 * its post-processing with htmx_response_on_complete().
 *
 * Returns: (transfer full): a new deferred #HtmxResponse
 */
HtmxResponse *
htmx_response_new_deferred(void);

/**
 * htmx_response_new_threaded:
 * @func: (scope notified) (closure user_data) (destroy destroy): computes the answer on a worker thread
 * @user_data: data for @func
 * @destroy: (nullable): frees @user_data, on the calling thread's main context
 *
 * Creates a deferred response whose answer is computed by @func on a
 * GIO worker thread and written back on the calling thread's main
 * context.  The placeholder keeps itself alive until then; the caller
 * may drop its reference at once.
 *
 * Returns: (transfer full): a new deferred #HtmxResponse
 */
HtmxResponse *
htmx_response_new_threaded(
	HtmxResponseThreadFunc func,
	gpointer               user_data,
	GDestroyNotify         destroy
);

/**
 * htmx_response_is_deferred:
 * @self: an #HtmxResponse
 *
 * Returns: %TRUE if @self is a placeholder for a later answer
 */
gboolean
htmx_response_is_deferred(HtmxResponse *self);

/**
 * htmx_response_is_completed:
 * @self: an #HtmxResponse
 *
 * Returns: %TRUE once htmx_response_complete() has been called on @self
 */
gboolean
htmx_response_is_completed(HtmxResponse *self);

/**
 * htmx_response_get_cancellable:
 * @self: a deferred #HtmxResponse
 *
 * The cancellable is cancelled when libsoup reports the client gone.
 * libsoup does not watch a paused connection, so that may be only when
 * the answer is written: treat it as a hint that work can stop, never
 * as a promise that a vanished client is noticed at once.
 *
 * Returns: (transfer none): a cancellable cancelled when the client is
 *   known to have disconnected
 */
GCancellable *
htmx_response_get_cancellable(HtmxResponse *self);

/**
 * htmx_response_on_complete:
 * @self: a deferred #HtmxResponse, not yet completed
 * @func: (scope notified) (closure user_data) (destroy destroy): the hook
 * @user_data: data for @func
 * @destroy: (nullable): frees @user_data
 *
 * Registers a hook run, in registration order, when @self is completed.
 */
void
htmx_response_on_complete(
	HtmxResponse             *self,
	HtmxResponseCompleteFunc  func,
	gpointer                  user_data,
	GDestroyNotify            destroy
);

/**
 * htmx_response_complete:
 * @self: a deferred #HtmxResponse
 * @response: (transfer none): the final, non-deferred response
 *
 * Gives a placeholder its answer: runs the completion hooks, writes
 * @response onto the paused message and resumes it.  If the client has
 * already gone, nothing is written.  Call it once, on the thread that
 * runs the server's main loop.
 */
void
htmx_response_complete(
	HtmxResponse *self,
	HtmxResponse *response
);

/**
 * htmx_response_set_content:
 * @self: an #HtmxResponse
 * @content: HTML content
 *
 * Sets the response content.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_set_content(
	HtmxResponse *self,
	const gchar  *content
);

/**
 * htmx_response_set_bytes:
 * @self: a #HtmxResponse
 * @bytes: (nullable): the body
 *
 * Sets the response body to bytes rather than to a string.
 *
 * htmx_response_set_content() takes a NUL-terminated string, which is
 * right for HTML and cannot carry a PNG: the first zero byte would end
 * the body, so an image served that way arrives truncated at a length
 * that depends on the picture.  Bytes win over content when both are
 * set.
 *
 * Returns: (transfer none): @self, for chaining
 */
HtmxResponse *
htmx_response_set_bytes(
	HtmxResponse *self,
	GBytes       *bytes
);

/**
 * htmx_response_get_bytes:
 * @self: a #HtmxResponse
 *
 * The body bytes, if this response was given any.
 *
 * Returns: (transfer none) (nullable): the bytes
 */
GBytes *
htmx_response_get_bytes(HtmxResponse *self);

/**
 * htmx_response_get_content:
 * @self: an #HtmxResponse
 *
 * Gets the response content.
 *
 * Returns: (transfer none) (nullable): the response content
 */
const gchar *
htmx_response_get_content(HtmxResponse *self);

/**
 * htmx_response_append_header:
 * @self: an #HtmxResponse
 * @name: header name
 * @value: header value
 *
 * Adds a header that may appear more than once.
 *
 * htmx_response_add_header() keeps one value per name, which is right
 * for Content-Type and wrong for `Set-Cookie` -- the one header whose
 * whole purpose is to appear several times. Five cookies added through
 * it arrive as one, and the four that were overwritten are simply not
 * set, with nothing to say so.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_append_header(
	HtmxResponse *self,
	const gchar  *name,
	const gchar  *value
);

/**
 * htmx_response_set_status:
 * @self: an #HtmxResponse
 * @status_code: HTTP status code
 *
 * Sets the HTTP status code.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_set_status(
	HtmxResponse *self,
	guint         status_code
);

/**
 * htmx_response_get_status:
 * @self: an #HtmxResponse
 *
 * Gets the HTTP status code.
 *
 * Returns: the status code
 */
guint
htmx_response_get_status(HtmxResponse *self);

/**
 * htmx_response_set_content_type:
 * @self: an #HtmxResponse
 * @content_type: MIME type
 *
 * Sets the Content-Type header.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_set_content_type(
	HtmxResponse *self,
	const gchar  *content_type
);

/**
 * htmx_response_add_header:
 * @self: an #HtmxResponse
 * @name: header name
 * @value: header value
 *
 * Adds a custom header to the response.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_add_header(
	HtmxResponse *self,
	const gchar  *name,
	const gchar  *value
);

/**
 * htmx_response_get_headers:
 * @self: an #HtmxResponse
 *
 * Gets the HTMX response headers builder.
 *
 * Returns: (transfer none): the #HtmxResponseHeaders
 */
HtmxResponseHeaders *
htmx_response_get_headers(HtmxResponse *self);

/*
 * HTMX response header setters (fluent interface)
 */

/**
 * htmx_response_location:
 * @self: an #HtmxResponse
 * @location: location value
 *
 * Sets the HX-Location header.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_location(
	HtmxResponse *self,
	const gchar  *location
);

/**
 * htmx_response_push_url:
 * @self: an #HtmxResponse
 * @url: URL to push
 *
 * Sets the HX-Push-Url header.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_push_url(
	HtmxResponse *self,
	const gchar  *url
);

/**
 * htmx_response_redirect:
 * @self: an #HtmxResponse
 * @url: URL to redirect to
 *
 * Sets the HX-Redirect header.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_redirect(
	HtmxResponse *self,
	const gchar  *url
);

/**
 * htmx_response_refresh:
 * @self: an #HtmxResponse
 *
 * Sets the HX-Refresh header to trigger a full page refresh.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_refresh(HtmxResponse *self);

/**
 * htmx_response_replace_url:
 * @self: an #HtmxResponse
 * @url: URL to replace
 *
 * Sets the HX-Replace-Url header.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_replace_url(
	HtmxResponse *self,
	const gchar  *url
);

/**
 * htmx_response_reswap:
 * @self: an #HtmxResponse
 * @swap_style: the swap style
 *
 * Sets the HX-Reswap header to override the swap behavior.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_reswap(
	HtmxResponse *self,
	HtmxSwapStyle swap_style
);

/**
 * htmx_response_reswap_with_config:
 * @self: an #HtmxResponse
 * @swap: the swap configuration
 *
 * Sets the HX-Reswap header with full swap configuration.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_reswap_with_config(
	HtmxResponse   *self,
	const HtmxSwap *swap
);

/**
 * htmx_response_retarget:
 * @self: an #HtmxResponse
 * @target: CSS selector for new target
 *
 * Sets the HX-Retarget header.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_retarget(
	HtmxResponse *self,
	const gchar  *target
);

/**
 * htmx_response_reselect:
 * @self: an #HtmxResponse
 * @selector: CSS selector for content selection
 *
 * Sets the HX-Reselect header.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_reselect(
	HtmxResponse *self,
	const gchar  *selector
);

/**
 * htmx_response_trigger:
 * @self: an #HtmxResponse
 * @event: event name or JSON
 *
 * Sets the HX-Trigger header.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_trigger(
	HtmxResponse *self,
	const gchar  *event
);

/**
 * htmx_response_trigger_after_settle:
 * @self: an #HtmxResponse
 * @event: event name or JSON
 *
 * Sets the HX-Trigger-After-Settle header.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_trigger_after_settle(
	HtmxResponse *self,
	const gchar  *event
);

/**
 * htmx_response_trigger_after_swap:
 * @self: an #HtmxResponse
 * @event: event name or JSON
 *
 * Sets the HX-Trigger-After-Swap header.
 *
 * Returns: (transfer none): @self for chaining
 */
HtmxResponse *
htmx_response_trigger_after_swap(
	HtmxResponse *self,
	const gchar  *event
);

/**
 * htmx_response_apply:
 * @self: an #HtmxResponse
 * @message: a #SoupServerMessage
 *
 * Applies the response to a SoupServerMessage.
 */
void
htmx_response_apply(
	HtmxResponse      *self,
	SoupServerMessage *message
);

/*
 * Convenience constructors for common responses
 */

/**
 * htmx_response_empty:
 *
 * Creates an empty 200 OK response with no content.
 *
 * Returns: (transfer full): a new #HtmxResponse
 */
HtmxResponse *
htmx_response_empty(void);

/**
 * htmx_response_stop_polling:
 *
 * Creates a 286 response to stop HTMX polling.
 *
 * Returns: (transfer full): a new #HtmxResponse
 */
HtmxResponse *
htmx_response_stop_polling(void);

/**
 * htmx_response_not_found:
 *
 * Creates a 404 Not Found response.
 *
 * Returns: (transfer full): a new #HtmxResponse
 */
HtmxResponse *
htmx_response_not_found(void);

/**
 * htmx_response_error:
 * @message: (nullable): error message, as plain text
 *
 * Creates a 500 Internal Server Error response.  @message is HTML-escaped
 * into the page, so it cannot carry markup.
 *
 * Returns: (transfer full): a new #HtmxResponse
 */
HtmxResponse *
htmx_response_error(const gchar *message);

G_END_DECLS

#endif /* HTMX_RESPONSE_H */
