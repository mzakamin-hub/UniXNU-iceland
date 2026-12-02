// SPDX-License-Identifier: BSD-2-Clause-Patent
// iceland DP3 (icedpfake=1|2|3 only): the fake display's 'b3a8' frames, converted into its 32-bit BGRA RAM surface.
// Plain C, no kernel headers: the host unit test (build/runs/dp3/test) compiles this file as it is.
//
// 'b3a8' (0x62336138) is Core Animation's 10-bit framebuffer with an alpha plane (macOS 27.3 26C5035r; facts from QuartzCore and the
// collection, build/runs/dp3/NOTES-dp3.md):
//   plane 0: one little-endian 32-bit word a pixel, blue bits 0-9, green 10-19, red 20-29, bits 30-31 unused (QuartzCore gives
//            'w30r' Metal's BGR10_XR and converts 'b3a8' and 'w30r' with the same XRGB2101010 call); extended range: 384 is 0.0 and
//            894 is 1.0 (the conversion's range arguments 0x180 / 0x37e), so 0..1023 is -0.753..1.253;
//   plane 1: one byte a pixel, alpha;
//   each plane: bytes per row = width x bytes per element rounded up to the row alignment, its offset and size from the creation
//            dictionary (CA::SurfaceUtil::CAIOSurfaceCreate: plane 1 starts at plane 0's aligned size). The kernel's IOSurface keeps
//            them per plane; the display reads them there (never computes them) and bounds every row by the memory it maps.
// The conversion is the simple linear one: each channel's 384..894 to 0..255, clamped, rounded (c = v-384: (c+1)/2); alpha is
// not read (the composited framebuffer is opaque; the RAM surface's alpha byte is 0xff).
#pragma once
#include <stdint.h>

#define DPF_B3A8 0x62336138u

// One plane as the collection's per-plane accessors return it: width, height, the two offset words (equal for a surface we take),
// bytes per row, size and bytes per element.
struct dpf_plane {
    uint64_t width, height, offset, offset2, stride, size;
    uint32_t element;
};

enum {
    DPF_OK = 0,
    DPF_BAD_FORMAT = 1,   // not 'b3a8'
    DPF_BAD_PLANES = 2,   // not two planes
    DPF_BAD_SIZE = 3,     // the display's size is 0 or over 16384, or a plane is smaller than it
    DPF_BAD_OFFSETS = 4,  // a plane's two offset words differ
    DPF_BAD_STRIDE = 5,   // a row shorter than its pixels, over 1 MiB, or plane 0's not 4-byte aligned
    DPF_BAD_BOUNDS = 6,   // a plane's last row ends past the mapped memory
    DPF_BAD_DEST = 7,     // the destination cannot hold the frame, or a pointer is null or misaligned
};

// The byte past the last pixel a plane's rows hold for width x height at bpp bytes a pixel; 0 when it overflows or the plane is
// shorter than one row.
static inline uint64_t dpf_plane_end(const struct dpf_plane *p, uint32_t width, uint32_t height, uint32_t bpp)
{
    const uint64_t row = (uint64_t)width * bpp;
    if (!width || !height || p->stride < row || p->stride > (1u << 20)) return 0;
    const uint64_t span = (uint64_t)(height - 1) * p->stride + row;   // <= 2^14 * 2^20 + 2^16: no overflow
    if (p->offset > UINT64_MAX - span) return 0;
    return p->offset + span;
}

// Whether a 'b3a8' surface can give a width x height frame from memBytes bytes of mapped memory. Nothing is read.
static inline int dpf_b3a8_check(uint32_t format, uint32_t planes, const struct dpf_plane p[2], uint32_t width, uint32_t height,
    uint64_t memBytes)
{
    if (format != DPF_B3A8) return DPF_BAD_FORMAT;
    if (planes != 2 || !p) return DPF_BAD_PLANES;
    if (!width || !height || width > 16384 || height > 16384) return DPF_BAD_SIZE;
    for (unsigned i = 0; i < 2; ++i)
        if (p[i].width < width || p[i].height < height) return DPF_BAD_SIZE;
    for (unsigned i = 0; i < 2; ++i)
        if (p[i].offset != p[i].offset2) return DPF_BAD_OFFSETS;
    if (p[0].stride < (uint64_t)width * 4 || p[1].stride < width || p[0].stride > (1u << 20) || p[1].stride > (1u << 20) ||
        (p[0].stride & 3) || (p[0].offset & 3)) return DPF_BAD_STRIDE;
    const uint64_t end0 = dpf_plane_end(&p[0], width, height, 4), end1 = dpf_plane_end(&p[1], width, height, 1);
    if (!end0 || !end1 || end0 > memBytes || end1 > memBytes) return DPF_BAD_BOUNDS;
    return DPF_OK;
}

// One extended-range 10-bit channel as 8 bits: 384..894 to 0..255, below 0.0 to 0, above 1.0 to 255.
static inline uint32_t dpf_xr10_to_8(uint32_t v)
{
    v &= 0x3ff;
    v = v > 384 ? v - 384 : 0;
    v = (v + 1) >> 1;
    return v > 255 ? 255 : v;
}

// One plane-0 word as a BGRA pixel (0xAARRGGBB in a little-endian word: blue in byte 0), alpha 0xff.
static inline uint32_t dpf_b3a8_pixel(uint32_t w)
{
    return 0xff000000u | dpf_xr10_to_8(w >> 20) << 16 | dpf_xr10_to_8(w >> 10) << 8 | dpf_xr10_to_8(w);
}

// Converts rows [row0, row0+rows) of a checked 'b3a8' surface (src = the mapped memory, srcBytes long) into dst (dstStride bytes a
// row, dstBytes long). Everything is checked again here: 1 converted, 0 refused (nothing written).
static inline int dpf_b3a8_convert(uint32_t *dst, uint64_t dstBytes, uint64_t dstStride, const void *src, uint64_t srcBytes,
    uint32_t planes, const struct dpf_plane p[2], uint32_t width, uint32_t height, uint32_t row0, uint32_t rows)
{
    if (!dst || !src || ((uintptr_t)dst & 3) || ((uintptr_t)src & 3) || (dstStride & 3)) return 0;
    if (dpf_b3a8_check(DPF_B3A8, planes, p, width, height, srcBytes) != DPF_OK) return 0;
    if (dstStride < (uint64_t)width * 4 || dstStride > (1u << 20) || (uint64_t)(height - 1) * dstStride + (uint64_t)width * 4 > dstBytes)
        return 0;
    if (row0 >= height || rows > height - row0) return 0;
    const uintptr_t in = (uintptr_t)src + (uintptr_t)p[0].offset, out = (uintptr_t)dst;
    for (uint32_t y = row0; y < row0 + rows; ++y) {
        const uint32_t *s = (const uint32_t *)(in + (uintptr_t)((uint64_t)y * p[0].stride));
        uint32_t *d = (uint32_t *)(out + (uintptr_t)((uint64_t)y * dstStride));
        for (uint32_t x = 0; x < width; ++x) d[x] = dpf_b3a8_pixel(s[x]);
    }
    return 1;
}
