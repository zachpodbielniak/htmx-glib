/*
 * test-escape.c - Every road from text into markup escapes all five
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * There were four private escapes and they disagreed: an element's
 * attribute values kept < > and ' raw, HtmxAttribute kept ' raw, and the
 * 500 page escaped nothing.  So `<script>` in agent text reached a page
 * raw inside a title=, and a value in a single-quoted attribute could end
 * it.  Each test here goes through a different public door with the same
 * hostile string and asserts the exact output, so a door that skips the
 * shared escape fails by name.
 */

#include <htmx-glib.h>
#include <string.h>

#define HOSTILE "<script>\"'&"
#define ESCAPED "&lt;script&gt;&quot;&#39;&amp;"

/*
 * assert_no_raw_specials:
 * @text: escaped text, with no markup of its own around it
 *
 * The ticket's wording: none of < > " ' survives.  & is not checked here,
 * because it legitimately starts every character reference.
 */
static void
assert_no_raw_specials(const gchar *text)
{
	g_assert_null(strchr(text, '<'));
	g_assert_null(strchr(text, '>'));
	g_assert_null(strchr(text, '"'));
	g_assert_null(strchr(text, '\''));
}

/*
 * The case the ticket names: an attribute set on an element.
 */
static void
test_element_attribute_value(void)
{
	g_autoptr(HtmxDiv) div = htmx_div_new();
	g_autofree gchar *html = NULL;
	const gchar *start;
	g_autofree gchar *value = NULL;

	htmx_element_set_attribute(HTMX_ELEMENT(div), "title", HOSTILE);
	html = htmx_element_render(HTMX_ELEMENT(div));

	g_assert_cmpstr(html, ==, "<div title=\"" ESCAPED "\"></div>");

	/* And by the ticket's own measure, independent of the exact spelling */
	start = strstr(html, "title=\"") + strlen("title=\"");
	value = g_strndup(start, strlen(start) - strlen("\"></div>"));
	assert_no_raw_specials(value);
}

static void
test_element_id_and_class(void)
{
	g_autoptr(HtmxSpan) span = htmx_span_new();
	g_autofree gchar *html = NULL;

	htmx_element_set_id(HTMX_ELEMENT(span), HOSTILE);
	htmx_element_add_class(HTMX_ELEMENT(span), HOSTILE);
	html = htmx_element_render(HTMX_ELEMENT(span));

	g_assert_cmpstr(html, ==,
	                "<span id=\"" ESCAPED "\" class=\"" ESCAPED "\"></span>");
}

static void
test_element_text(void)
{
	g_autoptr(HtmxP) p = htmx_p_new();
	g_autofree gchar *html = NULL;

	htmx_node_set_text_content(HTMX_NODE(p), HOSTILE);
	html = htmx_element_render(HTMX_ELEMENT(p));

	g_assert_cmpstr(html, ==, "<p>" ESCAPED "</p>");
}

/*
 * HtmxAttribute was the second copy, and it left ' raw.
 */
static void
test_boxed_attribute(void)
{
	g_autoptr(HtmxAttribute) attr = htmx_attribute_new("data-x", HOSTILE);
	g_autofree gchar *rendered = htmx_attribute_render(attr);

	g_assert_cmpstr(rendered, ==, "data-x=\"" ESCAPED "\"");
}

static void
test_template_variable(void)
{
	g_autoptr(HtmxTemplateEngine) engine = htmx_template_engine_new();
	g_autoptr(GHashTable) context = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *out = NULL;

	context = g_hash_table_new(g_str_hash, g_str_equal);
	g_hash_table_insert(context, (gpointer)"v", (gpointer)HOSTILE);

	out = htmx_template_engine_render_string(engine, "<b title='{{v}}'>{{v}}</b>",
	                                         context, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(out, ==, "<b title='" ESCAPED "'>" ESCAPED "</b>");
}

/*
 * htmx_response_error() put its message into the page unescaped.
 */
static void
test_error_page_message(void)
{
	g_autoptr(HtmxResponse) response = htmx_response_error(HOSTILE);

	g_assert_cmpstr(htmx_response_get_content(response), ==,
	                "<h1>500 Internal Server Error</h1><p>" ESCAPED "</p>");
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/escape/element-attribute-value",
	                test_element_attribute_value);
	g_test_add_func("/escape/element-id-and-class",
	                test_element_id_and_class);
	g_test_add_func("/escape/element-text", test_element_text);
	g_test_add_func("/escape/boxed-attribute", test_boxed_attribute);
	g_test_add_func("/escape/template-variable", test_template_variable);
	g_test_add_func("/escape/error-page-message", test_error_page_message);

	return g_test_run();
}
