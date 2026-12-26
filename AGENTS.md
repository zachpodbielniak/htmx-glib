# htmx-glib Development Guidelines

## Project Overview

htmx-glib is a GObject-based library for building HTMX-powered web applications in C. It provides typed HTML element classes and server-side rendering capabilities.

## Code Style

### Element Creation - Use Typed Element Classes

**ALWAYS** use the explicit typed element classes (e.g., `HtmxDiv`, `HtmxForm`, `HtmxButton`) instead of the low-level `HtmxBuilder` API.

**Correct approach:**
```c
static HtmxDiv *
render_content(void)
{
    g_autoptr(HtmxDiv) container = htmx_div_new();
    g_autoptr(HtmxP) paragraph = htmx_p_new();
    g_autoptr(HtmxButton) button = htmx_button_new_with_label("Click me");

    htmx_element_add_class(HTMX_ELEMENT(container), "content");
    htmx_node_set_text_content(HTMX_NODE(paragraph), "Hello world");

    htmx_node_add_child(HTMX_NODE(container), HTMX_NODE(paragraph));
    htmx_node_add_child(HTMX_NODE(container), HTMX_NODE(button));

    return (HtmxDiv *)g_steal_pointer(&container);
}
```

**Incorrect approach (do NOT use):**
```c
/* Do NOT use HtmxBuilder for element creation */
static gchar *
render_content(void)
{
    g_autoptr(HtmxBuilder) builder = htmx_builder_new();

    htmx_builder_begin(builder, "div");
    htmx_builder_class(builder, "content");
    htmx_builder_begin(builder, "p");
    htmx_builder_text(builder, "Hello world");
    htmx_builder_end(builder);
    htmx_builder_end(builder);

    return htmx_builder_render(builder);
}
```

### When to Use HtmxBuilder

The `HtmxBuilder` API should **only** be used for:
- Full HTML document structure (`<!DOCTYPE>`, `<html>`, `<head>`, `<body>`)
- Inline `<style>` and `<script>` tags
- Raw HTML injection via `htmx_builder_raw_html()`

See `examples/blog-layout.c` for the correct pattern: typed elements for content, builder only for document wrapper.

### Available Element Types

Common element types in `src/element/`:
- **Container**: `HtmxDiv`, `HtmxSpan`, `HtmxSection`, `HtmxArticle`, `HtmxMain`, `HtmxAside`
- **Text**: `HtmxP`, `HtmxHeading` (h1-h6), `HtmxStrong`, `HtmxEm`, `HtmxCode`, `HtmxPre`
- **Links**: `HtmxA`
- **Lists**: `HtmxUl`, `HtmxOl`, `HtmxLi`
- **Forms**: `HtmxForm`, `HtmxInput`, `HtmxButton`, `HtmxLabel`, `HtmxTextarea`, `HtmxSelect`
- **Tables**: `HtmxTable`, `HtmxThead`, `HtmxTbody`, `HtmxTr`, `HtmxTh`, `HtmxTd`
- **Semantic**: `HtmxHeader`, `HtmxFooter`, `HtmxNav`, `HtmxFigure`, `HtmxFigcaption`
- **Media**: `HtmxImg`, `HtmxVideo`, `HtmxAudio`

### Element API Patterns

```c
/* Create element */
g_autoptr(HtmxDiv) div = htmx_div_new();

/* Set ID */
htmx_element_set_id(HTMX_ELEMENT(div), "my-id");

/* Add CSS class */
htmx_element_add_class(HTMX_ELEMENT(div), "my-class");

/* Set arbitrary attribute */
htmx_element_set_attribute(HTMX_ELEMENT(div), "data-value", "123");

/* Set HTMX attributes */
htmx_element_set_attribute(HTMX_ELEMENT(div), "hx-get", "/api/data");
htmx_element_set_attribute(HTMX_ELEMENT(div), "hx-target", "#result");
htmx_element_set_attribute(HTMX_ELEMENT(div), "hx-swap", "innerHTML");

/* Set text content */
htmx_node_set_text_content(HTMX_NODE(div), "Hello");

/* Add child elements */
htmx_node_add_child(HTMX_NODE(parent), HTMX_NODE(child));

/* Render to HTML string */
g_autofree gchar *html = htmx_element_render(HTMX_ELEMENT(div));
```

