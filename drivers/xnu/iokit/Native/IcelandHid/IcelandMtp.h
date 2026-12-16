// SPDX-License-Identifier: BSD-2-Clause-Patent
// HM-15: MTCompactV7 (report 0x31) packing for the built-in Apple multitouch trackpad device, fed from the touch
// screen's frames by IcelandHidProbe.cpp (2+ fingers only). Header only, no kernel API, so a host compiler can test it.
//
// A port of UniXNU-sheng f8e027fa (zus12873), BSD-2-Clause-Patent: package/Wn8030.c mt_next_ts21 / mt_pack_header /
// mt_pack_contact / mt_commit_frame, with these differences: no button (the header button bit is always 0), no
// staging / packet assembly (our frame carries all fingers), at most 8 touching fingers (the lowest finger
// indexes win) and the contact id is our finger slot index (0..9). Pressure is always 10.
// The 15-slot state machine is sheng's: a slot with no finger this frame is retired (state 7 at its last place),
// a new contact lands with state 3 and a continuing one with state 4, a slot retired in the previous frame is not
// reused while another slot is free (retiredLast, two passes; the trailing empty frame clears it, as sheng's does),
// a >60 ms pause with a manhattan jump over kJump retires the old contact and starts a new one, and the last
// active slot lifting appends a 4-byte empty frame.
#pragma once
#include <stdint.h>
#include <string.h>

