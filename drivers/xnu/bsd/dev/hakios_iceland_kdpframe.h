/*
 * K2 D7 (wave 1129b): KDP frames inside the iceusb CDC-ACM byte stream (bsd/dev/hakios_iceland_usbcon.c, icekdp_usb=1).
 *
 * The framing is MEIZU-22-SM8735-Development/UniXNU-MEIZU-22 8d69a023 drivers/QcomXnuUsbDebug/kernel/QcomUsbKdp.h's
 * (MIT; from WQSQW/UniXNU-dby_w09's QcomXnuUsbDebug, BSD-2-Clause-Patent), written again here: each KDP Ethernet frame
 * travels as
 *     00 'K' 'D' 'P' | length (2 bytes, little endian) | CRC-32 of the frame (4 bytes, little endian) | the frame
 * between the console's text on the same bulk endpoints; the magic and the CRC tell a frame from console bytes. The
 * CRC is the common one (zlib's crc32, reflected 0xEDB88320). A frame coming in is passed to KDP only when it is a
 * whole IPv4 / UDP datagram to the KDP port whose lengths agree: kdp_poll() trusts the UDP and KDP lengths.
 * build/runs/k2/tools/kdp-usb-bridge.py is the PC's side (lldb's UDP <-> these frames on the tty).
 *
 * No kernel headers: build/runs/k2/hosttest/ compiles this file on the PC to test it.
 */
#ifndef HAKIOS_ICELAND_KDPFRAME_H
#define HAKIOS_ICELAND_KDPFRAME_H

#include <stdint.h>

#define ICEKDP_HEADER_BYTES     10u
#define ICEKDP_MAX_FRAME        1518u           /* KDP_MAXPACKET: Ethernet header + MTU 1500 + CRC */
#define ICEKDP_PORT             41139u          /* KDP_REMOTE_PORT */

struct icekdp_reader {
	uint32_t used, frame_bytes;
	uint8_t *bytes;                         /* ICEKDP_HEADER_BYTES + ICEKDP_MAX_FRAME, the caller's */
};

static inline uint32_t
icekdp_crc32(const uint8_t *p, uint32_t n)
{
	uint32_t crc = 0xffffffffu;

	while (n-- != 0) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++) {
			crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
		}
	}
	return ~crc;
}

static inline uint32_t
icekdp_be16(const uint8_t *p)
{
	return (uint32_t)p[0] << 8 | p[1];
}

/* the header for a frame of n bytes */
static inline void
icekdp_header(uint8_t *h, const uint8_t *frame, uint32_t n)
{
	uint32_t crc = icekdp_crc32(frame, n);

	h[0] = 0;
	h[1] = 'K';
	h[2] = 'D';
	h[3] = 'P';
	h[4] = (uint8_t)n;
	h[5] = (uint8_t)(n >> 8);
	for (int i = 0; i < 4; i++) {
		h[6 + i] = (uint8_t)(crc >> (8 * i));
	}
}

/*
 * A frame KDP may take: Ethernet type IPv4; a 20-byte IPv4 header, not fragmented, UDP, whose total length is the
 * frame's less the Ethernet header; UDP to the KDP port with the length of what follows the IP header; the KDP header's
 * length (little endian, the target's order) equal to the UDP payload's.
 */
static inline int
icekdp_frame_ok(const uint8_t *f, uint32_t n)
{
	const uint32_t heads = 14u + 20u + 8u;

	return n >= heads + 8u && icekdp_be16(f + 12) == 0x0800u && f[14] == 0x45u && (icekdp_be16(f + 20) & 0x3fffu) == 0 &&
	       f[23] == 17u && icekdp_be16(f + 16) == n - 14u && icekdp_be16(f + 36) == ICEKDP_PORT &&
	       icekdp_be16(f + 38) == n - 34u && ((uint32_t)f[44] | (uint32_t)f[45] << 8) == n - heads;
}

/* one byte of the stream: the frame's length when one is whole and good, 0 for more, -1 for a frame dropped */
static inline int
icekdp_byte(struct icekdp_reader *r, uint8_t c)
{
	static const uint8_t magic[4] = { 0, 'K', 'D', 'P' };

	if (r->used < 4) {
		if (c == magic[r->used]) {
			r->bytes[r->used++] = c;
		} else {
			r->used = c == 0 ? 1 : 0;
			r->bytes[0] = 0;
		}
		return 0;
	}
	r->bytes[r->used++] = c;
	if (r->used == 6) {
		r->frame_bytes = (uint32_t)r->bytes[4] | (uint32_t)r->bytes[5] << 8;
		if (r->frame_bytes < 14u || r->frame_bytes > ICEKDP_MAX_FRAME) {
			r->used = 0;
			return -1;
		}
	}
	if (r->used < ICEKDP_HEADER_BYTES || r->used != ICEKDP_HEADER_BYTES + r->frame_bytes) {
		return 0;
	}
	r->used = 0;
	uint32_t crc = 0;
	for (int i = 0; i < 4; i++) {
		crc |= (uint32_t)r->bytes[6 + i] << (8 * i);
	}
	if (icekdp_crc32(r->bytes + ICEKDP_HEADER_BYTES, r->frame_bytes) != crc ||
	    !icekdp_frame_ok(r->bytes + ICEKDP_HEADER_BYTES, r->frame_bytes)) {
		return -1;
	}
	return (int)r->frame_bytes;
}

#endif /* HAKIOS_ICELAND_KDPFRAME_H */