### Return Patterns

Functions that build elements should return the typed element, not a string:

```c
/* Return typed element for composition */
static HtmxArticle *
render_article(BlogPost *post)
{
    g_autoptr(HtmxArticle) article = htmx_article_new();
    /* ... build element ... */
    return (HtmxArticle *)g_steal_pointer(&article);
}

/* Use in parent */
{
    g_autoptr(HtmxArticle) article = render_article(post);
    htmx_node_add_child(HTMX_NODE(container), HTMX_NODE(article));
}
```

### Memory Management

- Use `g_autoptr()` for automatic cleanup
- Use `g_steal_pointer()` when returning ownership
- Use `g_autofree` for strings that should be freed

```c
static HtmxDiv *
render_something(void)
{
    g_autoptr(HtmxDiv) div = htmx_div_new();
    g_autofree gchar *text = g_strdup_printf("Count: %d", count);

    htmx_node_set_text_content(HTMX_NODE(div), text);

    return (HtmxDiv *)g_steal_pointer(&div);
}
```

## File Organization

- `src/core/` - Server, router, request/response handling
- `src/element/` - HTML element types
- `src/model/` - Data models (headers, attributes, etc.)
- `examples/` - Example applications
- `tests/` - GLib-based tests

## Streaming (SSE)

A route that streams returns `htmx_response_new_streaming()`, which tells
`htmx_response_apply()` to leave the message alone.  Without it the
router applies an ordinary response over the top -- replacing
`Content-Type` and appending a body -- and returning `NULL` is the 404
path, so neither works.

```c
static HtmxResponse *
handle_events(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	HtmxSseConnection *conn;

	conn = htmx_sse_connection_new(htmx_request_get_message(request));

	/* The connection outlives this call.  Something has to own it --
	 * here, the timer that writes to it. */
	g_signal_connect(conn, "closed", G_CALLBACK(on_closed), NULL);
	g_timeout_add_seconds(1, push_an_event, conn);

	return htmx_response_new_streaming();
}
```

`htmx_sse_connection_new()` sets the status, the SSE headers, chunked
encoding and the pause for you.  The chunked encoding is not optional:
without it libsoup takes the body's length at the moment the handler
returns as the `Content-Length`, writes exactly that, and finishes -- so
the stream delivers whatever the handler wrote inline and nothing after
it.

Connect to `HtmxSseConnection::closed` and drop whatever the connection
owns.  A browser tab closes without saying anything at the HTTP level, so
that signal is the only thing that will ever tell you.  It fires exactly
once, whichever of the three routes gets there first: the peer hanging
up, soup finishing the message, or your own `htmx_sse_connection_close()`.

