/*
 * htmx-escape.c - The one HTML escape
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "htmx-escape-private.h"
#include <string.h>

/*
 * htmx_escape_html:
 * @text: (nullable): the text to escape
 *
 * See htmx-escape-private.h.  ' becomes &#39; rather than &apos;, which
 * HTML 4 never defined.
 *
 * Returns: (transfer full): the escaped text
 */
gchar *
htmx_escape_html(const gchar *text)
{
	GString *escaped;
	const gchar *p;

	if (text == NULL) {
		return g_strdup("");
	}

	escaped = g_string_sized_new(strlen(text));

	for (p = text; *p != '\0'; p++) {
		switch (*p) {
		case '&':
			g_string_append(escaped, "&amp;");
			break;
		case '<':
			g_string_append(escaped, "&lt;");
			break;
		case '>':
			g_string_append(escaped, "&gt;");
			break;
		case '"':
			g_string_append(escaped, "&quot;");
			break;
		case '\'':
			g_string_append(escaped, "&#39;");
			break;
		default:
			g_string_append_c(escaped, *p);
			break;
		}
	}

	return g_string_free(escaped, FALSE);
}
