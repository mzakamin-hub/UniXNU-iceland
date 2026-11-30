/*
 * MiniDriversMacOS: the two symbols of the iOS display stand-ins that code shared by both targets still
 * names, for the macOS kernel only.
 *
 * MiniIOSurface.cpp and MiniIOMobileFramebuffer.cpp are built for the iOS target alone (the prelinked
 * collection's Apple kexts own those classes on macOS), but the hardware code around them is the same in
 * both kernels: the CPU and GPU governors read hakios_ui_swap_at -- the time of the last SwapEnd, their
 * "the window server is drawing" hint -- and osfmk/arm64/hakios_prof.c calls hakios_fb_timing() once a
 * second for the "icefbt: " line. With no iPadOS display there is never a swap, so the time stays 0, which
 * is what those readers already treat as "nothing is being drawn"; the timing line has nothing to report
 * and its own counters live in the file that is not built.
 *
 * The declarations the callers and the profiler use (extern volatile uint64_t hakios_ui_swap_at;
 * extern "C" void hakios_fb_timing(uint64_t now);) are unchanged, so those files build as they are.
 */
#if defined(XNU_TARGET_OS_OSX)

#include <mach/mach_types.h>

extern "C" {
/* (bsd/dev/hakios_iceland_cpu.c, bsd/dev/hakios_iceland_gpu.c: 0 = no frame has been swapped) */
volatile uint64_t hakios_ui_swap_at;
}

extern "C" void
hakios_fb_timing(uint64_t now)
{
	(void) now;
}

#endif /* XNU_TARGET_OS_OSX */
