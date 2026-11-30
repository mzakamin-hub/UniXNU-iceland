/*
 * iceland icewifi_menu: the WPA2-PSK pairwise master key of a passphrase, in the kernel (IEEE 802.11i-2004 H.4:
 * PMK = PBKDF2-HMAC-SHA1(passphrase, SSID, 4096, 32 bytes); RFC 2898 5.2, RFC 2104, FIPS 180-1).
 *
 * Header only, no kernel dependency: the same text is compiled by the host test (build/runs/wifimenu/test/pbkdf2-host.c:
 * the RFC 6070 vectors and the three of IEEE 802.11i-2004 H.4, and Python's hashlib as a second implementation).
 * Our own small implementation, written from the standards (no corecrypto: the host test runs the very code the kernel
 * runs). The caller wipes what it passes in; everything secret on this side's stack is wiped before return.
 */
#ifndef HAKIOS_ICELAND_PBKDF2_H
#define HAKIOS_ICELAND_PBKDF2_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct ice_sha1 {
	uint32_t h[5];
	uint64_t n;             /* bytes hashed so far */
	uint8_t b[64];
};

#define ICE_ROL(x, s) (((x) << (s)) | ((x) >> (32 - (s))))

static void
ice_sha1_block(uint32_t h[5], const uint8_t *p)
{
	uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];

	for (int i = 0; i < 16; i++) {
		w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	}
	for (int i = 16; i < 80; i++) {
		w[i] = ICE_ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	}
	for (int i = 0; i < 80; i++) {
		uint32_t f, k, t;

		if (i < 20) {
			f = (b & c) | (~b & d); k = 0x5a827999u;
		} else if (i < 40) {
			f = b ^ c ^ d; k = 0x6ed9eba1u;
		} else if (i < 60) {
			f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdcu;
		} else {
			f = b ^ c ^ d; k = 0xca62c1d6u;
		}
		t = ICE_ROL(a, 5) + f + e + k + w[i];
		e = d; d = c; c = ICE_ROL(b, 30); b = a; a = t;
	}
	h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
	memset(w, 0, sizeof(w));
}

static void
ice_sha1_init(struct ice_sha1 *s)
{
	s->h[0] = 0x67452301u; s->h[1] = 0xefcdab89u; s->h[2] = 0x98badcfeu; s->h[3] = 0x10325476u; s->h[4] = 0xc3d2e1f0u;
	s->n = 0;
}

static void
ice_sha1_update(struct ice_sha1 *s, const uint8_t *p, size_t len)
{
	while (len > 0) {
		size_t at = (size_t)(s->n & 63), take = 64 - at < len ? 64 - at : len;

		memcpy(s->b + at, p, take);
		s->n += take; p += take; len -= take;
		if ((s->n & 63) == 0) {
			ice_sha1_block(s->h, s->b);
		}
	}
}

static void
ice_sha1_final(struct ice_sha1 *s, uint8_t out[20])
{
	uint64_t bits = s->n * 8;
	uint8_t pad = 0x80, z = 0, len[8];

	ice_sha1_update(s, &pad, 1);
	while ((s->n & 63) != 56) {
		ice_sha1_update(s, &z, 1);
	}
	for (int i = 0; i < 8; i++) {
		len[i] = (uint8_t)(bits >> (56 - 8 * i));
	}
	ice_sha1_update(s, len, 8);
	for (int i = 0; i < 20; i++) {
		out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
	}
	memset(s, 0, sizeof(*s));
}

/* HMAC-SHA1 with the key's inner and outer states made once (RFC 2104); a key over 64 bytes is hashed first */
static void
ice_hmac_sha1_keys(const uint8_t *key, size_t klen, struct ice_sha1 *in, struct ice_sha1 *out)
{
	uint8_t k[64], t[20];

	memset(k, 0, sizeof(k));
	if (klen > 64) {
		ice_sha1_init(in);
		ice_sha1_update(in, key, klen);
		ice_sha1_final(in, t);
		memcpy(k, t, 20);
	} else {
		memcpy(k, key, klen);
	}
	for (int i = 0; i < 64; i++) {
		k[i] ^= 0x36;
	}
	ice_sha1_init(in);
	ice_sha1_update(in, k, 64);
	for (int i = 0; i < 64; i++) {
		k[i] ^= 0x36 ^ 0x5c;
	}
	ice_sha1_init(out);
	ice_sha1_update(out, k, 64);
	memset(k, 0, sizeof(k));
	memset(t, 0, sizeof(t));
}

static void
ice_hmac_sha1_run(const struct ice_sha1 *in, const struct ice_sha1 *out, const uint8_t *a, size_t alen, const uint8_t *b,
    size_t blen, uint8_t mac[20])
{
	struct ice_sha1 s = *in;

	ice_sha1_update(&s, a, alen);
	if (blen) {
		ice_sha1_update(&s, b, blen);
	}
	ice_sha1_final(&s, mac);
	s = *out;
	ice_sha1_update(&s, mac, 20);
	ice_sha1_final(&s, mac);
}

/* PBKDF2-HMAC-SHA1 (RFC 2898 5.2) into out[0..outlen) */
static void
ice_pbkdf2_sha1(const uint8_t *pw, size_t pwlen, const uint8_t *salt, size_t slen, uint32_t iterations, uint8_t *out,
    size_t outlen)
{
	struct ice_sha1 in, outer;
	uint8_t u[20], t[20], idx[4];

	ice_hmac_sha1_keys(pw, pwlen, &in, &outer);
	for (uint32_t block = 1; outlen > 0; block++) {
		size_t take = outlen < 20 ? outlen : 20;

		idx[0] = (uint8_t)(block >> 24); idx[1] = (uint8_t)(block >> 16); idx[2] = (uint8_t)(block >> 8); idx[3] = (uint8_t)block;
		ice_hmac_sha1_run(&in, &outer, salt, slen, idx, 4, u);
		memcpy(t, u, 20);
		for (uint32_t i = 1; i < iterations; i++) {
			ice_hmac_sha1_run(&in, &outer, u, 20, NULL, 0, u);
			for (int j = 0; j < 20; j++) {
				t[j] ^= u[j];
			}
		}
		memcpy(out, t, take);
		out += take; outlen -= take;
	}
	memset(&in, 0, sizeof(in));
	memset(&outer, 0, sizeof(outer));
	memset(u, 0, sizeof(u));
	memset(t, 0, sizeof(t));
}

/* the WPA2-PSK PMK of a passphrase (8-63 characters) for a network name (1-32 bytes) */
static void
ice_wpa2_pmk(const char *pass, size_t plen, const uint8_t *ssid, size_t slen, uint8_t pmk[32])
{
	ice_pbkdf2_sha1((const uint8_t *)pass, plen, ssid, slen, 4096, pmk, 32);
}

#endif /* HAKIOS_ICELAND_PBKDF2_H */
