/*
 * htmx-str-hash.c - A string hash nobody outside can aim at
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "htmx-str-hash-private.h"
#include "htmx-secret.h"

#include <string.h>

#define ROTL64(x, b) (((x) << (b)) | ((x) >> (64 - (b))))

/* One SipRound over the four state words. */
#define SIPROUND(v0, v1, v2, v3) \
	G_STMT_START { \
		(v0) += (v1); (v1) = ROTL64((v1), 13); (v1) ^= (v0); \
		(v0) = ROTL64((v0), 32); \
		(v2) += (v3); (v3) = ROTL64((v3), 16); (v3) ^= (v2); \
		(v0) += (v3); (v3) = ROTL64((v3), 21); (v3) ^= (v0); \
		(v2) += (v1); (v1) = ROTL64((v1), 17); (v1) ^= (v2); \
		(v2) = ROTL64((v2), 32); \
	} G_STMT_END

guint64
htmx_siphash24(
	gconstpointer data,
	gsize         length,
	guint64       k0,
	guint64       k1
){
	const guint8 *in = (const guint8 *)data;
	guint64 v0 = k0 ^ G_GUINT64_CONSTANT(0x736f6d6570736575);
	guint64 v1 = k1 ^ G_GUINT64_CONSTANT(0x646f72616e646f6d);
	guint64 v2 = k0 ^ G_GUINT64_CONSTANT(0x6c7967656e657261);
	guint64 v3 = k1 ^ G_GUINT64_CONSTANT(0x7465646279746573);
	guint64 m;
	gsize left = length;
	gsize i;

	/* Whole words, read as little-endian on every host. */
	while (left >= 8) {
		memcpy(&m, in, sizeof(m));
		m = GUINT64_FROM_LE(m);
		v3 ^= m;
		SIPROUND(v0, v1, v2, v3);
		SIPROUND(v0, v1, v2, v3);
		v0 ^= m;
		in += 8;
		left -= 8;
	}

	/* The last word: what is left, with the length in the top byte. */
	m = ((guint64)length) << 56;
	for (i = 0; i < left; i++) {
		m |= ((guint64)in[i]) << (8 * i);
	}
	v3 ^= m;
	SIPROUND(v0, v1, v2, v3);
	SIPROUND(v0, v1, v2, v3);
	v0 ^= m;

	v2 ^= 0xff;
	for (i = 0; i < 4; i++) {
		SIPROUND(v0, v1, v2, v3);
	}

	return v0 ^ v1 ^ v2 ^ v3;
}

guint
htmx_str_hash(gconstpointer key)
{
	static gsize initialized = 0;
	static guint64 k0 = 0;
	static guint64 k1 = 0;
	guint64 hash;

	/* 128 bits from the kernel: 32 hex digits, one word from each half. */
	if (g_once_init_enter(&initialized)) {
		gchar *hex = htmx_secret_new_hex(16);

		k1 = g_ascii_strtoull(hex + 16, NULL, 16);
		hex[16] = '\0';
		k0 = g_ascii_strtoull(hex, NULL, 16);

		/* Whole, because htmx_secret_free() stops at the NUL above. */
		htmx_secret_wipe(hex, 32);
		g_free(hex);
		g_once_init_leave(&initialized, (gsize)1);
	}

	hash = htmx_siphash24(key, strlen((const gchar *)key), k0, k1);

	return (guint)(hash ^ (hash >> 32));
}
