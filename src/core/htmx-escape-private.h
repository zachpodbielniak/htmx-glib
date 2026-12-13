/*
 * htmx-escape-private.h - The one HTML escape
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Not installed.  Every place that puts outside text into markup --
 * element text, element attributes, HtmxAttribute, the template engine's
 * {{key}}, an error page -- goes through this, because the four private
 * copies it replaced had drifted: the element attribute escape left < > and
 * ' raw, HtmxAttribute left ' raw, and the 500 page escaped nothing.
 */

#ifndef HTMX_ESCAPE_PRIVATE_H
#define HTMX_ESCAPE_PRIVATE_H

#include <glib.h>

G_BEGIN_DECLS

/*
 * htmx_escape_html:
 * @text: (nullable): the text to escape
 *
 * Escapes the five characters that mean something in HTML: & < > " and '.
 * The result is safe as element text and as a value inside either a
 * double- or a single-quoted attribute, so there is no separate attribute
 * escape: the context-specific subsets are how the gaps arose.
 *
 * Returns: (transfer full): the escaped text, "" for %NULL
 */
gchar *
htmx_escape_html(const gchar *text);

G_END_DECLS

#endif /* HTMX_ESCAPE_PRIVATE_H */
