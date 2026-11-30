/*
 * htmx-str-hash-private.h - A string hash nobody outside can aim at
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Not installed.  For the hash tables whose keys come from a request.
 */

#ifndef HTMX_STR_HASH_PRIVATE_H
#define HTMX_STR_HASH_PRIVATE_H

#include <glib.h>

G_BEGIN_DECLS

/*
 * htmx_siphash24:
 * @data: (array length=length): the bytes to hash
 * @length: how many bytes
 * @k0: the first half of the key, little-endian
 * @k1: the second half of the key, little-endian
 *
 * SipHash-2-4.  Separate from htmx_str_hash() so that it can be checked
 * against the published test vectors, which need a known key.
 *
 * Returns: the 64-bit hash
 */
guint64
htmx_siphash24(
	gconstpointer data,
	gsize         length,
	guint64       k0,
	guint64       k1
);

/*
 * htmx_str_hash:
 * @key: a NUL-terminated string
 *
 * A #GHashFunc that pairs with g_str_equal() as g_str_hash() does, keyed
 * with a secret drawn from the kernel once per process.  The value is
 * different in every process and must not be stored or sent anywhere.
 *
 * Returns: the hash of @key
 */
guint
htmx_str_hash(gconstpointer key);

G_END_DECLS

#endif /* HTMX_STR_HASH_PRIVATE_H */