**A value cannot end its line.**  An event stream ends a line at CRLF, a
lone CR or a lone LF, and a line starting with a field name *is* that
field, so a raw CR or LF inside a value lets the rest of it forge a field
or a whole event (VENTURE #834).  `htmx_sse_connection_send_event()` sends
each line of `data` -- split on all three -- as its own `data:` field, and
the comment of `htmx_sse_connection_send_comment()` as one comment line per
line.  `event` and `id` are single-line fields; a CR or LF in either is sent
as a space rather than refusing the event, so the text survives and cannot
start another field.  `tests/test-streaming.c`
(`/streaming/a-value-cannot-end-its-line`) splits the received stream the
way a browser does and lists every field.

## Answers that come later: deferred and threaded responses

A route handler's return value is the answer, so a handler that has to
wait -- on another service, on a slow query -- used to hold the whole
server while it waited.  Two kinds of placeholder fix that:

- `htmx_response_new_deferred()`: return it and keep a reference; the
  server pauses the message and the main loop goes on serving others.
  Later, on the loop's thread, `htmx_response_complete(deferred, answer)`
  writes the answer and resumes the message.
- `htmx_response_new_threaded(func, data, destroy)`: `func` runs on a GIO
  worker thread and returns the answer, which is completed back on the
  calling thread's main context.  The caller may drop its reference at
  once.  `func` must not touch anything that belongs to the main thread.

```c
static HtmxResponse *
compute(GCancellable *cancellable, gpointer user_data)
{
	return htmx_response_new_with_content(expensive_but_thread_safe(user_data));
}

static HtmxResponse *
handle_report(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return htmx_response_new_threaded(compute, g_strdup(params_id(params)), g_free);
}
```

Traps, each pinned by `tests/test-deferred.c`:

- **Middleware sees the placeholder.** Code after `next()` that reads or
  changes the response must check `htmx_response_is_deferred()` and do
  its work in `htmx_response_on_complete()`.  Hooks run in registration
  order, which for middleware is innermost first -- the order its
  post-`next()` code would have run in.  A hook registered on a
  placeholder already completed inside its handler runs at once.
  The library's own (session cookie, metrics, compression, request log)
  all do; `tests/test-deferred-middleware.c` holds them to it.
- **A placeholder finalized without an answer answers 500 and warns.**
  Keep a reference until you complete it.
- **A vanished client is not noticed early.**  libsoup stops watching a
  paused connection, so `htmx_response_get_cancellable()` may only be
  cancelled when the answer is written.  It is a hint that work can
  stop, never a promise.  Completing an abandoned placeholder is safe.
- **Complete on the loop's thread.**  The message belongs to it.  The
  threaded form does this for you.

## Counters keyed by what a client sends

`HtmxMetrics` counts requests per path, and the path is the client's
choice: unbounded, a loop over made-up paths grew the process for as long
as it ran.  `HTMX_METRICS_MAX_PATHS` paths are kept, a new one replacing
the one asked for least, so a flood pushes out its own entries and not
those of pages in real use; a path over `HTMX_METRICS_MAX_PATH_LENGTH`
bytes is only in the totals.  Any other table keyed by request data needs
a bound too (`HtmxSession` has its own).

## The listen backlog

libsoup binds with GSocket's default backlog of 10.  A burst of clients
connecting at once overflows that: the kernel drops the SYNs and each
waits a second or more to retry, which looks exactly like a slow server.
`HtmxConfig`'s `listen-backlog` (default
`HTMX_CONFIG_DEFAULT_LISTEN_BACKLOG`, 1024; the kernel clamps it to
`net.core.somaxconn`) is applied to every socket the server binds by
calling `listen()` again on the descriptor (`htmx_server_apply_listen_backlog()`, public for a socket bound through the `SoupServer` directly) -- GSocket refuses
`g_socket_set_listen_backlog()` once a socket listens, and libsoup offers
no way to ask.  `/deferred/listen-backlog` opens 64 connections without
the loop running; with the old backlog the eleventh times out.

## Listening on more than one address

`htmx_server_start()` binds exactly one address, which cannot express
"the loopback and this one other interface".  `htmx_server_listen_on()`
is additive and may be called several times; using it at all opts out of
the configured host, so a server told explicitly where to listen is not
also given the config's default of every interface.

```c
htmx_server_listen_on(server, "127.0.0.1", 8790, &error);
htmx_server_listen_on(server, "100.84.12.7", 8790, &error);

/* Report what was bound, not what was asked for: an address whose bind
 * failed is the interesting case. */
uris = htmx_server_get_listen_uris(server);
```

## Anything unguessable comes from the kernel

`htmx_secret_new_hex()` in `core/htmx-secret.h`, and `htmx_secret_equals()`
to compare.  Never `g_uuid_string_random()` and never `g_random_*` for a
value somebody must not be able to predict: those are a pure function of
GLib's global `GRand`, a Mersenne Twister whose 624-word state is
recoverable from a few hundred consecutive outputs.