namespace icelandmtp {

// The panel is 3392 x 2400 on 13.2 inch at 315 dpi = 273.5 x 193.5 mm (iokit/Native/GopFramebuffer/
// NativeGopDisplayProbe.cpp:278). The contact fields are 13 bits (-4096..4095) at 0.02 mm a count, which cannot
// hold that at full size, so the declared trackpad surface is half of the panel, in 0.01 mm units. Unverified
// until the owner tests gestures by hand: the fit (and the Y offset below) is an assumption, not a measurement.
constexpr uint32_t kSurfaceW = 13676, kSurfaceH = 9676;         // 0.01 mm: half of 27352 x 19352
constexpr uint32_t kRawX = kSurfaceW / 2, kRawY = kSurfaceH / 2; // 6838, 4838: contact counts are 0.02 mm
constexpr uint32_t kReportMax = 144;

constexpr unsigned kSlots = 15, kMaxFingers = 8, kJump = 1100;   // kJump: manhattan counts on our 0..32767 scale
constexpr uint8_t kReportId = 0x31;                              // Apple MTCompactV7

struct Slot {
	uint8_t active = 0;
	uint8_t contactId = 0;        // our finger slot index (0..9)
	uint16_t x = 0, y = 0;        // last place, 0..32767 over the display
};

struct State {
	Slot slots[kSlots];
	uint16_t retiredLast = 0;     // slots the last frame sent lifted (state 7)
	uint32_t atMs = 0;            // when the frame before arrived
	uint32_t lastTs21 = 0;
	uint8_t tsStarted = 0;
	uint8_t fingersDown = 0;
};

// sheng's mt_next_ts21: the 21-bit timestamp never goes back (equal or earlier targets tick it up by one).
inline uint32_t
nextTs21(State &s, uint32_t targetMs)
{
	if (!s.tsStarted) {
		s.tsStarted = 1;
		s.lastTs21 = targetMs;
	} else if ((int32_t)(targetMs - s.lastTs21) <= 0) {
		s.lastTs21 += 1u;
	} else {
		s.lastTs21 = targetMs;
	}
	return s.lastTs21 & 0x1fffffu;
}

// sheng's mt_pack_header with the button bit always 0.
inline void
packHeader(uint8_t out[4], uint32_t ts21)
{
	const uint32_t hdr = (ts21 & 0x1fffffu) << 3;
	out[0] = kReportId;
	out[1] = uint8_t(hdr & 0xffu);
	out[2] = uint8_t((hdr >> 8) & 0xffu);
	out[3] = uint8_t((hdr >> 16) & 0xffu);
}

// sheng's mt_pack_contact, mapped to our panel (see kSurfaceW above): 13-bit signed X and Y, bits 2-3 of byte 3
// are 2, the state is in bits 5-7 of byte 3, bytes 4-6 are 100, 100, 30 (zeroed for a lifted contact), byte 7 the
// pressure and byte 8 the slot id with angle 4 in bits 5-7 (no angle). Y is flipped (screen y grows toward the
// user, trackpad Y grows away from the user) and offset by 2500, sheng's protocol constant; the inputs are
// clamped to 32767. x * kRawX fits in uint32 (32767 * 6838 < 2^28).
inline void
packContact(uint8_t c[9], uint16_t x, uint16_t y, uint8_t cstate, uint8_t pressure, uint8_t slotId)
{
	const uint32_t cx = x > 32767u ? 32767u : x;
	const uint32_t cy = y > 32767u ? 32767u : y;
	const int32_t rawX = (int32_t)((cx * kRawX + 16383u) / 32767u) - (int32_t)(kRawX / 2);
	const int32_t rawY = (int32_t)(((32767u - cy) * kRawY + 16383u) / 32767u) - 2500;
	const uint32_t ux = (uint32_t)rawX & 0x1fffu;
	const uint32_t uy = (uint32_t)rawY & 0x1fffu;
	c[0] = uint8_t(ux & 0xffu);
	c[1] = uint8_t(((ux >> 8) & 0x1fu) | ((uy & 0x07u) << 5));
	c[2] = uint8_t((uy >> 3) & 0xffu);
	c[3] = uint8_t(((uy >> 11) & 0x03u) | (2u << 2) | (((uint32_t)cstate & 0x07u) << 5));
	if (cstate == 7u) {
		c[4] = 0; c[5] = 0; c[6] = 0; c[7] = 0;
	} else {
		c[4] = 100u; c[5] = 100u; c[6] = 30u; c[7] = pressure;
	}
	c[8] = uint8_t((slotId & 0x0fu) | (4u << 5));
}

// One touch frame (mask bit n = finger slot n down at x[n], y[n] in 0..32767) to 0, 1 or 2 reports in out/len:
// the frame's records, plus the 4-byte empty frame when the last active slot lifted. Nothing when the frame
// would have zero records. Sheng's mt_commit_frame, minus the button.
inline unsigned
frame(State &s, uint16_t mask, const uint16_t *x, const uint16_t *y, uint32_t nowMs, uint8_t out[2][kReportMax], uint32_t len[2])
{
	if (!out || !len) {
		return 0;
	}
	len[0] = 0;
	len[1] = 0;
	uint8_t fingerId[kMaxFingers];
	uint16_t fx[kMaxFingers], fy[kMaxFingers];
	unsigned nfingers = 0;
	if (x && y) {
		for (unsigned slot = 0; slot < 10 && nfingers < kMaxFingers; slot++) {
			if (mask & (uint16_t)(1u << slot)) {
				fingerId[nfingers] = uint8_t(slot);
				fx[nfingers] = x[slot] > 32767u ? uint16_t(32767) : x[slot];
				fy[nfingers] = y[slot] > 32767u ? uint16_t(32767) : y[slot];
				nfingers++;
			}
		}
	}
	const bool hadFingers = s.fingersDown != 0;
	const bool paused = hadFingers && (nowMs - s.atMs > 60u);
	s.atMs = nowMs;

	bool matchedSlot[kSlots] = {};
	bool retiredSlot[kSlots] = {};
	int fingerSlot[kMaxFingers];
	for (unsigned i = 0; i < nfingers; i++) {
		fingerSlot[i] = -1;
	}
	for (unsigned i = 0; i < nfingers; i++) {
		for (unsigned slot = 0; slot < kSlots; slot++) {
			if (!s.slots[slot].active || matchedSlot[slot] || retiredSlot[slot]) {
				continue;
			}
			if (s.slots[slot].contactId != fingerId[i]) {
				continue;
			}
			const int32_t dx = (int32_t)fx[i] - (int32_t)s.slots[slot].x;
			const int32_t dy = (int32_t)fy[i] - (int32_t)s.slots[slot].y;
			const int32_t dist = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
			if (paused && dist > (int32_t)kJump) {
				retiredSlot[slot] = true;               // the pause rule: retire the old contact, land a new one below
			} else {
				matchedSlot[slot] = true;
				fingerSlot[i] = (int)slot;
			}
			break;
		}
	}
	for (unsigned slot = 0; slot < kSlots; slot++) {
		if (s.slots[slot].active && !matchedSlot[slot]) {
			retiredSlot[slot] = true;
		}
	}
	uint16_t usedMask = 0;
	for (unsigned slot = 0; slot < kSlots; slot++) {
		if (matchedSlot[slot] || retiredSlot[slot]) {
			usedMask |= uint16_t(1u << slot);
		}
	}

	uint8_t *report = out[0];
	unsigned nrecords = 0;
	bool hadRetired = false;
	uint16_t retiredMask = 0;
	for (unsigned slot = 0; slot < kSlots; slot++) {
		if (!retiredSlot[slot]) {
			continue;
		}
		packContact(report + 4 + 9 * nrecords, s.slots[slot].x, s.slots[slot].y, 7u, 0u, uint8_t(slot + 1));
		nrecords++;
		hadRetired = true;
		retiredMask |= uint16_t(1u << slot);
		s.slots[slot].active = 0;
	}
	for (unsigned i = 0; i < nfingers; i++) {
		int slot = fingerSlot[i];
		uint8_t cstate = 4u;
		if (slot < 0) {
			// A slot the last frame lifted rests one frame, unless no other slot is free (two passes).
			for (unsigned pass = 0; pass < 2 && slot < 0; pass++) {
				const uint16_t avoid = uint16_t(usedMask | (pass ? 0u : s.retiredLast));
				for (unsigned cand = 0; cand < kSlots; cand++) {
					if (!(avoid & (uint16_t)(1u << cand))) {
						slot = (int)cand;
						usedMask |= uint16_t(1u << cand);
						break;
					}
				}
			}
			if (slot < 0) {
				continue;
			}
			cstate = 3u;
			s.slots[slot].active = 1;
			s.slots[slot].contactId = fingerId[i];
		}
		s.slots[slot].x = fx[i];
		s.slots[slot].y = fy[i];
		packContact(report + 4 + 9 * nrecords, fx[i], fy[i], cstate, 10u, uint8_t(slot + 1));
		nrecords++;
	}

	unsigned activeNow = 0;
	for (unsigned slot = 0; slot < kSlots; slot++) {
		if (s.slots[slot].active) {
			activeNow++;
		}
	}
	s.fingersDown = uint8_t(activeNow);
	if (!nrecords) {
		return 0;
	}
	s.retiredLast = retiredMask;
	packHeader(report, nextTs21(s, nowMs));
	len[0] = 4u + 9u * nrecords;

	if (hadRetired && activeNow == 0) {
		packHeader(out[1], nextTs21(s, s.lastTs21 + 1u));
		len[1] = 4u;
		s.retiredLast = 0;   // the empty frame lacks every slot (sheng)
		return 2;
	}
	return 1;
}

}  // namespace icelandmtp