Session ids and CSRF tokens were both minted that way, and both are handed
to whoever asks for a page -- the session id in a `Set-Cookie`, the CSRF
token in the form -- so an attacker collects the generator's output by
loading pages and then computes everybody else's.  Nothing about the values
looks wrong; the generator is the whole defect, which is why the test for
it reseeds `g_random_set_seed()` and asserts the value does *not* repeat
rather than measuring how random it looks.

A UUID is still right for a filename or a correlation id.  The question is
whether guessing it gets anybody anything.

`htmx_secret_new_hex()` has no userspace fallback and aborts if neither
`getrandom(2)` nor `/dev/urandom` will answer.  A predictable session id is
not a degraded session id, it is somebody else's session, and it would be
indistinguishable from a working one from the outside.

## Sessions and CSRF

**`Set-Cookie` is emitted with `htmx_response_append_header()`.**
`htmx_response_add_header()` inserts into a hash table keyed by name, so
the last writer wins -- right for `Content-Type`, wrong for the one header
in HTTP whose design is that there is more than one of it.  The session
middleware runs after the handler on the way out, so through `add_header()`
it silently replaced any cookie the handler had set.

**There is one CSRF token per session and it does not rotate per request.**
A page renders the token into a form and submits it later, so anything that
replaces the token in between turns that submit into a 403 -- and a page
makes more than one request: a favicon, a stylesheet through the same
middleware stack, an `hx-get` that fills a panel, a second tab.
`htmx_csrf_middleware()` called `htmx_csrf_generate_token()` on every safe
request and did exactly that.  `htmx_csrf_generate_token()` still means
"mint a new one", for the application to call when the identity behind the
session changes.

**Method safety is read from the request's method string, not from
`HtmxMethod`.** The enum answered `HTMX_METHOD_GET` for every string it
did not recognise, so `method == HTMX_METHOD_GET` was not a test for GET:
HEAD and OPTIONS passed it, which is right, and so did `FROB`, `PROPFIND`
and anything else at all, which is a fail-open in the function whose
answer decides whether a credential is required.  The safe methods are
the four of RFC 9110 §9.2.1: GET, HEAD, OPTIONS, TRACE.

The enum has since been fixed (below), so an unrecognised method is no
longer a GET -- but the decision stays on the string.  OPTIONS and TRACE
are safe and have no member, so a list of enum values could not express
the set even now.

## A method nobody recognised is not a GET

`HtmxMethod` has `HTMX_METHOD_UNKNOWN`, appended so every value a caller
compiled against keeps its number.  There is **one** string-to-method
mapping, `htmx_method_from_string()`; `htmx-request.c` had a second,
hand-written `parse_method()` that listed the same five names and ended
`return HTMX_METHOD_GET`, and the two copies disagreed about exactly the
case that matters.  `htmx_method_from_string()` answers
`HTMX_METHOD_UNKNOWN` rather than the `-1` it used to, because `-1` is
not a member of the type: nothing switching over it is warned, and
nothing comparing against `HTMX_METHOD_GET` can see it.

So `FROB /page` no longer matches a route registered with
`htmx_router_get()`, and `FROB /static/x` is no longer served the file --
both gates went through the one substitution.  A route **cannot** be
registered for `HTMX_METHOD_UNKNOWN` (`htmx_router_add_route()` refuses
it), because that would be one route every unrecognised method reaches at
once.

`HTMX_METHOD_HEAD` is named for one reason: HEAD was the half of the
fall-through that was *right*.  RFC 9110 §9.3.2 makes HEAD identical to
GET but for the content, and libsoup drops the body on the way out, so
`route_method_matches()` matches HEAD against GET routes and the static
tree deliberately.  Without that clause the fix would have turned every
HEAD in every application on this library into a 404 while being
described as being about `FROB`.  OPTIONS and TRACE get no such clause --
answering them with whatever a GET route renders was never right.

`method_strings[]` is indexed by the enum value, so a member without an
entry is a read past the end of the array.  `test-enums.c` walks the
registered `GEnumClass` and round-trips every member rather than listing
them.

## A name that becomes a filename

Two places turn an outside name into a filename and read it:
`htmx_router_serve_static()` and the template engine's `load_template()`.
Both go through `htmx_path_is_inside()` (`core/htmx-path.h`), which
compares canonical paths and requires the separator after the root, so
`/srv/static-secrets` does not count as inside `/srv/static`.

The check used to be a static function beside the router, which made it a
rule about that one caller: a template name -- from
`htmx_template_engine_render(self, name, ...)` or from a `{{> name}}`
inside a template -- was joined with `g_build_filename()` and read, so
`../../etc/passwd` worked.

What it does not catch: `g_canonicalize_filename()` is lexical, so a
symlink inside the root pointing out of it is inside as far as this
function is concerned.  Resolving those needs the file to exist, which is
not true of every path a caller wants to check.

## One escape, for text and attributes alike

`htmx_escape_html()` (`core/htmx-escape-private.h`, not installed)
escapes `&`, `<`, `>`, `"` and `'`, and it is the only escape: element
text, element attributes (`id`, `class`, anything from
`htmx_element_set_attribute()`), `htmx_attribute_render()`, the template
engine's `{{key}}` and the message of `htmx_response_error()` all go
through it.  The result is safe as text and inside either a double- or a
single-quoted attribute.

There were four private copies, and they had drifted: an element's
attribute escape did only `"` and `&`, so `<script>` in an agent's text
reached a `title=` raw; `HtmxAttribute` left `'` raw, which ends a
single-quoted value; and the 500 page put its message into the HTML with
no escape at all.  A per-context subset is how each gap arose, so there is
no attribute-only escape to come back to.  `tests/test-escape.c` sends one
hostile string through every door and asserts the exact output.

Attribute *names* and tag names are written as given; they come from the
program, not from the request.

## `@error` is optional, so `*error` is not a pointer you have

`(out) (optional)` on a `GError **` means `NULL` is a legal thing to pass,
and every branch that wants to ask "did that fail?" needs a `GError *local`
plus `g_propagate_error()`.  `render_template_string()` read `*error`
unconditionally and segfaulted on a template naming a partial that is not
there.

## Compression

The compressed body is applied with `htmx_response_set_bytes()`.  It was
`htmx_response_set_content()`, which `g_strdup()`s and is written out with
`strlen()` -- and a gzip stream's third byte is zero, so every compressed
response was a three-byte body under a `Content-Encoding: gzip` promising
the rest.

The compression loop ends on `G_CONVERTER_FINISHED` and on nothing else.
"All the input has been consumed" is a different question: a deflate stream
is not finished until its final block, and a gzip stream is not finished
until the trailer after that.  A body zlib swallows in one pass -- a
megabyte of ordinary HTML does -- came out a few hundred bytes short of
right and decompressed to an error.  A length check cannot see it; the test
decompresses.

## One reader for `application/x-www-form-urlencoded`

`parse_query_string()` in `htmx-request.c` handles a URL's query string and
a POST body alike, because they are the same encoding and differ only in
where they arrive.  There was a separate `parse_form_data()` that wrapped
it and added the `+`-means-space substitution, so a GET form and an
`hx-get` came back with literal `+` characters where the spaces were while
the same form as a POST came back correct.

The substitution happens **before** the `%XX` unescaping, so a genuine plus
sent as `%2B` still decodes to `+`.  The other order cannot tell the two
apart, because by then they are both `+`.

## What a request may cost

Parsing runs on the main loop, before any middleware, for anybody who can
connect.  So its cost has to be bounded by the size of what was sent.

- A hash table whose **keys come from a request** uses `htmx_str_hash()`
  (`htmx-str-hash-private.h`) with `g_str_equal()`.  `g_str_hash()` is djb2
  with no seed: names that all collide can be written in advance, and
  inserting them costs the square of their number.  `htmx_str_hash()` is
  SipHash-2-4 under a key drawn from the kernel once per process.  Lookups
  by callers do not change.
- A query string or a urlencoded body of more than
  `HTMX_REQUEST_MAX_FIELDS` (10240) fields is not read at all; a prefix
  would look like a form submitted that way.  `HtmxServer` answers 413
  before the middleware, so the request log and the metrics do not see it.
  Code that builds its own `HtmxRequest` asks
  `htmx_request_has_too_many_fields()`.
- `htmx_uploaded_file_parse_multipart()` refuses a boundary that is empty
  or over 70 bytes (RFC 2046, 5.1.1) and a body of more than
  `HTMX_REQUEST_MAX_FIELDS` parts, both as `HTMX_ERROR_INVALID_REQUEST`.
  It searches with `memmem()`: the body is binary, and a nested loop costs
  the two lengths multiplied.
- **The body itself is capped while it arrives**
  (`htmx_config_set_max_body_size()`, default
  `HTMX_CONFIG_DEFAULT_MAX_BODY_SIZE`, 64 MiB; 0 turns it off).  libsoup
  reads a whole body into memory and only then calls the handler, so every
  middleware -- authentication included -- used to run after an
  unauthenticated client had made the server hold whatever it sent
  (VENTURE #823).  `HtmxServer` connects to each message's `got-headers`
  (a declared `Content-Length` over the cap) and `got-chunk` (a body,
  chunked or falsely declared, that grows past it).  Setting a status in
  `got-headers` is **not** enough: libsoup still reads the entire body and
  only skips the handler.  So an HTTP/1 request over the cap has its
  connection stolen, gets a fixed `413 Payload Too Large` with
  `Connection: close`, has its write side shut, and what the client is
  still sending is read and discarded for at most two seconds or 1 MiB
  before the close -- closing with unread data sends a reset, and a client
  still writing would see that instead of the 413.  HTTP/2 cannot give up
  its stream; there the body stops accumulating and the 413 follows the
  read.  Either way the bytes already read are wiped and no middleware,
  handler, `request-finished` or request log sees the request.
  `tests/test-body-cap.c` drives it with a raw socket: libsoup's client
  would send the body it was given.

## One route's middleware, a log line, and a guard

`htmx_server_use()` wraps every request.  A concern that belongs to one
route goes on that route: `htmx_router_add_route_full()` takes an
`HtmxMiddleware` (reference taken; `NULL` is the old `add_route()`).  It
runs inside the server's middleware, on that same `HtmxContext`, after
the route has matched, and the route callback is its terminal step --
so what the outer middleware stored is visible here.  Setting a response
and not calling `next()` answers for the route; the callback does not
run.  The verb helpers are unchanged.

`htmx_router_dispatch()` is the router's half of the server's terminal
step.  `htmx_router_match()` goes through it on a context of its own and
returns new references to the params and the response, so a guard holds
in a direct `match()` too.  No match leaves the out-param `NULL`.

`htmx_request_log_middleware()` writes `METHOD /path STATUS 1.234 ms`
through `g_log()` in the domain and at the level given to
`htmx_request_log_new()` (one non-fatal level; the domain may be
`NULL`).  A deferred answer is logged when it is completed, with the
answer's status, not the placeholder's.  No response at all is the 404
the server answers.  A placeholder finalized without
`htmx_response_complete()` is the 500 in that response's finalizer; the
log's completion hook is destroyed with it and does not run, so that
500 is not a line.

`htmx_require_middleware()` calls `next()` when its `HtmxRequireFunc`
returns true.  Otherwise it answers with the status passed to
`htmx_require_new()` and an empty body, and does not call `next()`.  A
redirect (a target, and a 3xx status) sets `Location`.  An htmx request
gets 200 and `HX-Redirect` instead: an XMLHttpRequest follows a 3xx
itself and would swap the target page into the element.
`htmx_response_redirect()` is that header, not an HTTP redirect.

Both functions are ordinary `HtmxMiddlewareFunc`s.  On the server, or on
one route.

## Testing a route without a server

`htmx_request_new_for_path()` builds a request with no `SoupServerMessage`
behind it, so `htmx_router_match()` can be exercised directly.  Use it for
the cases a real client cannot send -- libsoup normalises and rejects a
lot before a handler ever runs, and those are the cases worth testing
hardest.  `htmx_request_get_message()` is `NULL` on such a request, so it
cannot be used with anything that streams.  `match()` does run the
route's own middleware; a guard that only existed behind the server
would pass every one of these tests.

## Building

```bash
make          # Build library
make examples # Build examples
make test     # Run tests
make clean    # Clean build artifacts
make GIR=1 gir  # .gir and .typelib (opt-in; nothing else needs them)
```

### `--library` is a stem and `--namespace` is not a prefix

`--library=$(LIB_NAME)` put `-llibhtmx-glib-1.0` on the scanner's own
link line, and `make GIR=1 gir` died with `cannot find
-llibhtmx-glib-1.0` every time anybody ran it.  `GIR_LIBRARY` in
`config.mk` is the same name without the `lib`.

`--namespace=HtmxGlib` implies an identifier prefix of `HtmxGlib` and a
symbol prefix of `htmx_glib_`, and every type here is `Htmx*` on
`htmx_*`, so the scanner disowned all of them: 1145 `Unknown namespace
for identifier` warnings under `--warn-all`.  `--identifier-prefix=Htmx`
and `--symbol-prefix=htmx` are what make the namespace and the C names
agree.

Fourteen warnings remain, all annotation gaps in public headers rather
than build failures: eleven callback arguments with no `(scope)`
(`htmx_middleware_run`, four `htmx_*_middleware` and six
`htmx_router_*`), a return with no `(element-type)`
(`htmx_extension_get_selectors`), a `(closure)` given an argument on a
callback *type* (`HtmxMiddlewareFunc`), and `htmx_node_append_html_content`
documented in both its header and its source.  Nothing consumes this
`.gir` yet, which is the only reason they are being reported rather than
fixed.

## Example Structure

Examples should follow this pattern (see `blog-layout.c`):

1. Data structures at top
2. Render functions returning typed elements
3. Route handlers using render functions
4. `main()` with server setup and route registration

## Route Handlers

```c
static HtmxResponse *
handle_something(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
    g_autoptr(HtmxResponse) response = htmx_response_new();

    /* Check for HTMX request vs full page load */
    if (htmx_request_is_htmx(request)) {
        /* Return partial HTML */
        g_autoptr(HtmxDiv) content = render_partial();
        g_autofree gchar *html = htmx_element_render(HTMX_ELEMENT(content));
        htmx_response_set_content(response, html);
    } else {
        /* Return full page */
        g_autofree gchar *html = render_full_page();
        htmx_response_set_content(response, html);
    }

    htmx_response_set_content_type(response, "text/html; charset=utf-8");
    return (HtmxResponse *)g_steal_pointer(&response);
}
```

## HTMX Patterns

### Navigation with History

```c
htmx_element_set_attribute(HTMX_ELEMENT(link), "hx-get", "/page");
htmx_element_set_attribute(HTMX_ELEMENT(link), "hx-target", "#main-content");
htmx_element_set_attribute(HTMX_ELEMENT(link), "hx-push-url", "true");
```

### Form Submission

```c
g_autoptr(HtmxForm) form = htmx_form_new();
htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-post", "/submit");
htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-target", "#result");
htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-swap", "innerHTML");
```

### Delete with Confirmation

```c
htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-delete", "/items/1");
htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-target", "#item-1");
htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-swap", "outerHTML");
htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-confirm", "Delete this item?");
```
