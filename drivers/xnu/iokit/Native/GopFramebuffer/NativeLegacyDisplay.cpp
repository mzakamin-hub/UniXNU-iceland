#define NATIVE_GPU_TRACE_OPTIONAL
#include "NativeGpuTrace.h"
#include "NativeLegacyRequest.h"
// SPDX-License-Identifier: BSD-2-Clause-Patent
// Reuse the unchanged original generic framebuffer implementation. Unknown
// backend leaves stop; this class is not yet a published system display.
#include "OriginalLegacyFramebufferABI.h"
#include "NativeGOPWire.h"
#include "NativeHalfCodes.h"
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IODeviceMemory.h>
#include <kern/clock.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/IOPMpowerState.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <pexpert/pexpert.h>
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/OSKextLib.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <kern/clock.h>
#include <IOKit/IOCommandGate.h>
#include <sys/errno.h>
extern "C" void vc_progress_set(boolean_t enable, uint32_t vc_delay);   // osfmk/console/video_console.h
// iceland DP2 (icedpfake=1|2|3): the RAM-backed second display (DP stage S0) and piano's D6 plug schedule (DpFake.h, BSD)
#include <IOKit/IOBufferMemoryDescriptor.h>
#include "DpFake.h"
extern "C" void proc_selfname(char *, int);
// iceland DP3 (icedpfake only): the fake display takes Core Animation's 'b3a8' frames (DpFakeB3a8.h). The collection's per-plane
// IOSurface accessors, (surface, plane index), bound next to the surface accessors above (native_gop_*_26C5035r.s; an index at or
// past the plane count gives 0): width, height, the two offset words, bytes per row, size, bytes per element.
#include "DpFakeB3a8.h"
extern "C" uint64_t native_legacy_surface_plane_width(OSObject *,uint32_t),native_legacy_surface_plane_height(OSObject *,uint32_t);
extern "C" uint64_t native_legacy_surface_plane_offset(OSObject *,uint32_t),native_legacy_surface_plane_offset2(OSObject *,uint32_t);
extern "C" uint64_t native_legacy_surface_plane_stride(OSObject *,uint32_t),native_legacy_surface_plane_size(OSObject *,uint32_t);
extern "C" uint32_t native_legacy_surface_plane_element(OSObject *,uint32_t);
#endif
extern "C" __attribute__((noreturn)) void native_legacy_backend_guard(unsigned,void *,void *);
extern "C" IOService *native_legacy_display_allocate(void);
extern "C" bool native_legacy_gop_mapping_observed(IOService *,IOMemoryMap *,uint32_t,uint32_t);
extern "C" void native_legacy_registration_observed(IOService *);
extern "C" void native_legacy_swap_stage(unsigned);
extern "C" void native_legacy_client_enter(task_t,uint32_t);
extern "C" void native_legacy_client_observed(IOReturn,IOUserClient *);
extern "C" void native_legacy_pm_observed(unsigned,IOReturn,unsigned long);
extern "C" IOMemoryDescriptor *native_legacy_surface_descriptor(OSObject *);
extern "C" uint64_t native_legacy_surface_width(OSObject *),native_legacy_surface_height(OSObject *);
extern "C" uint64_t native_legacy_surface_stride(OSObject *),native_legacy_surface_allocation(OSObject *);
extern "C" uint32_t native_legacy_surface_format(OSObject *),native_legacy_surface_planes(OSObject *);
extern "C" void native_legacy_frame_observed(unsigned kind,uint64_t count,uint64_t minx,uint64_t miny,uint64_t maxx,uint64_t maxy);
extern "C" void native_legacy_frame_colors_observed(const uint32_t *colors,const uint64_t *counts,uint64_t other);
extern "C" void native_legacy_swap_validation_observed(bool,unsigned,const void *,const void *);
// The surface of a rejected swap, as the validator read it: width, height, format, planes, stride, allocation, descriptor length.
extern "C" void native_legacy_surface_rejected(uint64_t,uint64_t,uint32_t,uint32_t,uint64_t,uint64_t,uint64_t);
extern "C" bool native_legacy_prepare_scanout(void);
extern "C" void native_legacy_transfer_observed(IOReturn,const void *,uint64_t);
extern "C" void native_legacy_copy_timing_observed(uint64_t ticks,uint64_t bytes);
extern "C" void native_legacy_retirement_observed(IOService *);
// GPU hand-off (boot-arg fb-gpu=1): the frame is offered to the privileged GPU client instead of being copied; the swap retires when the
// client reports the GPU copy done (native_legacy_gpu_complete). A refused offer or a failed copy uses the CPU copy below and is counted.
// format: NGP_BGRX8888, or for a half-float surface NGP_RGBA16F_LINEAR / NGP_RGBA16F_ENCODED (the client converts it on the GPU).
extern "C" bool native_legacy_gpu_offer(void *display,IOMemoryDescriptor *,uint64_t stride,uint32_t width,uint32_t height,uint32_t format);
// The compositor's swapped surfaces, for a display that fetches them itself: [0] distinct surfaces seen, [1] swaps checked; for the first four, at
// [2 + 3 * k]: allocation bytes, physical segments, largest segment (KiB). The pages are wired for the count and released.
extern "C" {volatile uint32_t native_legacy_surfaces[14];}
// Direct scanout (dpu-scanout=2): the display's two pipes fetch the compositor's surface through the display bank's window
// (NativeUfs native_ufs_dpu_map). [0] flips, [1] surfaces mapped, [2] map failures, [3] latches that took over 50 ms, [4] longest latch (us),
// [5] latch total (us, for the mean), [6] surfaces let go, [7] swaps that fell back to the copy, [8] flips back to the boot memory,
// [9] swaps held back until the GPU had written the frame (the compositor submits the swap when the command buffer is scheduled), [10] total
// and [11] longest wait (us), [12] waits that reached 250 ms, [13] waits of 8 ms or more (longer than a refresh at 120 Hz: the frame missed a flip).
extern "C" {volatile uint32_t native_legacy_direct[14];}
// Kernel C2 d: fence waits of the direct path that reached 250 ms, alone. [12] above counts them too and, with
// icegop_fencewait=1, the same wait once more when it is given up at 1 s, so [12] is not "frames cut" any more; this one
// is the 250 ms count by itself (the [ZC] line's last field "250 ms waits N", kept short: the console cuts a line at ~330 characters; the 10 s
// direct line's "N reached 250 ms").
extern "C" {volatile uint32_t native_legacy_fence250;}
extern "C" bool native_adreno_fences(uint32_t *submitted,uint32_t *retired) __attribute__((weak_import));
extern "C" bool native_adreno_fences_detail(uint32_t *,uint32_t *,uint32_t *) __attribute__((weak_import));
// The swap lifecycle: native_legacy_ring holds the newest native_legacy_ring_cap events (allocated at start: a static array of this size no longer fits the kernel's data segment), {[0] microseconds since boot (64 bit), [1] event << 56 | slot + 1 << 48 |
// swaps validated and not retired << 40 | GPU fences outstanding << 24 | the request's tag (24 bits)}. Events: 1 swap validated, 2 fence wait
// begun, 3 fence passed, 4 flipped to a slot, 5 latched, 6 retired, 7 offered to the GPU copy, 8 blank frame. native_legacy_snap is the 64
// events before the first swap whose validation to flip took over 100 ms (native_legacy_snap_count 1 once taken). native_legacy_swapstat:
// [0] swaps validated, [1] kicks, [2] kicks refused for a swap in flight (transferred), [3] refused while the display is not ready, [4] with no
// validated head, [5] direct flips refused for a latch in flight, [6] fence waits begun, [7] swaps that took the copy path, [8] blank frames,
// [9] flips, [10] latches, [11] retires, [12] validation to flip over 100 ms, [13] the longest (us), [14] their total (us), [15] most swaps
// validated and not yet retired.
extern "C" {volatile uint64_t native_legacy_center_half[2];}
// K2 E-3 (icefb_finfo=1): [0] slot 461 answered false, [1] selector 74 key offers, [2] unsubscribes cleared.
extern "C" {volatile uint64_t native_legacy_finfo_stats[4];}
extern "C" {volatile uint64_t (*native_legacy_ring)[2]=nullptr;volatile uint32_t native_legacy_ring_cap=0;volatile uint32_t native_legacy_ring_count;volatile uint64_t native_legacy_snap[64][2];volatile uint32_t native_legacy_snap_count;volatile uint32_t native_legacy_swapstat[16];}
// What the compositor presents and where each frame goes: swaps accepted with [0] plain 'BGRA', [1] one-plane compressed '&BGA', [2] half-float
// 'RGhA'; [3] swaps refused for the surface's format and [4] that format (the last one); frames [5] the display pipes fetch themselves (8-bit
// only), handed to the GPU client as [6] 8-bit and [7] half float, converted by the CPU as [8] 8-bit and [9] half float. A render server
// that takes the device for a virtual machine draws half float (QuartzCore's IOMFBDisplay::framebuffer_pixel_format), which the display pipes
// cannot fetch: every such frame costs one more full-screen pass.
extern "C" {volatile uint32_t native_legacy_formats[10];}
static inline void countFormat(unsigned index) {native_legacy_formats[index]=native_legacy_formats[index]+1;}
extern "C" uint32_t native_ufs_dpu_map(unsigned slot,const uint64_t *pages,unsigned count) __attribute__((weak_import));
extern "C" volatile uint32_t native_ufs_dpu_state __attribute__((weak_import));
extern "C" int hakios_chk_word(const char *name,unsigned int bit);     // CHK: pexpert/arm/pe_builtin_args.c
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
// iceland w2-direct (bsd/dev/hakios_iceland_dpu.c): SM8850's pipes and the display's SMMU bank, dpu-direct=1
extern "C" bool hakios_iceland_dpu_direct_start(uint64_t panel,uint32_t width,uint32_t height,uint32_t stride);
// SLP0 Phase 0 (#9 measurement, 12 Dec; bsd/dev/hakios_iceland_dpu.c): log-only display config snapshot/diff.
// Boot snapshot at start() end below; display edges from doPowerStateChange (disp-sleep=1|2 boots only).
extern "C" void hakios_iceland_slp0_snap_boot(void);
extern "C" void hakios_iceland_slp0_display(int on);
// GAINS-LD D1 (bsd/dev/hakios_iceland_dpu.c): icedpu_ssip=1|2, kaanapali's MDP SS IP clock read / set at the display's start
extern "C" void hakios_iceland_dpu_ssip(void);
// iceland DP10 (bsd/dev/hakios_iceland_dpu.c, icedp_out=): DP-out's DPU half; the link contract bsd/dev/hakios_iceland_dp_link.h
#include "../../../bsd/dev/hakios_iceland_dp_link.h"
/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics */
extern "C" uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)
extern "C" void hakios_iceland_dpout_start(void);
extern "C" int hakios_iceland_dpout_register(void *ctx,int (*prep)(void *,const struct hakios_dp_link *,uint64_t *,uint32_t,uint32_t *),
                                             void (*plug)(void *,int));
extern "C" int hakios_iceland_dpout_set_mode(uint32_t index);
// DISP3 kit 3 (bsd/dev/hakios_iceland_dpu.c, icedpo_dbuf): the back buffer's lister, the buffer to write, the flip, the counters
extern "C" int hakios_iceland_dpout_register_back(int (*back)(void *,uint64_t *,uint32_t,uint32_t *));
extern "C" int hakios_iceland_dpout_target(uint32_t wait_us);
extern "C" int hakios_iceland_dpout_present(uint32_t half);
extern "C" void hakios_iceland_dpout_stats(uint32_t *out,uint32_t n);
// DISP3 kit 5 (icedpo_vsync): INTF_0's frame counter, the time since its frame began and its period (read only)
extern "C" bool hakios_iceland_dpout_refresh(uint32_t *frame,uint64_t *since_ns,uint64_t *period_ns);
// P123-88A (the same file, icedpo_scale): what the monitor says it can scale, two digits
extern "C" uint32_t hakios_iceland_dpout_scale(void);
// P123-88B (the same file, icedpo_direct): the monitor's pipe reads WindowServer's surfaces through four windows; what each answer means stands there
extern "C" int hakios_iceland_dpout_register_gone(void (*gone)(void *ctx));
extern "C" bool hakios_iceland_dpout_direct_on(void);
extern "C" bool hakios_iceland_dpout_map(uint32_t w,const uint64_t *pages,uint32_t count);
extern "C" int hakios_iceland_dpout_show(uint32_t w,uint32_t stride);
extern "C" int hakios_iceland_dpout_latched(void);
extern "C" {volatile uint32_t native_legacy_mon[7];}   // its counts, read by kern.icedpo_stat: see monCount
extern "C" bool hakios_iceland_dpu_flip(uint32_t iova);
extern "C" bool hakios_iceland_dpu_flushed(void);
extern "C" bool hakios_iceland_dpu_faulted(void);
// S12-006 (bsd/dev/hakios_iceland_dpu.c): the hardware cursor plane
extern "C" bool hakios_iceland_dpu_cursor_arm(void);
extern "C" uint32_t hakios_iceland_dpu_cursor_map(const uint64_t *pages,unsigned count);
extern "C" bool hakios_iceland_dpu_cursor_put(uint32_t iova,uint32_t stride,uint32_t sx,uint32_t sy,uint32_t w,uint32_t h,int32_t x,int32_t y);
extern "C" void hakios_iceland_dpu_cursor_hide(void);
extern "C" uint32_t hakios_iceland_dpu_panel_iova(void);
// CHK D2 (bsd/dev/hakios_iceland_dpu.c): icegop_latch2=1, latched = the flush bits clear and both DSI links' frame counters moved
extern "C" bool hakios_iceland_dpu_latched2(void);
extern "C" bool hakios_iceland_dpu_latch2_on(void);
extern "C" unsigned int pmap_cache_attributes(unsigned int pn);
// CHK D1: the page attribute (VM_WIMG) of each flipped surface's first page, READ ONLY: [0] write-combined (0x6), [1] copyback (0x2),
// [2] other, [3] the last one seen, [4] changes from one flip to the next. UniXNU-caihong 9977d5de package/PadDpuScanout.inc:304-325
// (BSD-2-Clause-Patent): a copyback CPU view of a write-combined swap surface overwrites its VM_WIMG_WCOMB (the glitch hypothesis).
extern "C" {volatile uint32_t native_legacy_wimg[5];}
// gains2, icedtr / icedtr_fix (bsd/dev/hakios_iceland_dpu.c): the presentation trace and the latch-safe flip
extern "C" void hakios_iceland_dpu_trace_next(uint64_t id,uint64_t buf);
extern "C" void hakios_iceland_dpu_trace_latch(uint64_t id,bool latched,uint32_t us);
extern "C" bool hakios_iceland_dpu_fix(void);
// perf1, icedtr_scanw=1 (bsd/dev/hakios_iceland_dpu.c): sample addresses of the next flip's buffer, for the scan-write check
extern "C" void hakios_iceland_dpu_trace_samples(uint64_t buf,const uint64_t *pa,uint32_t n);
// GL4, icegl4_log=1 (bsd/dev/hakios_iceland_dpu.c): the scan-write check's run totals (written by the latch / before the flip)
extern "C" void hakios_iceland_dpu_scanw_totals(uint64_t *by_latch,uint64_t *before_flip);
// iceland w6-perf, vsync-lock=1: the panel's frame counter and the time since its refresh began (read only, bsd/dev/hakios_iceland_dpu.c)
extern "C" bool hakios_iceland_dpu_refresh_probe(void);
extern "C" bool hakios_iceland_dpu_refresh(uint32_t *frame,uint64_t *since_ns,uint32_t *since_q16);
// P123-64 (icevrr; each does nothing and answers 0 without it): a picture is coming; the rate's number (odd: not the plain 120 Hz); us
// until the long frame being scanned at rest ends (0: a 120 Hz frame)
extern "C" void hakios_iceland_dpu_awake(void);
extern "C" uint32_t hakios_iceland_dpu_rate_epoch(void);
extern "C" uint32_t hakios_iceland_dpu_long_left(void);
// P123-65, icepanel_hz=144: the panel's rate set and checked at the display's start; the rate it was set to (0 without the word: vsync='s);
// a full-rate frame's length now, in ns (another one while a monitor runs)
extern "C" void hakios_iceland_dpu_panel_start(void);
extern "C" uint32_t hakios_iceland_dpu_panel_hz(void);
extern "C" uint32_t hakios_iceland_dpu_frame_ns(void);
// CH2 item 1 (bsd/dev/hakios_iceland_dpu.c): icedpu_vblirq=1 counts the DPU's vblank interrupt (SPI 115) against the refresh
// tick, read only for the present path; =2 the tick and the direct path's latch check run at the interrupt (one-shot, armed by
// each tick), the timer only a backup; 64 spurious interrupts in a row: the timer alone again.
extern "C" uint32_t hakios_iceland_dpu_vblirq_start(void (*cb)(void *),void *ctx);
extern "C" bool hakios_iceland_dpu_vblirq_arm(void);
extern "C" void hakios_iceland_dpu_vblirq_tick(bool from_irq);
extern "C" void hakios_iceland_dpu_vblirq_pause(bool pause);
extern "C" void hakios_iceland_dpu_vblirq_off(bool quiet);
// P2 (01 Dec), icep2=1 (bsd/dev/hakios_iceland_gpu.c): the GPU's completion interrupt calls back once (interrupt context) when
// the named fence is back; refused (false) without the interrupt, then the display polls as before
extern "C" void hakios_iceland_gpu_fence_watch_start(void (*cb)(void *),void *ctx);
extern "C" void hakios_iceland_gpu_irqdone_stat(uint32_t *zero_max,uint32_t *missed,uint32_t *empty_off,uint32_t *slice_ms);   // S10G-G irqdone
extern "C" void hakios_iceland_gpu_waitstat(uint32_t *irqs,uint32_t *masked,uint32_t *woken,uint32_t *polled);
extern "C" bool hakios_iceland_gpu_fence_watch(uint32_t target);
extern "C" void hakios_iceland_gpu_fence_unwatch(void);
extern "C" void hakios_iceland_gpu_fence_late(uint32_t target);   // PERF1 item 3 (icegpu_fboost)
// P2: the per-surface producer table (agx_surface_wrote's; empty until a producer feeds it): read at each flip, counted only
extern "C" bool agx_surface_fence(uint64_t first_pa,uint32_t *fence);
// P123-flipwait (the same file, kern.iceflip): the last fence that can have drawn a surface, and how long a flip waited on for others' jobs
extern "C" uint32_t agx_flip_need(uint64_t first_pa,uint32_t own);
extern "C" void agx_flip_waited(uint32_t need,uint32_t own,uint64_t since,uint64_t into);
// P123-88-0, iceubwc_look=1 (the same file): the panel's surfaces and their flips, counted against that table and the write hold
extern "C" void agx_ub0_slot(uint64_t pa),agx_ub0_flip(uint64_t pa);
// INST18W4 K19 (icefb_latch): the surfaces on the screen, for the GPU half's iceagx_scansync (hakios_iceland_gpu.c, K18)
extern "C" void agx_scanout_set(uint64_t shown_pa,uint64_t pending_pa);
extern "C" void agx_scanout_monitor(uint64_t shown_pa,uint64_t pending_pa,uint32_t limit_us);   // P123-88B: the same for the monitor
// The lock's counters for the report (NativeGopDisplayProbe.cpp): [0] ticks placed by the panel's phase, [1] by the period only,
// [2] by the tick's own clock, [3] stops when idle, [4] starts after one, [5] the measured period in ps, [6] refreshes a tick,
// [7] phase error sum (us) and [8] its count, [9] time since the refresh at the tick, sum (us), [10] late ticks, [11] phase dropped
extern "C" {volatile uint64_t native_legacy_lock[12];}
#endif
// iceland w2-vsync: the CPU copy's swaps and where their time went: [0] swaps, [1] validation to the kick (us), then in clock ticks
// [2] the view (mapped, or found), [3] its cleaning before the copy, [4] its release; [5] the kept views mapped (fb-view=1, a count).
extern "C" {volatile uint64_t native_legacy_phase[6];}
// iceland w2-vsync, fb-view=1's kept views, for the report's "views" line: [0] live, [1] bytes they map, [2] mapped in all, [3] dropped
// in all, of them [4] because only this display still held the surface (the compositor freed it) and [5] unused for kViewIdle swaps.
extern "C" {volatile uint64_t native_legacy_views[6];}
// iceland w2-vsync, fb-view=1's wait for the GPU before a CPU copy: [0] copies that waited, [1] their wait in all (us), [2] waits cut
// at kCopyFenceLimitUs (the copy then went ahead).
extern "C" {volatile uint64_t native_legacy_gpuwait[3];}
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
// The time of the last accepted swap: icegpu's ui floor (icegpu_uifloor) and the CPU governor's (icecpu) "the window server is
// drawing" hint. Defined in iokit/Kernel/MiniDriversMacOS.cpp, which leaves it 0 on macOS; NativeLegacyDisplay writes it.
extern "C" volatile uint64_t hakios_ui_swap_at;
// S16 K4 PT-01 (bsd/dev/hakios_iceland_cpu.c): the first frame the direct-scanout route showed; icecpu_boostend ends the boot boost there
extern "C" volatile uint64_t hakios_iceland_first_direct_at;
// WS1 (01 Dec), iceramp=1 (bsd/dev/hakios_iceland_cpu.c; returns at once without it): the first SwapEnd after a quiet spell
// runs the CPU governor's and the GPU DCVS's tick at once, so their "drawing" floors are voted now, not up to 20 / 16 ms later
extern "C" void hakios_ui_kick(uint64_t before);
#endif
// FT1 (osfmk/arm64/hakios_frametime.c), boot-arg iceft=1 (default 0: each hook returns at once): the frame-time probe. Events:
// 1 validated, 2 taken up by the direct path, 3 flipped, 4 latched, 5 retired, 6 copied instead, 7 blank.
extern "C" void hakios_ft_start(void);
extern "C" void hakios_ft_disp(unsigned event,const void *request,unsigned arg);
// FPS1 (the same file): piano's per-swap anchors, hakios_ft_mark(what, request, a, b), asked only while hakios_ft_on() (iceft=1).
// What: 1 the family's words at validation, 2 at the first take-up, 3 right before the flip (masks | ready << 32, drops),
// 4 the GPU fence seen back (target, the first poll's time), 5 the latch (the vblank interrupt's time, 1 at its work),
// 6 icefps_pipe's outcome at a latch with a swap queued behind, 7 icefps_pipe at start, 8 the queued swap's fence back early.
extern "C" bool hakios_ft_on(void);
extern "C" void hakios_ft_mark(unsigned what,const void *request,uint64_t a,uint64_t b);
// FPAC (06 Dec), icetouchlat (osfmk/arm64/hakios_touchlat.c; built in, icetouchlat=0 turns it off): the first swap after a
// touch's first moving frame, and the latch that ends the measurement. One load each while no stamp waits.
extern "C" void hakios_tl_swap(const void *request);
extern "C" void hakios_tl_latch(const void *request,uint64_t at,bool latched);
// FPAC (06 Dec), icewsmt=1 (osfmk/arm64/hakios_wsmt.c; a RAM-boot probe, a NULL test without the word): the swapping task
// for a sampler run that waits, and the swaps of a run that is on
extern "C" void hakios_wsmt_swap(void);
static volatile uint32_t native_legacy_dpu_probe;   // 1 once dpu-scanout-probe=1 has run (macOS, probeDpu)
// S13-004 (S13 lane, 14 Dec 2026), boot-arg icesegwalk (built in 1; icesegwalk=0 = every run asked for by its own getPhysicalSegment(offset)
// call, as before): the physical runs of a descriptor read by ONE walk instead of one offset-based call per run. getPhysicalSegment() on a
// descriptor that is not a plain physical range starts a fresh dmaCommandOperation(kIOMDFirstSegment) every call (IOMemoryDescriptor.cpp,
// the else branch of IOGeneralMemoryDescriptor::getPhysicalSegment), which finds its range again from the first one, so a surface of N runs
// costs O(N) work per call and O(N^2) in all. The walk takes kIOMDFirstSegment once and kIOMDWalkSegments after it, each continuing from
// the state the last left (the way IODMACommand does, IODMACommand.cpp:925-1010). The six sites that read a whole surface this way
// (noteSurface, orderClean, directSlot, curShow, dpoBackCb, dpoPrep; the survey's five plus the hardware cursor's) all use SegWalk::seg()
// in place of the call. Method: Thxsry/unixnu-elden (import stall 40 ms to 4 ms on a Lenovo Y700 Gen 4, licence not read: the idea only);
// the code is written here from the IOKit source in this tree. Safety: the walk is asked for physical addresses (fMapped 0, as
// getPhysicalSegment does with kIOMemoryMapperNone), its first run is compared with the stock call's once (a descriptor whose answer
// differs, e.g. through a mapper, or one that does not support the operation, goes back to the stock calls for good), and a caller
// that jumps in offset restarts the walk. One line "disp: iceseg:" at the 1st, 2nd, 4th ... walk: runs, mean and longest time of the
// walk's calls, restarts, fallbacks (counters native_legacy_segwalk, read by nobody else).
static bool segWalkOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icesegwalk",&v,sizeof v);on=v!=0;}return on==1;}
extern "C" {volatile uint32_t native_legacy_segwalk[8];}   // [0] walks, [1] runs, [2] total us, [3] longest walk us, [4] restarts, [5] unsupported, [6] first-run mismatches
struct SegWalk {
    IOMemoryDescriptor *md;IOMDDMAWalkSegmentState state;IOByteCount next;bool started,broken;uint32_t runs,restarts;uint64_t ticks;
    explicit SegWalk(IOMemoryDescriptor *m):md(m),next(0),started(false),broken(!m || !segWalkOn()),runs(0),restarts(0),ticks(0) {bzero(state,sizeof state);}
    // A map of the whole of its descriptor (offset 0): the descriptor's walk answers for it. Any other map uses the map's own call.
    explicit SegWalk(IOMemoryMap *map):md(map?map->getMemoryDescriptor():nullptr),next(0),started(false),runs(0),restarts(0),ticks(0)
        {bzero(state,sizeof state);broken=!md || !map || md->getLength()!=map->getLength() || !segWalkOn();}
    addr64_t seg(IOByteCount offset,IOByteCount *length,IOMemoryMap *map=nullptr) {
        const uint64_t t0=mach_absolute_time();
        addr64_t pa=0;
        runs++;
        if(!broken) {
            IOMDDMAWalkSegmentArgs *a=reinterpret_cast<IOMDDMAWalkSegmentArgs *>(&state);
            const bool restart=!started || offset!=next;
            if(started && restart)restarts++;
            a->fOffset=offset;a->fMapped=false;
            if(restart)a->fLength=md->getLength()-offset;
            const IOReturn r=md->dmaCommandOperation(restart?kIOMDFirstSegment:kIOMDWalkSegments,&state,sizeof state);
            if(r==kIOReturnSuccess && a->fIOVMAddr && a->fLength) {
                pa=a->fIOVMAddr;*length=a->fLength;
                if(!started) {   // the first run of the walk must be the stock call's answer, or the walk is not trusted for this descriptor
                    IOByteCount l0=0;
                    const addr64_t p0=md->getPhysicalSegment(offset,&l0,kIOMemoryMapperNone);
                    if(p0!=pa || l0!=*length){native_legacy_segwalk[6]=native_legacy_segwalk[6]+1;broken=true;pa=p0;*length=l0;}
                    else started=true;
                }
                if(!broken)next=offset+*length;
            } else {
                // the end of the descriptor, or an operation this one does not support: the stock call answers (and ends the walk)
                if(r!=kIOReturnOverrun)native_legacy_segwalk[5]=native_legacy_segwalk[5]+1;
                broken=true;pa=0;
            }
        }
        if(broken && !pa)pa=map?map->getPhysicalSegment(offset,length,kIOMemoryMapperNone):md?md->getPhysicalSegment(offset,length,kIOMemoryMapperNone):0;
        ticks+=mach_absolute_time()-t0;
        return pa;
    }
    ~SegWalk() {
        if(!runs)return;
        uint64_t ns=0;absolutetime_to_nanoseconds(ticks,&ns);
        const uint32_t us=uint32_t(ns/1000),w=native_legacy_segwalk[0]+1;
        native_legacy_segwalk[0]=w;native_legacy_segwalk[1]=native_legacy_segwalk[1]+runs;native_legacy_segwalk[2]=native_legacy_segwalk[2]+us;
        native_legacy_segwalk[4]=native_legacy_segwalk[4]+restarts;
        if(us>native_legacy_segwalk[3])native_legacy_segwalk[3]=us;
        if(w<=1024 && (w&(w-1))==0)
            IOLog("disp: iceseg: %u walks, %u runs, %u us in all (mean %u us, longest %u us), %u restarts, %u unsupported, %u first-run mismatches, walk %s\n",w,
                  native_legacy_segwalk[1],native_legacy_segwalk[2],native_legacy_segwalk[2]/w,native_legacy_segwalk[3],native_legacy_segwalk[4],
                  native_legacy_segwalk[5],native_legacy_segwalk[6],segWalkOn()?"on":"off (icesegwalk=0)");
    }
};
static void noteSurface(OSObject *surface,IOMemoryDescriptor *memory)
{
    static OSObject *seen[4];
    native_legacy_surfaces[1]=native_legacy_surfaces[1]+1;
    for(OSObject *known:seen)if(known==surface)return;
    const unsigned k=native_legacy_surfaces[0];
    native_legacy_surfaces[0]=k+1;
    if(k>=4)return;
    seen[k]=surface;
    if(memory->prepare()!=kIOReturnSuccess)return;
    uint32_t segments=0;uint64_t largest=0,highest=0;
    SegWalk walk(memory);   // S13-004
    for(IOByteCount offset=0,length=0;offset<memory->getLength() && segments<100000;offset+=length,++segments) {
        const addr64_t pa=walk.seg(offset,&length);
        if(!pa || !length)break;
        if(length>largest)largest=length;
        if(pa+length>highest)highest=pa+length;
    }
    memory->complete();
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // dpu-scanout-probe=1: where the compositor's surfaces are. A pipe that reads physical addresses needs one segment below 4 GiB.
    if(native_legacy_dpu_probe)IOLog("disp: dpu: surface %u: %llu B in %u segments, largest %llu KiB, ends below %#llx\n",k,
        (unsigned long long)memory->getLength(),segments,(unsigned long long)(largest>>10),(unsigned long long)highest);
#endif
    native_legacy_surfaces[2+3*k]=uint32_t(memory->getLength());native_legacy_surfaces[3+3*k]=segments;native_legacy_surfaces[4+3*k]=uint32_t(largest>>10);
}
extern "C" void native_legacy_gpu_fallback_observed(int status);
// Swaps retired when the GPU client took the frame (before its copy finished), and copies that then failed after such a retirement.
extern "C" {volatile uint64_t native_legacy_early_retires,native_legacy_early_failures;}
// Swaps the family gave up on after waiting 5 s for them (cancelSwapsAfterTimeout).
extern "C" {volatile uint64_t native_legacy_swap_timeouts;}
// Display refresh tick (boot-arg vsync=<Hz>, 0 or absent: off). The original family sends the compositor's vsync message (type 5)
// through native_legacy_vsync_notify, the unchanged original sender, but only a platform subclass calls it from the panel's vblank and
// that subclass is not part of this port: without it the render server never saw a vsync. The GOP scanout has no vblank interrupt, so a
// work-loop timer stands in for it while at least one client has vsync notifications enabled. Events: 0 armed, 1 sent, 2 idle (no client),
// 3 late (deadline passed, cadence restarted), 4 started, 5 refresh properties reported at that rate.
extern "C" void native_legacy_vsync_notify(void *display,uint64_t timestamp,uint64_t continuousTime,uint64_t interval);
// CHK D5 (pure fix; UniXNU-caihong 9977d5de CH-D5, BSD-2-Clause-Patent): a word read on every swap, tick or kick is parsed once (the
// boot-args never change while the system runs; a scan of the ~900 B line per frame at 120 Hz was work for nothing). -1: not read yet.
static unsigned argOnce(int64_t &cache,const char *name,unsigned dflt) {
    if(cache<0){unsigned v=dflt;PE_parse_boot_argn(name,&v,sizeof v);cache=int64_t(v);}
    return unsigned(cache);
}
// The panel's refresh rate in Hz for the tick and the refresh properties below (0: none, the render server's own 1/60 s). By default
// boot-arg vsync; a platform may answer otherwise (its display device's mode).
extern "C" __attribute__((weak)) unsigned native_legacy_refresh_hz(void) {
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    if(const uint32_t set=hakios_iceland_dpu_panel_hz())return set;   // P123-65
#endif
    static int64_t hz=-1;return argOnce(hz,"vsync",0);
}
// The unchanged original setDisplayRefreshProperties: publishes IOMFBDisplayRefresh from slot 301 (getRefreshAttributes below).
extern "C" bool native_legacy_set_refresh_properties(void *display);
extern "C" void native_legacy_vsync_observed(unsigned event,unsigned hz);
extern "C" uint64_t mach_continuous_time(void);
extern "C" void flush_dcache64(addr64_t addr,unsigned count,int phys);
// 32-bit BGRA, plain ('BGRA') or in Apple's lossless-compressed spelling ('&BGA', one plane): the GPU that renders the surface here writes plain rows
// either way (no compression is implemented), so the bytes are the same.
static inline bool nativeBgra(uint32_t format,uint32_t planes) {
    return (format==0x42475241 && !planes) || (format==0x26424741 && planes<=1);
}
// 64-bit RGBA half float ('RGhA', one plane): iPadOS 27's render server picks it for this panel's framebuffer once a Metal device renders
// (every Metal frame was refused while only BGRA was taken). The copy converts it to the scanout's BGRA (convertHalfRows below).
static inline bool nativeHalf(uint32_t format,uint32_t planes) {return format==0x52476841 && !planes;}
static inline bool nativeScanoutFormat(uint32_t format,uint32_t planes) {return nativeBgra(format,planes) || nativeHalf(format,planes);}
// One byte per positive half bit pattern (32768); negative values and NaNs give 0, values of 1.0 and above 255.
static uint8_t *halfTable() {
    static uint8_t *table;
    if(table)return table;
    uint8_t *made=static_cast<uint8_t *>(IOMalloc(32768));
    if(!made)return nullptr;
    unsigned mode=2;PE_parse_boot_argn("fb-half",&mode,sizeof(mode));
    const uint16_t *thresholds=mode==2?native_half::kEncoded:native_half::kLinear;
    unsigned code=0;
    for(unsigned bits=0;bits<32768;++bits) {
        while(code<255 && bits>=thresholds[code])++code;
        made[bits]=(bits>=0x7c00)?(bits==0x7c00?255:0):uint8_t(code);
    }
    if(!__sync_bool_compare_and_swap(&table,(uint8_t *)nullptr,made))IOFree(made,32768);
    return table;
}
// Rows of RGBA half floats to the scanout's BGRA rows (alpha opaque). Returns false when the table cannot be made or a row runs past either end.
static bool convertHalfRows(volatile void *dst,uint64_t dstLength,uint64_t dstStride,const void *src,uint64_t srcLength,uint64_t srcStride,
                            uint32_t width,uint32_t height) {
    const uint8_t *table=halfTable();
    if(!table || dstStride<uint64_t(width)*4 || srcStride<uint64_t(width)*8 || !height ||
       dstStride*(height-1)+uint64_t(width)*4>dstLength || srcStride*(height-1)+uint64_t(width)*8>srcLength)return false;
    for(uint32_t y=0;y<height;++y) {
        const uint64_t *in=reinterpret_cast<const uint64_t *>(static_cast<const uint8_t *>(src)+srcStride*y);
        volatile uint32_t *out=reinterpret_cast<volatile uint32_t *>(static_cast<volatile uint8_t *>(dst)+dstStride*y);
        for(uint32_t x=0;x<width;++x) {
            const uint64_t p=in[x];
            const uint32_t r=uint32_t(p)&0xffff,g=uint32_t(p>>16)&0xffff,b=uint32_t(p>>32)&0xffff;
            const uint32_t rv=(r&0x8000)?0:table[r],gv=(g&0x8000)?0:table[g],bv=(b&0x8000)?0:table[b];
            out[x]=0xff000000u|(rv<<16)|(gv<<8)|bv;
        }
    }
    return true;
}
// iceland w6-disp2, boot-arg icedisp_filter=0 (default 1: bilinear): which filter the scaled copy uses. 0 is nearest neighbour
// (the source pixel the destination pixel falls in); otherwise the four around it are weighted by where it falls.
static bool scaleFilter() {
    static int on=-1;if(on<0){unsigned value=1;PE_parse_boot_argn("icedisp_filter",&value,sizeof(value));on=value!=0;}return on==1;
}
// Two BGRA words as one weight in 256ths: red and blue in one 16-bit pair, green and alpha in the other, so no channel's carry reaches
// its neighbour. A weight of 0 returns the first word unchanged.
static inline uint32_t scaleBlend(uint32_t near,uint32_t far,uint32_t weight) {
    const uint32_t rb=(((near&0xff00ff)*(256-weight)+(far&0xff00ff)*weight)>>8)&0xff00ffu;
    const uint32_t ga=((((near>>8)&0xff00ff)*(256-weight)+((far>>8)&0xff00ff)*weight))&0xff00ff00u;
    return rb|ga;
}
// iceland w6-disp2, icedisp_scaler=1: rows firstRow..lastRow-1 of a width x height panel image, from a sourceWidth x sourceHeight
// BGRA8 surface, 16.16 source steps, the edges clamped to the last source pixel. The destination is device memory: one aligned
// scalar pixel store at a time, as native_legacy_copy_pixels does it. The whole width of a row is always written (the row range is
// there for a caller that splits the rows; this one does not, the copy runs on the work loop alone). False: the geometry does not
// fit (nothing was written).
static bool scaleRows(volatile void *destination,uint64_t destinationStride,uint32_t width,uint32_t height,
                      const void *source,uint64_t sourceStride,uint32_t sourceWidth,uint32_t sourceHeight,
                      uint32_t firstRow,uint32_t lastRow) {
    const uintptr_t dst=uintptr_t(destination),src=uintptr_t(source);
    if(!dst || !src || (dst&3) || (destinationStride&3) || (sourceStride&3) || !width || !height ||
       !sourceWidth || !sourceHeight || sourceWidth>16384 || sourceHeight>16384 ||
       sourceStride<(uint64_t)sourceWidth*4 || destinationStride<(uint64_t)width*4 || firstRow>=lastRow || firstRow>=height)
        return false;
    if(lastRow>height)lastRow=height;
    const bool filter=scaleFilter();
    const uint32_t stepX=(uint32_t)(((uint64_t)sourceWidth<<16)/width),stepY=(uint32_t)(((uint64_t)sourceHeight<<16)/height);
    for(uint32_t row=firstRow;row<lastRow;++row) {
        const uint64_t atY=(uint64_t)row*stepY;
        uint32_t y0=(uint32_t)(atY>>16);
        const uint32_t fy=(uint32_t)((atY>>8)&0xff);
        if(y0>=sourceHeight)y0=sourceHeight-1;
        const uint32_t y1=y0+1<sourceHeight?y0+1:y0;
        const uint32_t *upper=reinterpret_cast<const uint32_t *>(src+(uint64_t)y0*sourceStride);
        const uint32_t *lower=fy?reinterpret_cast<const uint32_t *>(src+(uint64_t)y1*sourceStride):upper;
        volatile uint32_t *out=reinterpret_cast<volatile uint32_t *>(dst+(uint64_t)row*destinationStride);
        for(uint32_t column=0;column<width;++column) {
            const uint64_t atX=(uint64_t)column*stepX;
            uint32_t x0=(uint32_t)(atX>>16);
            if(x0>=sourceWidth)x0=sourceWidth-1;
            if(!filter){out[column]=upper[x0];continue;}
            const uint32_t fx=(uint32_t)((atX>>8)&0xff);
            const uint32_t x1=x0+1<sourceWidth?x0+1:x0;
            uint32_t value=upper[x0];
            if(x0!=x1 && fx)value=scaleBlend(value,upper[x1],fx);
            if(lower!=upper) {
                uint32_t below=lower[x0];
                if(x0!=x1 && fx)below=scaleBlend(below,lower[x1],fx);
                if(value!=below)value=scaleBlend(value,below,fy);
            }
            out[column]=value;
        }
    }
    return true;
}
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
// macOS: the family's swap-info sender (swap_info_notify_dispatch_gated, bound by the build) and this kernel's own async result
// sender (protected in IOUserClient.h).
extern "C" void native_legacy_swap_info_dispatch(void *display,void *blob);
// PERF11A rank8 (10 Dec): the family's relbufinfo sender (IOMobileFramebufferLegacy::relbufinfo_notify_dispatch,
// bound by the build at its collection address; see gen_abi.py's overlay note), for PR #14's release notification.
extern "C" IOReturn native_legacy_relbufinfo_notify_dispatch(void *display,uint32_t swapID,uint64_t time1,uint64_t time2);
IOReturn nativeSendAsyncResult(io_user_reference_t *reference,IOReturn result,io_user_reference_t *args,UInt32 count,IOOptionBits options)
    __asm("__ZN12IOUserClient28sendAsyncResult64WithOptionsEPyiS0_jj");
// macOS reads the display's modes from its timing and color elements (CoreDisplay, WindowServer): IOAVFamily's constructors, bound
// by the build (IOAVVideoTimingElement::withData, ::setColorElements, IOAVVideoColorElement::withCapabilities). The enumerations
// are passed as their integer values.
extern "C" OSObject *native_legacy_ioav_timing(const void *data,uint32_t standardType,uint32_t timingStandard);
extern "C" void native_legacy_ioav_timing_colors(OSObject *timing,OSArray *colors);
// IOMobileFramebufferLegacy::hotPlug_notify(unsigned long long) (macOS): the digital out state IOMobileFramebufferGetDigitalOutState answers.
extern "C" void native_legacy_hotplug_notify(void *display,uint64_t state);
// The request fields validateSwap reads (rectangles, layer masks, options, dimensions, surfaces), for the rejection report of the board probe.
extern "C" const unsigned native_legacy_request_layout[6]={kRequestRect0,kRequestRect1,kRequestMasks,kRequestOptions,kRequestDims,kRequestSurfaces};
extern "C" OSObject *native_legacy_ioav_color(uint32_t standardType,uint32_t depth,uint32_t encoding,uint32_t range,uint32_t eotf,
    uint32_t colorimetry,bool,const OSDictionary *,const OSDictionary *,const OSDictionary *,const OSSet *);
// IOAVElement: its ID (u64) and score (u32); the byte after the score marks an invalid score (IOAVElement::init clears the ID,
// copyProperties reads all three, hasValidScore tests the byte, 26C5035r).
static constexpr unsigned kIOAVElementID=16,kIOAVElementScore=24;
static constexpr uint64_t kDisplayColorID=100,kDisplayTimingID=1000;
// iceland w3-power, boot-arg disp-sleep=1 (macOS): display sleep and wake. The family's fields (26C5035r; the same four that
// lenzhang/UniXNU-xiaomipad8pro dcfbe72 package/NativeGopDisplay/NativeGopDisplay.cpp:77-83 names for this collection, each seen
// in the family's own code): the byte the platform subclass sets once its hardware is started (the user client's power request,
// selector 12, answers unsupported while it is clear), the system power state (setPowerState's), the render server's (its
// power request's) and the powered word (swap waits answer offline while it is clear).
static constexpr unsigned kLegacyHardwareStarted=140,kLegacySystemPower=8652,kLegacyApiPower=8656,kLegacyHardwarePowered=8660;
// The render server's last power request and its pending flag (26C5035r: the gated request at fffffe000ac2ee5c stores the
// state at +0x21dc, sets +0x21e0 and signals the power event source; its action, fffffe000ac25714, clears the flag and applies
// the request to the render server's word). Read only, for the "disp-sleep: words" line.
static constexpr unsigned kLegacyPowerRequest=8668,kLegacyPowerRequestPending=8672;
// IOMobileFramebuffer::powerstate_notify(bool,bool) (slot 322's original entry, bound by the build): the power state
// notification the render server's display waits for.
extern "C" void native_legacy_powerstate_notify(void *display,bool,bool);
// bsd/dev/hakios_iceland_backlight.c (icebl>=2): off = BACKLIGHT_ENABLE 0 on both KTZ8869 with the level kept, on = that level back.
extern "C" int hakios_iceland_backlight_power(int on);
// bsd/dev/hakios_iceland_dsi.c (25hot1, disp-sleep=2): the panel off (0x28, 0x10) / on (0x11, 0x29) on both DSI links; 0 done.
extern "C" int hakios_iceland_dsi_panel(int on);
#endif
class NativeLegacyDisplay;
static NativeLegacyDisplay *gDirectDisplay=nullptr;
extern "C" void native_legacy_direct_snapshot(void);
// K2 E-7 (wave 1129b), a pure fix: GopFramebuffer 2b9c953d + fd3079e4's lock part (BSD-2-Clause-Patent; the slot pinning
// and deferred retire of fd3079e4 are not taken: our snapshot() has no slot life of its own to pin). gDirectDisplay was
// set when a direct scanout started and never cleared, and native_legacy_direct_snapshot() read it unlocked: a snapshot
// after stop() / free() would use a freed display. Now it is set, cleared (stop, free) and used under gSnapshotLock
// (allocated once, compare-and-swap). Nothing in this tree calls native_legacy_direct_snapshot yet: latent.
static IOLock *gSnapshotLock=nullptr;
static IOLock *snapshotLock() {
    IOLock *lock=__atomic_load_n(&gSnapshotLock,__ATOMIC_ACQUIRE);
    if(lock)return lock;
    IOLock *fresh=IOLockAlloc(),*expected=nullptr;
    if(!fresh)return nullptr;
    if(!__atomic_compare_exchange_n(&gSnapshotLock,&expected,fresh,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
        IOLockFree(fresh);return expected;
    }
    return fresh;
}
static void setDirectDisplay(NativeLegacyDisplay *display) {
    IOLock *lock=snapshotLock();
    if(lock)IOLockLock(lock);
    __atomic_store_n(&gDirectDisplay,display,__ATOMIC_RELEASE);
    if(lock)IOLockUnlock(lock);
}
static void clearDirectDisplay(NativeLegacyDisplay *display) {
    IOLock *lock=__atomic_load_n(&gSnapshotLock,__ATOMIC_ACQUIRE);
    if(!lock) {                         // no lock could be made: clear it as it was set, without one
        NativeLegacyDisplay *expected=display;
        __atomic_compare_exchange_n(&gDirectDisplay,&expected,nullptr,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
        return;
    }
    IOLockLock(lock);
    if(__atomic_load_n(&gDirectDisplay,__ATOMIC_ACQUIRE)==display)__atomic_store_n(&gDirectDisplay,nullptr,__ATOMIC_RELEASE);
    IOLockUnlock(lock);
}
// gains1 (P1): the primary display is dark (disp-sleep=1's doPowerStateChange turned it off); read by
// iokit/Kernel/IOPMrootDomain.cpp hakios_user_active() to ask powerd for the user on touch / keys only while dark
static bool gLegacyDark;
extern "C" bool native_legacy_display_dark(void);
extern "C" bool native_legacy_display_dark(void) {return gLegacyDark;}
// S12-017 (icetouchrl): the primary display's off -> on edges, read by bsd/dev/hakios_iceland_touch.c to check the touch chip after a wake
static uint32_t gLegacyWakes;
extern "C" uint32_t native_legacy_display_wakes(void);
extern "C" uint32_t native_legacy_display_wakes(void) {return __atomic_load_n(&gLegacyWakes,__ATOMIC_ACQUIRE);}
class NativeLegacyDisplay : public IOMobileFramebufferLegacy {
    OSDeclareDefaultStructors(NativeLegacyDisplay)
    IOMemoryMap *bootMapping=nullptr;
    void *shadow=nullptr;uint64_t shadowBytes=0;bool shadowValid=false;
    bool primary=false;
    // iceland DP2, boot-arg icedpfake=1|2|3 (NativeGopDisplayProbe.cpp makes this second instance on a nub of its own; default 0:
    // no second instance, nothing below runs): this instance is the fake external display of DP stage S0, 1920x1080@60 in a
    // kernel RAM buffer (bootMapping maps it; nothing scans it out), after piano's D6 (lenzhang/UniXNU-xiaomipad8pro 5ba8df86,
    // DpFake.h, docs/drivers/displayport.md 8.1, BSD-2-Clause-Patent). It takes swaps like the panel's instance (scans()), keeps
    // its own counters (dpf[], the observers below) so the panel's report, rings and governors' hints never see it, has its own
    // 60 Hz tick (stopped while unplugged) and no panel callout. Lines "dpfake: ". No initializers (see validatedAt: IOKit objects
    // are allocated zeroed, and the constructor's call to the original stays where the binding check looks for it).
    bool fake,fakePlugged;
    unsigned fakeMode;
    // iceland DP10 (icedp_out bit 0: icedpfake=4, the DP-out display): the link whose modes are being published (dpoPrep only), the
    // published timings (element kDpoTimingID + k is the link's mode dpoIndex[k]; dpoCurrent the one the link runs), the sink's
    // name / maker / product from its EDID. No initializers (see validatedAt).
    const struct hakios_dp_link *dpoL;
    uint32_t dpoModes,dpoCurrent;
    uint8_t dpoIndex[HAKIOS_DP_MODES];
    bool dpoContainer;
    // P123-88A: who the monitor is, from its EDID, read anew at every plug (dpoWho); all zero without a good one
    struct Sink {char mfr[4],name[14],serial[14];uint32_t vendor,product,number,week,year;};
    Sink dpoId;
    enum {kFkOpens,kFkOpenFails,kFkAccepted,kFkRefused,kFkReason,kFkCopies,kFkCopyUsMax,kFkCopyFails,kFkBlank,kFkRetired,kFkTicks,
          kFkModes,kFkRegistrations,kFkPlugs,kFkUnplugs,kFkRejected,
          // iceland DP3: 'b3a8' frames converted, retired unconverted (under 1/60 s after the last), failed at the copy, refused at
          // validation (their layout), the slowest conversion (us), the last refusal's DPF_BAD_* code
          kFkXr,kFkXrSkips,kFkXrFails,kFkXrRefused,kFkXrUsMax,kFkXrBad,
          kFkFenceWaits,kFkFenceWaitUs,kFkFenceTimeouts,
          // iceland DP5: the connection (plug count + 1) whose first surface format was said (fakeFormatSeen)
          kFkFormatSaid,
          // INST17R5 A3: swaps the DP-out display accepted while it was unplugged (WindowServer presenting to a display with no usable mode)
          kFkUnplugSwaps,kFkCount};
    uint32_t dpf[kFkCount];
    bool scans() const {return primary || fake;}
    // The memory this instance's frames go to, as PE_current_console describes the panel's (0: described): the fake display's RAM
    // surface (bootMapping) at its published size.
    int scanVideo(PE_Video *video) {
        if(!fake)return PE_current_console(video);
        if(!bootMapping)return -1;
        uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
        bzero(video,sizeof(*video));
        video->v_baseAddr=(unsigned long)bootMapping->getPhysicalAddress();video->v_width=width;video->v_height=height;
        video->v_rowBytes=(unsigned long)width*4;video->v_depth=32;
        return 0;
    }
    bool logicalPM=false;
    bool transferred=false;
    // Every request the validator accepted and the family has not retired yet. A client may submit swap N+1 while swap N is still on the GPU
    // (int-131: swap 3 was validated during swap 2's GPU copy and one remembered pointer lost swap 2, which then never retired and left
    // every wait on it busy), so more than one can be pending.
    const OriginalLegacySwapRequest *validated[8]={};
    bool isValidated(const OriginalLegacySwapRequest *request) const {
        if(!request)return false;
        for(auto entry: validated)if(entry==request)return true;
        return false;
    }
    void removeValidated(const OriginalLegacySwapRequest *request) {monForget(request);for(unsigned i=0;i<8;++i)if(validated[i]==request){validated[i]=nullptr;validatedAt[i]=0;traceRequestIds[i]=0;scaledWidth[i]=0;scaledHeight[i]=0;bzero(letterRect[i],sizeof(letterRect[i]));}}
    uint64_t traceRequestIds[8];
    uint64_t traceNextRequest=0;
    uint64_t traceId(const OriginalLegacySwapRequest *r) {for(unsigned i=0;i<8;++i)if(validated[i]==r){if(!traceRequestIds[i])traceRequestIds[i]=++traceNextRequest;return traceRequestIds[i];}return 0;}
    uint64_t validatedAt[8];   // no initializer: IOKit objects are allocated zeroed, and a member memset would push the constructor's call to the original C2 out of the binding check's window
    // iceland w6-disp2, icedisp_scaler=1: the source size a validated swap asked for when it is not the panel's, index for index with
    // validated[]. Written only where validated[] is (validateSwap, on the client's swap_submit under the family's gate, and the
    // retirement paths); read by the copy on the work loop, which is the same serialization validated[] already relies on.
    uint32_t scaledWidth[8],scaledHeight[8];
    void recordScaled(const OriginalLegacySwapRequest *request,uint32_t width,uint32_t height) {
        for(unsigned i=0;i<8;++i)if(validated[i]==request){scaledWidth[i]=width;scaledHeight[i]=height;return;}
    }
    bool scaledSize(const OriginalLegacySwapRequest *request,uint32_t *width,uint32_t *height) const {
        for(unsigned i=0;i<8;++i) {
            if(validated[i]!=request || !scaledWidth[i] || !scaledHeight[i])continue;
            if(width)*width=scaledWidth[i];
            if(height)*height=scaledHeight[i];
            return true;
        }
        return false;
    }
    // DISP3 kit 1 (icedpo_mirror) / kit 2 (icedisp_mirror): a letterboxed swap's source origin and target rectangle (sx, sy, dx,
    // dy, dw, dh; dw 0: none), index for index with validated[], written and read as scaledWidth[] is (no initializer: see
    // validatedAt). The source size is scaledWidth / scaledHeight.
    uint32_t letterRect[8][6];
    void recordLetter(const OriginalLegacySwapRequest *request,const uint32_t r[6]) {
        for(unsigned i=0;i<8;++i)if(validated[i]==request){memcpy(letterRect[i],r,sizeof(letterRect[i]));return;}
    }
    bool letterOf(const OriginalLegacySwapRequest *request,uint32_t r[6]) const {
        for(unsigned i=0;i<8;++i)if(validated[i]==request && letterRect[i][4] && letterRect[i][5]){memcpy(r,letterRect[i],sizeof(letterRect[i]));return true;}
        return false;
    }
    // DISP3 kit 1: what each scan-out buffer holds outside the picture, so the black bars of a letterboxed frame are written once
    // per geometry, not every frame: [k] (k = the buffer: 1 the display's own memory, 0 DP-out's back buffer, kit 3) the last
    // picture rectangle drawn there (x, y, w, h); all zero = the whole buffer black (a new buffer, a blank frame). No initializer.
    uint32_t barRect[2][4];
    unsigned barSlot() const {return fake && dpoSel==1?0:1;}   // the buffer the frame being made goes to (kit 3: 0 = DP-out's back buffer)
    // DISP3 kit 3 (icedpo_dbuf, DP-out only): the buffer this frame is written to, as hakios_iceland_dpout_target answered at
    // dpoBegin: 0 the display's own surface with no flip after (one buffer, as before), else 1 + the window half: 1 the back
    // buffer (half 0), 2 the own surface (half 1), each flipped to by dpoClean once written. dpoBack: the back buffer (made in
    // dpoPrep). No initializers (see validatedAt; zero = one buffer).
    unsigned dpoSel;
    IOMemoryMap *dpoBack;
    uint32_t dpoDrops;
    IOMemoryMap *outMap() const {return fake && dpoSel==1 && dpoBack?dpoBack:bootMapping;}
    void setDrawn(uint32_t x,uint32_t y,uint32_t w,uint32_t h) {uint32_t *b=barRect[barSlot()&1];b[0]=x;b[1]=y;b[2]=w;b[3]=h;}
    // The bars around picture R (x, y, w, h) of a W x H buffer at DST black, unless that buffer already has them (the same R last,
    // or all black). Device or write-combined memory: one aligned 32-bit store at a time.
    void fillBars(volatile void *dst,uint64_t stride,uint32_t W,uint32_t H,const uint32_t R[4]) {
        uint32_t *b=barRect[barSlot()&1];
        const bool same=b[0]==R[0] && b[1]==R[1] && b[2]==R[2] && b[3]==R[3],black=!b[0] && !b[1] && !b[2] && !b[3];
        if(same || black)return;
        for(uint32_t y=0;y<H;++y) {
            volatile uint32_t *row=reinterpret_cast<volatile uint32_t *>(static_cast<volatile uint8_t *>(dst)+uint64_t(y)*stride);
            if(y<R[1] || y>=R[1]+R[3]){for(uint32_t x=0;x<W;++x)row[x]=0xff000000u;continue;}
            for(uint32_t x=0;x<R[0];++x)row[x]=0xff000000u;
            for(uint32_t x=R[0]+R[2];x<W;++x)row[x]=0xff000000u;
        }
        letterBars++;
    }
    uint32_t letterFrames,letterBars;   // DISP3 kit 1: letterboxed frames made, bar fills (no initializers)
    // iceland w6-disp2, icedisp_scaler=1: how many swaps were refused for their geometry alone have been said (the first 8).
    unsigned geometryRefusals=0;
    static uint64_t nowUs() {uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time(),&ns);return ns/1000;}
    unsigned validatedCount() const {unsigned n=0;for(auto entry: validated)if(entry)++n;return n;}
    void stat(unsigned index) {if(fake)return;native_legacy_swapstat[index]=native_legacy_swapstat[index]+1;}
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // iceland DP2: the board's observers (NativeGopDisplayProbe.cpp) and the file's counters, as this class's members of the same
    // names: unqualified calls in the members below find these first. The panel's instance passes every call on as before; the
    // fake display's counts go to dpf[] alone.
    void native_legacy_registration_observed(IOService *s) {if(fake){dpf[kFkRegistrations]++;return;}::native_legacy_registration_observed(s);}
    void native_legacy_client_observed(IOReturn status,IOUserClient *client) {
        if(!fake){::native_legacy_client_observed(status,client);return;}
        dpf[kFkOpens]++;if(status)dpf[kFkOpenFails]++;
        if(dpf[kFkOpens]<=12){char name[20]={};proc_selfname(name,sizeof(name));IOLog("dpfake: %s opens the display: %#x\n",name,status);}
    }
    void native_legacy_pm_observed(unsigned stage,IOReturn status,unsigned long ordinal) {
        if(!fake){::native_legacy_pm_observed(stage,status,ordinal);return;}
        if(status)IOLog("dpfake: power stage %u: %#x (state %lu)\n",stage,status,ordinal);
    }
    void native_legacy_frame_observed(unsigned kind,uint64_t count,uint64_t minx,uint64_t miny,uint64_t maxx,uint64_t maxy) {
        if(!fake){::native_legacy_frame_observed(kind,count,minx,miny,maxx,maxy);return;}
        if(kind==1){dpf[kFkBlank]++;dpoClean();}
    }
    void native_legacy_swap_validation_observed(bool accepted,unsigned reason,const void *request,const void *surface) {
        if(!fake){::native_legacy_swap_validation_observed(accepted,reason,request,surface);return;}
        if(accepted){
            if(!dpf[kFkAccepted]++)IOLog("dpfake: first swap accepted (reason %u): WindowServer presents to the second display\n",reason);
            if(fakeMode==4 && !fakePlugged) {   // INST17R5 A3: counted, said for the first 8 and then at each power of two
                const uint32_t n=++dpf[kFkUnplugSwaps];
                if(n<=8 || !(n&(n-1)))IOLog("dpfake: swap %u accepted while the DP-out display is unplugged (icedpo_nomode %u: %s)\n",n,
                                            nomodeOn()?1u:0u,nomodeOn()?"no mode published, WindowServer still presents":"the placeholder mode is published");
            }
        }
        else{dpf[kFkRefused]++;dpf[kFkReason]=reason;if(dpf[kFkRefused]<=4)IOLog("dpfake: swap refused, reason %u\n",reason);}
    }
    void native_legacy_surface_rejected(uint64_t w,uint64_t h,uint32_t f,uint32_t p,uint64_t s,uint64_t a,uint64_t b) {
        if(!fake){::native_legacy_surface_rejected(w,h,f,p,s,a,b);return;}
        if(dpf[kFkRejected]++<4)IOLog("dpfake: refused surface %llux%llu format %08x planes %u stride %llu\n",w,h,f,p,s);
    }
    void native_legacy_transfer_observed(IOReturn status,const void *request,uint64_t bytes) {
        if(!fake){::native_legacy_transfer_observed(status,request,bytes);return;}
        if(status && dpf[kFkCopyFails]++<4)IOLog("dpfake: copy not done: %#x\n",status);
    }
    void native_legacy_copy_timing_observed(uint64_t ticks,uint64_t bytes) {
        if(!fake){::native_legacy_copy_timing_observed(ticks,bytes);return;}
        uint64_t ns=0;absolutetime_to_nanoseconds(ticks,&ns);
        const uint32_t us=uint32_t(ns/1000);if(us>dpf[kFkCopyUsMax])dpf[kFkCopyUsMax]=us;
        dpoCopyUsLast=us;   // DISP3: the per-swap copy time (dpoReport)
        if(!dpf[kFkCopies]++)IOLog("dpfake: first frame copied into the RAM surface: %llu bytes in %u us\n",bytes,us);
        if(monOn())monCount(kMonCopied);
        dpoClean();   // DP10: the DPU reads this memory around the processor's cache
    }
    // iceland DP10: the DP-out display's RAM surface is the DPU's framebuffer (read non-cacheable): each frame cleaned to memory
    // DISP3 kit 3: the buffer this frame went to (outMap), then, double buffered, the flip to it (it latches at INTF_0's next
    // vblank; the buffer that was on the screen is written again only after that: dpoBegin)
    void dpoClean() {
        if(!fake || fakeMode!=4)return;
        IOMemoryMap *out=outMap();
        if(out && !dpoWc(out))flush_dcache64((addr64_t)out->getVirtualAddress(),(unsigned)out->getLength(),false);
        else if(out)__asm__ volatile("dsb sy" ::: "memory");   // DISP3 kit 4: write-combined: the stores out before the flip
        if(dpoSel){const int r=hakios_iceland_dpout_present(dpoSel-1);monCopied=!r;monFlip=r==-2 && monBusy?dpoSel:0;dpoSel=0;}   // (monFlip: P123-88B)
    }
    // DISP3 kit 3, boot-arg icedpo_dbuf=1|2 (built in =1; =0 on a line: one buffer, as before): see bsd/dev/hakios_iceland_dpu.c
    // (hakios_iceland_dpout_target). Before a frame is written: which buffer (dpoSel). False: drop this frame (the last flip has
    // not latched within 50 ms, or the DPU's lock was busy): the buffer on the screen is never written.
    static bool dbufOn() {static int on=-1;if(on<0){unsigned v=0;PE_parse_boot_argn("icedpo_dbuf",&v,sizeof v);on=(v==1 || v==2);}return on==1;}
    // icedpo_fence (default 1, =0 off): gate the DP-out copy on the GPU fence (yzddmr6/onepluspad-2pro-macos ea4760be, BSD-2-Clause-Patent)
    static bool fenceOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icedpo_fence",&v,sizeof v);on=v!=0;}return on==1;}
    bool dpoBegin() {
        dpoSel=0;
        if(!fake || fakeMode!=4 || !dbufOn())return true;
        const int r=hakios_iceland_dpout_target(50000);
        if(r==0 && !dpoBack)return true;   // (no back buffer here: one buffer)
        if(r>=0){dpoSel=unsigned(r)+1;return true;}
        if(r==-1)return true;              // no double buffer now (unplugged, the self-test, no back buffer): one buffer
        dpoDrops++;
        return false;
    }
    void dpoDrop(const OriginalLegacySwapRequest *request) {transferred=true;endCopy(request);}
    // ---- P123-88B, boot-arg icedpo_direct=1 (code default 0 until a dock test; live: kern.icedpo_direct): the monitor's pipe reads WindowServer's
    // surface itself, instead of a copy by the processor on WindowServer's own thread (cdock8: 6.3 ms the first, 23.5 ms the longest). The registers,
    // the windows and the latch are bsd/dev/hakios_iceland_dpu.c's. Members and functions of its own: the built-in screen's path stays as it is.
    //   taken    a plain picture of the mode's own size (monTake); every other one is copied as before
    //   waits    for the swap's own GPU work, by looking every 200 us: the GPU's completion watch has one entry, and that is the built-in screen's
    //   ends     when the picture is on the screen: WindowServer gets the surface before it back only then. Also after a copied or a black picture that
    //            follows a direct one (monHold); never retired early then (kickOnce), never dropped at once (monAgain)
    //   held     each surface as long as a window has it; let go when only we hold it (monTidy; the copy's kept view may be a second hold: heldHere),
    //            when a new one needs the window, and after an unplug once INTF_0 has stopped (monGone)
    //   doubt    a flush or a latch that does not come within 50 ms or four refreshes, the longer one: the swap ends all the same, so WindowServer goes
    //            on, nothing is let go that may still be read, and this connection copies from then on (monBad)
    // Method: UniXNU-sheng ShengDp.cpp and its display (BSD-2-Clause-Patent) and the direct route of the built-in screen above.
    enum {kMonShown,kMonLatched,kMonLate,kMonLatchUs,kMonCopied,kMonTaken,kMonFreed};
    static void monCount(unsigned k) {native_legacy_mon[k]=native_legacy_mon[k]+1;}
    struct MonSlot {OSObject *surface;IOMemoryDescriptor *memory;uint64_t used,pa;};
    static constexpr unsigned kMonSlots=4;
    MonSlot monSlots[kMonSlots];         // no initializers, all of these (see validatedAt)
    uint64_t *monPages;                  // a surface's pages while it is mapped; null: no direct route in this system
    IOTimerEventSource *monTimer;
    const OriginalLegacySwapRequest *monFor,*monReq;   // the swap that waits to be taken up; the one whose picture waits for its latch
    const OriginalLegacySwapRequest *monKeep;          // the one whose copy waits for a free buffer, since monKeepAt
    uint64_t monClock,monSince,monAt,monKeepAt;        // since when monFor waits; since when for a flush, or the flip of monReq
    uint32_t monFence,monBusy,monNext;   // monFor's own fence; the slots that are or may be on the screen, a bit each; monReq's slot + 1 (0: a copy)
    uint32_t monFlip,monSaid;            // a copy's buffer + 1: written, but the flip found the watch thread's lock taken; the plug whose first picture was said
    bool monBad,monCopied;
    bool monOn() const {return monPages!=nullptr;}
    // REQUEST has ended: the next swap may be at the same address, and must not find the fence or the time of this one
    void monForget(const OriginalLegacySwapRequest *request) {
        if(monFor==request)monFor=nullptr;
        if(monKeep==request)monKeep=nullptr;
        if(monOn() && copyFenceFor==request)forgetCopyFence();
    }
    bool monOnScreen() const {return monBusy!=0;}    // a surface of WindowServer's is, or may be, on the monitor
    uint32_t monLimit() const {return dpoMhz>80000 || !dpoMhz?50000:uint32_t(4000000000ull/dpoMhz);}   // (80 Hz: four refreshes are 50 ms)
    // the surfaces on the screen, for the GPU's writers (icefb_latch's hold)
    void monNote() {
        const int next=int(monNext)-1;
        uint64_t shown=0;
        for(int k=0;k<int(kMonSlots);++k)if((monBusy>>k&1) && k!=next)shown=monSlots[k].pa;
        if(fbLatchOn())agx_scanout_monitor(shown,next>=0?monSlots[next].pa:0,monLimit()/2);
    }
    // come back in US: 0 the rest of the running refresh, then a moment
    bool monWait(uint32_t us) {
        uint32_t frame=0;uint64_t since=0,period=0;
        if(!us)us=hakios_iceland_dpout_refresh(&frame,&since,&period) && period>since?uint32_t((period-since)/1000)+150:200;
        transferred=true;monTimer->setTimeoutUS(us);return true;
    }
    // how many times this display itself holds SURFACE: a kept view of the copy, a window
    int heldHere(const OSObject *surface) const {
        int n=0;
        for(const auto &view:views)n+=view.surface==surface;
        for(const auto &slot:monSlots)n+=slot.surface==surface;
        return n;
    }
    void monFree(MonSlot &slot) {
        if(!slot.surface)return;
        slot.memory->complete();OSSafeReleaseNULL(slot.memory);OSSafeReleaseNULL(slot.surface);slot.pa=0;monCount(kMonFreed);
    }
    // at each picture: what WindowServer has thrown away goes (the kept views too: copies are rare now, and they are only looked through at a copy)
    void monTidy() {
        for(unsigned k=0;k<kMonSlots;++k)
            if(monSlots[k].surface && !(monBusy>>k&1) && monSlots[k].surface->getRetainCount()<=heldHere(monSlots[k].surface) &&
               hakios_iceland_dpout_map(k,nullptr,0))monFree(monSlots[k]);
        for(auto &view:views)if(view.surface && view.surface->getRetainCount()<=heldHere(view.surface))dropView(&view);
    }
    // SURFACE's window, a new one mapped into the one unused for longest; -1: it cannot be shown directly, -2: not now
    int monSlot(OSObject *surface,IOMemoryDescriptor *memory) {
        int pick=-1;
        ++monClock;
        for(unsigned k=0;k<kMonSlots;++k)if(monSlots[k].surface==surface && monSlots[k].memory==memory){monSlots[k].used=monClock;return int(k);}
        for(unsigned k=0;k<kMonSlots;++k) {
            if(monBusy>>k&1)continue;
            if(pick<0 || (monSlots[pick].surface && (!monSlots[k].surface || monSlots[k].used<monSlots[pick].used)))pick=int(k);
        }
        if(pick<0 || memory->prepare()!=kIOReturnSuccess)return -1;
        uint32_t count=0;bool ok=true;
        SegWalk walk(memory);
        for(IOByteCount offset=0;offset<memory->getLength() && ok;) {
            IOByteCount length=0;
            const addr64_t pa=walk.seg(offset,&length);
            ok=pa && !(pa&0xfff) && length;
            for(IOByteCount at=0;ok && at<length && offset+at<memory->getLength();at+=4096)monPages[count++]=pa+at;
            offset+=length;
        }
        if(!ok || !hakios_iceland_dpout_map(uint32_t(pick),monPages,count)){memory->complete();return ok?-2:-1;}
        surface->retain();memory->retain();
        monFree(monSlots[pick]);         // (only now: the window reads the new one)
        monSlots[pick]={surface,memory,monClock,monPages[0]};monCount(kMonTaken);
        return pick;
    }
    // kickOnce, a plain picture of the mode's size. True: taken (on its way, or it waits and the timer comes back); false: the copy's
    bool monTake(const OriginalLegacySwapRequest *request,OSObject *surface,IOMemoryDescriptor *memory,uint64_t stride) {
        const uint64_t now=mach_absolute_time();
        uint32_t submitted=0,retired=0;
        const bool known=readFences(&submitted,&retired);
        int slot=-1,r=1;
        if(monBad || !fakePlugged || !hakios_iceland_dpout_direct_on() || stride>65535 || (stride&63) || memory->getLength()>8192ull*4096)goto copy;
        if(monFor!=request){monFor=request;monSince=now;monAt=0;if(!ownFenceOf(request,&monFence))monFence=submitted;}
        if(known && int32_t(retired-monFence)<0) {
            if(absToUs(now-monSince)<1000000)return monWait(200);
            monFor=nullptr;dpoDrop(request);return true;   // (a GPU that stands still for a second: the picture before stays)
        }
        slot=monSlot(surface,memory);
        if(slot==-1)goto copy;
        if(slot>=0) {
            monNext=uint32_t(slot)+1;monNote();            // (the GPU's writers know it before the pipe does)
            r=hakios_iceland_dpout_show(uint32_t(slot),uint32_t(stride));
            if(!r) {
                monFor=nullptr;monReq=request;monAt=now;monBusy|=1u<<slot;monCount(kMonShown);
                return monWait(0);
            }
            monNext=0;monNote();
            if(r<0)goto copy;
        }
        if(!monAt)monAt=now;
        if(absToUs(now-monAt)<monLimit())return monWait(monAt==now?0:200);
        monGiveUp();
    copy:
        monFor=nullptr;
        return false;
    }
    void monGiveUp() {
        if(monBad)return;
        monBad=true;monCount(kMonLate);
        IOLog("dpout: direct: no latch in time: copies until the next plug\n");
    }
    // The copy (or black) for REQUEST has been written and flipped while a direct picture was on the screen: the swap ends when that flip has latched
    bool monHold(const OriginalLegacySwapRequest *request) {
        const bool flipped=monCopied || monFlip;
        monCopied=false;
        if(!flipped || !monBusy)return false;
        monReq=request;monNext=0;monAt=mach_absolute_time();
        return monWait(monFlip?200:0);
    }
    // The copy's buffer is not free yet (dpoBegin): ending the swap now would give WindowServer the picture on the screen back: again, 250 ms at most
    bool monAgain(const OriginalLegacySwapRequest *request) {
        if(!monBusy)return false;
        if(monKeep!=request){monKeep=request;monKeepAt=mach_absolute_time();}
        return absToUs(mach_absolute_time()-monKeepAt)<250000 && monWait(200);
    }
    static void monFired(OSObject *owner,IOTimerEventSource *) {static_cast<NativeLegacyDisplay *>(owner)->monTick();}
    void monTick() {
        if(!monReq){transferred=false;kickSwapQueue();return;}
        const uint32_t us=uint32_t(absToUs(mach_absolute_time()-monAt));
        int r=hakios_iceland_dpout_latched();
        if(monFlip && r>=0) {
            if(!hakios_iceland_dpout_present(monFlip-1)){monFlip=0;monAt=mach_absolute_time();monWait(0);return;}
            r=0;
        }
        if(!r && us<monLimit()){monWait(200);return;}
        monFlip=0;
        if(r>0) {
            monBusy=monNext?1u<<(monNext-1):0;
            if(monNext)monCount(kMonLatched);
            if(monNext && monSaid!=dpf[kFkPlugs]){monSaid=dpf[kFkPlugs];IOLog("dpout: direct: the monitor reads WindowServer's own picture\n");}   // once a plug
            if(us>native_legacy_mon[kMonLatchUs])native_legacy_mon[kMonLatchUs]=us;
        } else if(!r)monGiveUp();
        const OriginalLegacySwapRequest *request=monReq;
        monReq=nullptr;monNext=0;monNote();
        finishTransfer(request,true);
    }
    // the watch thread, after INTF_0 has stopped and the windows are empty (bsd/dev/hakios_iceland_dpu.c dpo_gone); a swap in wait ends by its timer
    static void monGoneCb(void *ctx) {
        NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(ctx);
        if(IOWorkLoop *loop=self->getWorkLoop())loop->runAction([](OSObject *owner,void *,void *,void *,void *)->IOReturn {
            static_cast<NativeLegacyDisplay *>(owner)->monGone();return kIOReturnSuccess;},self);
    }
    void monGone() {
        monBusy=0;monNext=0;monFlip=0;monNote();
        for(auto &slot:monSlots)monFree(slot);
        for(auto &view:views)dropView(&view);   // (the copy's kept views too: 8 MB each at 1920x1080, and nothing comes any more)
        // the next monitor starts on the copy's buffer: black, not a picture copied long ago
        if(bootMapping){bzero(reinterpret_cast<void *>(bootMapping->getVirtualAddress()),size_t(bootMapping->getLength()));bzero(barRect[1],sizeof(barRect[1]));}
    }
    void monStart() {
        if(fakeMode!=4 || !dbufOn() || hakios_iceland_dpout_register_gone(&monGoneCb))return;
        IOWorkLoop *loop=getWorkLoop();
        monTimer=loop?IOTimerEventSource::timerEventSource(this,&NativeLegacyDisplay::monFired):nullptr;
        if(monTimer && loop->addEventSource(monTimer)!=kIOReturnSuccess)OSSafeReleaseNULL(monTimer);
        if(monTimer)monPages=static_cast<uint64_t *>(IOMallocData(8192*sizeof(uint64_t)));
    }
    void native_legacy_retirement_observed(IOService *s) {if(fake){dpf[kFkRetired]++;return;}::native_legacy_retirement_observed(s);}
    void native_legacy_vsync_observed(unsigned event,unsigned hz) {if(fake){if(event==1)dpf[kFkTicks]++;return;}::native_legacy_vsync_observed(event,hz);}
    void native_legacy_gpu_fallback_observed(int status) {if(!fake)::native_legacy_gpu_fallback_observed(status);}
    void noteSurface(OSObject *surface,IOMemoryDescriptor *memory) {if(!fake)::noteSurface(surface,memory);}
    void countFormat(unsigned index) {if(!fake)::countFormat(index);}
#endif
#if !(defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS)
    static bool fenceOn() {return false;}
    static bool monOn() {return false;}
    static bool monOnScreen() {return false;}
    void monForget(const OriginalLegacySwapRequest *) {}
    int heldHere(const OSObject *) const {return 1;}
#endif
    void note(unsigned event,int slot,const OriginalLegacySwapRequest *request) {
        if(fake)return;
        if(&native_gpu_trace_enabled && native_gpu_trace_enabled()) {
            OSObject *surface=nullptr;
            if(request)memcpy(&surface,reinterpret_cast<const unsigned char *>(request)+kRequestSurfaces,sizeof(surface));
            IOMemoryDescriptor *memory=surface?native_legacy_surface_descriptor(surface):nullptr;
            uint64_t physical=0;
            // Validation precedes prepare(). Only a retained direct slot owns wired pages.
            for(const auto &wired:directSlots)if(wired.surface==surface && wired.memory==memory){physical=wired.physical;break;}
            gpuTraceEvent(GpuTraceDisplay,0,traceId(request),event,uint64_t(uintptr_t(request)),uint64_t(uintptr_t(surface)),physical,
                          slot,shownSlot,pendingSlot,validatedCount());
            if(surface && (event==1 || event==4))gpuTraceEvent(GpuTraceDisplaySurface,0,traceId(request),physical,native_legacy_surface_width(surface),
                native_legacy_surface_height(surface),native_legacy_surface_stride(surface),native_legacy_surface_format(surface),
                native_legacy_surface_allocation(surface),memory?memory->getLength():0);
        }
        uint32_t submitted=0,retired=0;uint32_t outstanding=0;
        if(&native_adreno_fences && native_adreno_fences(&submitted,&retired)){const int32_t d=int32_t(submitted-retired);outstanding=d>0?(d>255?255:uint32_t(d)):0;}
        if(!native_legacy_ring_cap)return;
        const uint32_t n=native_legacy_ring_count;volatile uint64_t *at=native_legacy_ring[n&(native_legacy_ring_cap-1)];
        at[0]=nowUs();
        at[1]=uint64_t(event)<<56|uint64_t(slot+1)<<48|uint64_t(validatedCount()&255)<<40|uint64_t(outstanding)<<24|((uintptr_t(request)>>4)&0xffffff);
        native_legacy_ring_count=n+1;
    }
    // Microseconds since this request was validated, 0 when it is not tracked.
    uint64_t sinceValidated(const OriginalLegacySwapRequest *request) const {
        for(unsigned i=0;i<8;++i)if(validated[i]==request && validatedAt[i])return nowUs()-validatedAt[i];
        return 0;
    }
    void noteFlipDelay(const OriginalLegacySwapRequest *request) {
        const uint64_t us=sinceValidated(request);
        if(!us)return;
        native_legacy_swapstat[14]=native_legacy_swapstat[14]+uint32_t(us);
        if(us>native_legacy_swapstat[13])native_legacy_swapstat[13]=uint32_t(us>0xffffffffull?0xffffffffull:us);
        if(us>100000) {
            stat(12);
            if(!native_legacy_snap_count && native_legacy_ring_cap) {
                const uint32_t n=native_legacy_ring_count;
                for(unsigned i=0;i<64;++i) {
                    const uint32_t from=n>=64?n-64+i:i;
                    const uint32_t mask=native_legacy_ring_cap-1;native_legacy_snap[i][0]=from<n?native_legacy_ring[from&mask][0]:0;native_legacy_snap[i][1]=from<n?native_legacy_ring[from&mask][1]:0;
                }
                native_legacy_snap_count=1;
            }
        }
    }
    void addValidated(const OriginalLegacySwapRequest *request) {
        if(isValidated(request))return;
        for(unsigned i=0;i<8;++i)if(!validated[i]){validated[i]=request;validatedAt[i]=nowUs();return;}
        validated[0]=request;validatedAt[0]=nowUs();
    }
    const OriginalLegacySwapRequest *gpuRequest=nullptr;
    uint64_t gpuTraceRequest=0;
    uint64_t gpuLength=0;
    bool gpuBypass=false;
    // The swap of the frame the GPU client is copying already retired (boot-arg early-retire, default 1). Retiring the offered
    // swap releases the frame shown before it, whose copy has finished (transferred held this one back); the offered frame itself stays
    // in use until the next swap retires, so the compositor never writes a frame the GPU is still reading.
    bool gpuRetired=false;
    // How a half-float surface is encoded (boot-arg fb-half=2: values already sRGB-encoded), as the GPU client converts it.
    static uint32_t halfOfferFormat() {
        static int64_t half=-1;const unsigned mode=argOnce(half,"fb-half",2);       // CHK D5
        return mode==2?NGP_RGBA16F_ENCODED:NGP_RGBA16F_LINEAR;
    }
    // The refresh tick runs on the family's work loop, the loop of the command gate that registers and removes the vsync clients, so the
    // client queue (kLegacyVsyncClients) never changes while the sender walks it.
    IOTimerEventSource *vsyncTimer=nullptr;
    uint64_t vsyncInterval=0,vsyncNext=0;
    unsigned vsyncHz=0;
    // iceland w6-disp2, icedisp_rates=1: the tick's divider over the panel's own rate (1: every refresh, 2: every second). Only a
    // mode change writes it, and only while that boot-arg is on; the tick and getRefreshAttributes read it.
    unsigned rateDiv=1;
    bool vsyncArmed=false;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // iceland w2-vsync: macOS 27.3's WindowServer never enables vsync notifications (type 5) on this display. Tablet run vs-1 and the
    // QEMU bars with vsync=: three selector 72 registrations, yet no kick before the first swap (a type 5 registration ends in
    // kickSwapQueue) and "armed 0" to the end. So on macOS the tick runs without a client once vsync= starts it, as the platform's
    // vblank would: each tick's time is what the swap info of the swaps completed after it reports (collectCompletionReports).
    static constexpr bool kVsyncFree=true;
    uint64_t vsyncStamp;   // no initializer (see validatedAt)
    // iceland w6-perf, boot-arg vsync-lock=1 (default 0: the tick as before; only with vsync=). Two things:
    // - idle stop: with no swap accepted for a second the tick stops (event 2), and the next kick starts it again (armVsync), so an
    //   idle desktop takes no 120 wake-ups a second;
    // - the lock: the panel (~120 Hz as the boot loader leaves it) has no interrupt here, and a work-loop timer of its own drifts
    //   against it, so every few seconds a frame lands on the far side of a refresh. Each tick reads the panel's frame counter
    //   and its line counter (the video timing engine's, or a command-mode tear check's): the swap info's vblank time
    //   (collectCompletionReports) is then the panel's real refresh, the period is the panel's measured one (over all the frames
    //   since the first tick), and the next tick comes kLockLeadUs after the refresh that is vsync='s interval on (vsync=120: every
    //   refresh, vsync=60: every second one). No line counter: the period only. On QEMU (no DPU): idle stop only.
    unsigned lockMode=0;                          // the word; 0 off
    bool lockHw=false,lockPhase=false,lockStopped=false;
    uint64_t lockBusyAt=0,lockSecond=0,lockNominal=0;
    // INST17R5 D2 / F-083, icedisp_vbidle (code default 1, =0 off: the tick stops 1 s after the last swap, as before): once the panel's
    // period is measured (lockPeriodQ16: 64 frames over a second, so every tick before that keeps the 1 s), an idle desktop's tick
    // stops 100 ms after the last swap, about 12 refreshes at 120 Hz. The next swap arms it at once again (armVsync's tick at the
    // time of the swap), so the first frame after an idle spell is not late; the idle IRQ / wake-up count falls to a tenth.
    // Method: yzddmr6/onepluspad-2pro-macos 7b4e8fcc (PR 299, BSD-2-Clause-Patent): vblank tick off 100 ms after the last swap
    // once calibrated. The 100 ms is the PR's; the period is OUR panel's measured one (native_legacy_lock[5]).
    uint64_t lockIdle=0;bool vbIdleSaid=false;
    static bool vbIdleOn() {static int on=-1;if(on<0){unsigned v=0;PE_parse_boot_argn("icedisp_vbidle",&v,sizeof v);on=v!=0;}return on==1;}
    uint32_t lockSwaps=0,lockF0=0,lockEpoch=0,lockFrameNs=0;
    uint64_t lockT0=0,lockPeriodQ16=0,lockLastStart=0,lockErrUs=0,lockErrN=0;
    unsigned lockK=1;
    static constexpr uint64_t kLockLeadUs=250;    // after the refresh began, so the tick reads a small, fresh time since it
    // CAIHONG1 (8 Dec), boot-arg icedisp_tp=1 (built in; icedisp_tp=0 on a line: every validated swap taken at the first kick, as
    // before): timed present. WindowServer stamps each swap with the time it is meant to be shown (the request's +1072, the
    // continuous time this ABI's kRequestSwapInfoA already copies into the swap info). Until now a swap was taken at the first kick
    // even when it was meant for a later refresh, so a frame showed one refresh early and the next one then waited: uneven pacing.
    // Here a swap whose time lies more than half a refresh past the end of the refresh the panel is in waits (the family queue
    // keeps it pending; the swaps behind it wait as they do behind any pending swap) until one refresh before its time, when the
    // timer kicks the queue and the swap is taken as before. Taken at once, as before, when: no time is set; the time is at most
    // half a refresh past the next refresh's end; it is more than 120 refreshes away (a stale or foreign stamp); the panel's
    // period or phase is not known (vsync-lock=1 measures both from the NT36536's own frame and line counters, lockTick; nothing
    // here is guessed); the tick has stopped (idle); the display is the DP-out / fake one (its clock is the monitor's). And the
    // 2-frame latch-up window: a stamp between 3/4 and 15/16 of a refresh past the next end is the one WindowServer writes when
    // only one page is free; holding it keeps two pages busy for good, so it is taken at once (explicit presentAtTime targets a
    // whole refresh or more out are still honoured). No register is touched: a work-loop timer and the queue's own kick.
    // Method: breezeczz/UniXNU-caihong ff3f7ef (v114-v115) package/PadDpuTimedPresent.inc + PadDpuScanout.inc padPresentNotDue
    // (the file is BSD-2-Clause-Patent but says it is adapted from brunostjohn/ios-on-switch-lmao, GPL: the method only, nothing
    // copied; written here our way on lockTick's own period and phase). Sheng: the timed present of UniXNU GopFramebuffer d0848aa
    // (its latch-up hunks GPL-derived: the method only). Values ours: the period and the refresh starts are the panel's measured
    // ones (vsync-lock), the 1/2, 3/4, 15/16 refresh bounds are the method's, in units of our period. Lines "disp: icedisp_tp: ..."
    // for the first 16 holds and every 4096th, with the counts.
    IOTimerEventSource *tpTimer;                    // no initializers (see validatedAt)
    const OriginalLegacySwapRequest *tpHeld;        // compared only, never read through (the queue owns the request)
    uint64_t tpUntil;
    uint32_t tpStat[6];                             // held, due, latch-up taken, no period / phase, beyond 120 refreshes, timer kicks
    // KERNB Task3 (9 Dec), boot-arg icetp (default ON since EN11A, icetp=0 off, NOT built in: a line word): timed present on a period
    // measured from our own confirmed swap completions (retireSwap), for the cases tpHold cannot serve (no
    // vsync-lock panel phase: QEMU, command-mode reads unavailable). Method: UniXNU GopFramebuffer PR #14
    // d0848aa (BSD-2-Clause-Patent; its latch-up hunks GPL-derived, so the estimator and the due/hold bounds
    // below are re-implemented fresh here, not copied): a 64-completion telescoping span (intermediate
    // completion jitter cancels, span average, 3:1 carry) estimates the panel period within a few us; an
    // IOMFB finish stamp at nextFrameEnd+0.875P (the 2-frame latch-up stamp) is DUE, while an explicit target
    // a whole period or more out is held until one period before it. Phase age is bounded (16 periods
    // uncalibrated, 120 calibrated): past it nothing is held, so a stale anchor can never trap a swap. The
    // hold mechanism (tpTimer/tpHeld/tpUntil and tpFired's kick) is tpHold's, shared: at most one hold stands.
    // The word is parsed per call (no function-local statics: __DATA stays +0 against gain9).
    // PERF11A rank8 (10 Dec): PR #14's relbufinfo notify is now ported behind this same word (default on since EN11A, icetp=0 off):
    // the stub table binds native_legacy_relbufinfo_notify_dispatch at the family's relbufinfo_notify_dispatch
    // (gen_abi.py overlay note; address verified against the m3 collection's symbol table), registerService
    // publishes SupportRelbufInfoCb only with the word on, and collectCompletionReports sends the release
    // notification (swapID, now, now) as each swap's buffer retires. Re-implemented here in our shape (no
    // GPL-derived latch hunks; the estimator above is KERNB Task3's own).
    uint64_t tpEstPeriod;       // measured period (0: nominal vsyncInterval)
    uint64_t tpEstAnchor;       // last confirmed completion (mach_absolute_time; retireSwap)
    uint64_t tpEstSpanStart;
    uint32_t tpEstSpanCount;
    uint32_t tpEstStat[4];      // held, due, latch-up stamp taken due, no phase / stale anchor
    uint32_t tpRelbufStat[2];   // PERF11A rank8: relbufinfo dispatches ok, failed (object state, not __DATA)
    static bool tpEstOn() {uint32_t v=1;(void)PE_parse_boot_argn("icetp",&v,sizeof(v));return v==1;}   // EN11A: default on (absent=1); icetp=0 off; other values as before (==1)
    // S16-K1 LF-07, icedisp_tpcal (code default 1, =0 off: the estimator as before). cinst16 printed "calibrated 0, no phase 585": the
    // span above restarts at every completion that is not one refresh after the last, and about one frame in four takes two refreshes
    // (histogram 4478/1531/15/10/5/2), so 64 clean one-refresh gaps in a row never came. With the word a gap of 2, 3 or 4 refreshes
    // (within 1/8 of a refresh of the whole multiple) counts as that many vblanks: the span is 64 VBLANKS, not 64 completions
    // (UniXNU GopFramebuffer d0848aa / 530edd8, lenzhang 0181e3cf: the 64-vblank period estimate; method only, written fresh here).
    // The period it estimates is the panel's own (from our completions), the nominal is vsyncInterval.
    static bool tpCalWord() {static int64_t c=-1;return argOnce(c,"icedisp_tpcal",1)!=0;}
    void tpEstObserveCal(uint64_t now) {
        const uint64_t nominal=vsyncInterval;
        if(!nominal || !tpEstAnchor || now<=tpEstAnchor) {tpEstSpanStart=now;tpEstSpanCount=0;}
        else {
            const uint64_t delta=now-tpEstAnchor;
            const uint64_t k=(delta+nominal/2)/nominal;                         // refreshes in the gap
            const uint64_t off=delta>k*nominal?delta-k*nominal:k*nominal-delta;
            if(k<1 || k>4 || off>nominal/8) {tpEstSpanStart=now;tpEstSpanCount=0;}   // not on the grid: start over
            else {
                if(tpEstSpanCount==0)tpEstSpanStart=tpEstAnchor;
                tpEstSpanCount+=uint32_t(k);
                if(tpEstSpanCount>=64) {
                    const uint64_t spanAvg=(now-tpEstSpanStart+tpEstSpanCount/2)/tpEstSpanCount;
                    tpEstPeriod=tpEstPeriod?(tpEstPeriod*3+spanAvg+2)/4:spanAvg;
                    tpEstSpanStart=now;tpEstSpanCount=0;
                    if(tpCalLines++<4)IOLog("disp: icedisp_tpcal=1: the period %llu us calibrated over 64 vblanks (nominal %llu us)\n",absToUs(tpEstPeriod),absToUs(nominal));
                }
            }
        }
        tpEstAnchor=now;
    }
    uint32_t tpCalLines,retfixCount;   // no initializers (see validatedAt)
    void tpEstObserve(uint64_t now) {
        if(!tpEstOn())return;
        if(tpCalWord()){tpEstObserveCal(now);return;}
        const uint64_t nominal=vsyncInterval;
        if(!nominal || !tpEstAnchor || now<=tpEstAnchor) {tpEstSpanStart=now;tpEstSpanCount=0;}
        else {
            const uint64_t delta=now-tpEstAnchor;
            if(delta<nominal-nominal/8 || delta>nominal+nominal/8) {tpEstSpanStart=now;tpEstSpanCount=0;}
            else if(tpEstSpanCount==0) {tpEstSpanStart=tpEstAnchor;tpEstSpanCount=1;}
            else if(++tpEstSpanCount>=64) {
                const uint64_t spanAvg=(now-tpEstSpanStart+tpEstSpanCount/2)/tpEstSpanCount;
                tpEstPeriod=tpEstPeriod?(tpEstPeriod*3+spanAvg+2)/4:spanAvg;
                tpEstSpanStart=now;tpEstSpanCount=0;
            }
        }
        tpEstAnchor=now;
    }
    bool tpEstHold(const OriginalLegacySwapRequest *request) {
        if(!tpEstOn() || fake)return false;
        const uint64_t now=mach_absolute_time();
        if(tpHeld==request && now<tpUntil)return true;          // still waiting on tpHold's timer (tpFired kicks)
        uint64_t stamp=0;memcpy(&stamp,reinterpret_cast<const unsigned char *>(request)+kRequestSwapInfoA,8);
        if(stamp==0)return false;
        const uint64_t cont=mach_continuous_time(),asleep=cont>now?cont-now:0;
        if(stamp<=asleep)return false;
        const uint64_t at=stamp-asleep;                          // the stamp in absolute time
        const uint64_t period=tpEstPeriod?tpEstPeriod:vsyncInterval;
        if(!period || !tpEstAnchor || tpEstAnchor>now){tpEstStat[3]++;return false;}
        const uint64_t elapsed=now-tpEstAnchor,agePeriods=elapsed/period;
        const uint64_t maxAge=tpEstPeriod?120:16;
        if(agePeriods>=maxAge){tpEstStat[3]++;return false;}    // stale anchor: taken at once, never trapped
        if(at-now>120*period){tpEstStat[3]++;return false;}
        const uint64_t nearest=tpEstAnchor+((elapsed+period/2)/period)*period;
        const uint64_t dist=nearest>now?(nearest-now):(now-nearest);
        const uint64_t uncertainty=agePeriods*(tpEstPeriod?(period/4096):(period/512));
        if(dist<=uncertainty){tpEstStat[1]++;return false;}     // on the refresh grid: unphased, taken at once
        const uint64_t nextEnd=nearest>now?nearest:(nearest+period);
        if(at<=nextEnd+period/2){tpEstStat[1]++;return false;}
        if(at>nextEnd+period*3/4 && at<nextEnd+period-period/16){tpEstStat[2]++;return false;}   // 2-frame latch-up stamp: due
        if(!tpTimer) {
            IOWorkLoop *loop=getWorkLoop();
            IOTimerEventSource *t=loop?IOTimerEventSource::timerEventSource(this,&NativeLegacyDisplay::tpFired):nullptr;
            if(!t || loop->addEventSource(t)!=kIOReturnSuccess){OSSafeReleaseNULL(t);tpEstStat[3]++;return false;}
            tpTimer=t;
        }
        uint64_t wake=at-period,least=0;nanoseconds_to_absolutetime(500000,&least);
        if(wake<now+least)wake=now+least;
        tpHeld=request;tpUntil=wake;tpTimer->wakeAtTime(wake);
        if(tpEstStat[0]++<16 || (tpEstStat[0]&4095)==0)
            IOLog("disp: icetp: a swap waits %llu us for its refresh (%llu us past the next end); held %u, due %u, latch-up due %u, "
                  "no phase %u (period %llu us, calibrated %u)\n",absToUs(wake-now),absToUs(at-nextEnd),tpEstStat[0],tpEstStat[1],
                  tpEstStat[2],tpEstStat[3],absToUs(period),tpEstPeriod?1:0);
        return true;
    }
    static bool tpOn() {static int64_t c=-1;return argOnce(c,"icedisp_tp",0)==1;}
    static void tpFired(OSObject *owner,IOTimerEventSource *) {
        auto *self=static_cast<NativeLegacyDisplay *>(owner);
        self->tpHeld=nullptr;self->tpStat[5]++;self->kickSwapQueue();
    }
    bool tpHold(const OriginalLegacySwapRequest *request) {
        if(!tpOn() || fake || lockMode==0 || lockStopped)return false;
        const uint64_t now=mach_absolute_time();
        if(tpHeld==request && now<tpUntil)return true;          // still waiting: its timer kicks the queue
        tpHeld=nullptr;
        uint64_t stamp=0;memcpy(&stamp,reinterpret_cast<const unsigned char *>(request)+kRequestSwapInfoA,8);
        if(stamp==0)return false;
        const uint64_t cont=mach_continuous_time(),asleep=cont>now?cont-now:0;
        if(stamp<=asleep)return false;
        const uint64_t at=stamp-asleep;                          // the stamp in absolute time
        const uint64_t period=lockPeriodQ16>>16;                 // the panel's measured refresh (lockTick)
        if(period==0 || !lockPhase || lockLastStart==0 || lockLastStart>now || now-lockLastStart>=120*period){tpStat[3]++;return false;}
        const uint64_t nextEnd=lockLastStart+((now-lockLastStart)/period+1)*period;   // the end of the refresh the panel is in
        if(at<=nextEnd+period/2){tpStat[1]++;return false;}
        if(at-now>120*period){tpStat[4]++;return false;}
        if(at>nextEnd+period*3/4 && at<nextEnd+period-period/16){tpStat[2]++;return false;}
        if(!tpTimer) {
            IOWorkLoop *loop=getWorkLoop();
            IOTimerEventSource *t=loop?IOTimerEventSource::timerEventSource(this,&NativeLegacyDisplay::tpFired):nullptr;
            if(!t || loop->addEventSource(t)!=kIOReturnSuccess){OSSafeReleaseNULL(t);tpStat[3]++;return false;}
            tpTimer=t;
        }
        uint64_t wake=at-period,least=0;nanoseconds_to_absolutetime(500000,&least);
        if(wake<now+least)wake=now+least;
        tpHeld=request;tpUntil=wake;tpTimer->wakeAtTime(wake);
        if(tpStat[0]++<16 || (tpStat[0]&4095)==0)
            IOLog("disp: icedisp_tp: a swap waits %llu us for its refresh (%llu us past the next end); held %u, due %u, latch-up %u, "
                  "no phase %u, far %u, kicks %u\n",absToUs(wake-now),absToUs(at-nextEnd),tpStat[0],tpStat[1],tpStat[2],tpStat[3],
                  tpStat[4],tpStat[5]);
        return true;
    }
    // CH2 item 1, icedpu_vblirq (no initializers: see validatedAt): the mode that runs (0 none), the work-loop source the
    // interrupt wakes in mode 2, and "this tick is the interrupt's"
    unsigned vblMode;
    IOInterruptEventSource *vblSource;
    bool vblTick;
    // INST21P3 P3-2, boot-arg icetp_vbl (code default 0, not built in; needs icedpu_vblirq=2 so vblCb runs): the hardware vblank
    // edges feed the icetp period / phase estimator above. Before, only swap completions did (retireSwap), and a completion is
    // not an edge: the log said "calibrated 0" with a panel that takes two refreshes for one frame in four. Method: UniXNU
    // GopFramebuffer d0848aa / 530edd8 (the 64-vblank period estimate; BSD-2-Clause-Patent, its latch-up hunks GPL-derived: the
    // method only, nothing copied), LF-07 (surv14); the estimator itself is the one above (tpEstObserve, with icedisp_tpcal's
    // multi-refresh grid), unchanged: only its input is. vblCb (interrupt context) stores the edge's time and bumps a sequence
    // number (no lock, no allocation, no log); the work loop (vblWork, after every armed vblank) takes the newest pair, counts
    // edges the work loop missed (a sequence jump) and feeds the edge. While edges arrive (the last fed one is younger than 30
    // refreshes) completions no longer feed the estimator (their phase is not an edge's); with no edge for 30 refreshes (no vsync
    // client armed the interrupt) they feed it as before. No initializers (see validatedAt).
    volatile uint64_t tvAt;     // the last edge's mach_absolute_time (vblCb)
    volatile uint32_t tvSeq;    // edges the interrupt saw (vblCb)
    uint32_t tvSeen;            // the sequence number the work loop has taken
    uint32_t tvStat[4];         // edges fed, edges missed (sequence jumps), completions that fed because no edge was fresh, calibrations
    uint64_t tvFed;             // the time of the last edge fed
    bool tvOn;
    void tvConsume() {
        const uint32_t s1=__atomic_load_n(&tvSeq,__ATOMIC_ACQUIRE);
        if(s1==tvSeen)return;
        const uint64_t t=tvAt;
        if(__atomic_load_n(&tvSeq,__ATOMIC_ACQUIRE)!=s1)return;     // an edge arrived while reading: the next call takes the pair
        if(s1-tvSeen>1)tvStat[1]+=s1-tvSeen-1;
        tvSeen=s1;
        if(t<=tvFed)return;                                         // (the same edge twice: the interrupt stored the time before it counted)
        tvFed=t;tvStat[0]++;
        if(tvStat[0]==1)IOLog("disp: icetp_vbl=1: the first hardware vblank edge feeds the estimator (sequence %u)\n",s1);
        const bool was=tpEstPeriod!=0;
        tpEstObserve(t);
        if(!was && tpEstPeriod) {
            tvStat[3]++;
            const uint64_t period=tpEstPeriod,phase=period?t%period:0;
            IOLog("disp: icetp_vbl=1: calibrated 1 from the hardware vblank: period %llu us (nominal %llu us), phase %llu us (the edge at %llu us "
                  "uptime, modulo the period); %u edges fed, %u missed, %u completions fed meanwhile\n",absToUs(period),absToUs(vsyncInterval),
                  absToUs(phase),absToUs(t),tvStat[0],tvStat[1],tvStat[2]);
        }
    }
    // retireSwap's feed: a completion feeds the estimator unless a hardware edge fed it within the last 30 refreshes (icetp_vbl=1)
    void tpEstFromCompletion(uint64_t now) {
        if(tvOn && tvFed && vsyncInterval && now>tvFed && now-tvFed<vsyncInterval*30){return;}
        if(tvOn)tvStat[2]++;
        tpEstObserve(now);
    }
#else
    static constexpr bool kVsyncFree=false;
#endif
    // Direct scanout state, used on the work loop only. DPU 9.2 inside the MDP block (0xae01000): VIG 0 and 1 at 0x4000 and 0x6000 (source
    // address 0 at +0x14, stride 0 at +0x24; VIG 1 takes the right half through its own source x), CTL 0 at 0x15000 (flush at +0x18, VIG 0
    // and 1 are bits 0 and 1). i562: a flush of the two pipes latched within 5.4 ms with no start (the panel refreshes by itself).
    // perf1: sample[] are kScanwSamples physical addresses spread over the surface (icedtr_scanw=1's check reads them)
    static constexpr unsigned kScanwSamples=16;
    struct DirectSlot {OSObject *surface;IOMemoryDescriptor *memory;uint32_t iova;uint64_t used,physical;uint64_t sample[kScanwSamples];uint32_t samples;};
    static constexpr unsigned kDirectSlots=4;
    DirectSlot directSlots[kDirectSlots]={};
    IOMemoryMap *mdpMap=nullptr;
    volatile uint32_t *mdp=nullptr;
    uint64_t *directPages=nullptr;
    IOTimerEventSource *latchTimer=nullptr;
    const OriginalLegacySwapRequest *latchRequest=nullptr;
    uint64_t latchStart=0,directClock=0;
    int shownSlot=-1,pendingSlot=-1;
    // gains2, icedtr_fix=1: the slot directToBoot took off the screen, kept from reuse until the panel memory's flush latched
    int retiringSlot=-1;
    uint32_t shownStride=0;
    // Keep the first successful fence snapshot for this request across pending and busy polls.
    const OriginalLegacySwapRequest *fenceFor=nullptr;
    uint32_t fenceTarget=0;
    uint64_t fenceSince=0;
    bool fenceCaptured=false,fenceSlow=false;
    bool fenceLate=false;   // PERF1 item 3 (icegpu_fboost): this take-up's fence was named late to the GPU's DCVS once
    IOTimerEventSource *fenceTimer=nullptr;
    bool directOn=false,directBoot=true;
    static constexpr uint32_t kVig[2]={0x4000,0x6000},kCtlFlush=0x15018,kBootIova=0xb8000000U,kBootStride=0x2fa0;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // iceland w2-direct, boot-arg dpu-direct=1 (default 0: as before): SM8850's four pipes fetch the compositor's surfaces through
    // the display's own SMMU bank (bsd/dev/hakios_iceland_dpu.c, which owns every register write). The slots, the GPU fence wait,
    // the latch timer and the way back to the panel memory are the direct path below, unchanged; only the registers differ.
    uint32_t directPanelStride;   // no initializer (see validatedAt)
    void startDirect() {
        unsigned mode=0;PE_parse_boot_argn("dpu-direct",&mode,sizeof(mode));
        gl4Mode();                      // GL4: its words said once (also where the direct path does not start, e.g. QEMU)
        PE_Video video={};
        if(mode!=1 || !primary || !bootMapping || PE_current_console(&video) || video.v_baseAddr!=bootMapping->getPhysicalAddress())return;
        IOWorkLoop *loop=getWorkLoop();
        // CHK D1 / D2 (icegop_latch2 says itself in hakios_iceland_dpu.c, once the direct path is up)
        if(fenceWait() || wcView())IOLog("icegop: direct path asked: icegop_fencewait=%u icefb_wcview=%u\n",fenceWait(),wcView());

        directPages=static_cast<uint64_t *>(IOMallocData(8192*sizeof(uint64_t)));
        latchTimer=loop?IOTimerEventSource::timerEventSource(this,&NativeLegacyDisplay::latchFired):nullptr;
        fenceTimer=loop?IOTimerEventSource::timerEventSource(this,&NativeLegacyDisplay::fenceFired):nullptr;
        bool ok=directPages && latchTimer && fenceTimer && loop->addEventSource(fenceTimer)==kIOReturnSuccess;
        ok=ok && loop->addEventSource(latchTimer)==kIOReturnSuccess;
        ok=ok && hakios_iceland_dpu_direct_start(video.v_baseAddr,uint32_t(video.v_width),uint32_t(video.v_height),uint32_t(video.v_rowBytes));
        if(!ok) {
            if(loop && fenceTimer)loop->removeEventSource(fenceTimer);
            if(loop && latchTimer)loop->removeEventSource(latchTimer);
            OSSafeReleaseNULL(latchTimer);OSSafeReleaseNULL(fenceTimer);
            if(directPages){IOFreeData(directPages,8192*sizeof(uint64_t));directPages=nullptr;}
            return;
        }
        directPanelStride=uint32_t(video.v_rowBytes);
        directOn=true;setDirectDisplay(this);
    }
    void flip(uint32_t iova,uint32_t stride) {
        shownStride=stride;
        if(!hakios_iceland_dpu_flip(iova))directFailed(1);
    }
    bool directLatched() {return hakios_iceland_dpu_latch2_on()?hakios_iceland_dpu_latched2():hakios_iceland_dpu_flushed();}
    // KIT3 G5, boot-arg icevsync_order=1 (default 0: as before). From yzddmr6/onepluspad-2pro-macos 418ffb0 display-smoothness.patch
    // (BSD-2-Clause-Patent; written here): (1) each page of a flipped surface that is write-back RAM cleaned to memory before the
    // CTL_FLUSH (theirs: the clean rejected surfaces whose pages are not contiguous; ours had none: a CPU-drawn copyback surface
    // could be scanned with its last lines still in a cache), the pages walked per physical run, then one DSB SY; (2) DSB SY
    // before a GPU copy's done is signalled (finishGpuSwap), as the CPU copy already does; (3) a frame is counted shown only when
    // the pipes latched it (theirs: frames-shown "only when the content reaches the display hardware"); one line "disp:
    // icevsync_order:" at 10, 20, 30 s, then every 60 s. Elden 7df6fb5's VSync seqlock barriers (OS-neutral) are already ours
    // (NXB, hakios_iceland_dpu.c vblirq writer / reader), and its dfAwait-before-CTL_FLUSH has no counterpart: this latch wait is
    // armed and checked on the work loop that flips (latchTick from latchTimer / vblWork). sheng 9a69dc2d DisplayTimingProbe.cpp
    // :131-133 orders its flip the same way (DSB SY, CTL_FLUSH, DSB SY); it cleans nothing (nothing more to follow).
    static bool vsyncOrder() {static int on=-1;if(on<0){unsigned v=0,k3=0;
        if(!PE_parse_boot_argn("icevsync_order",&v,sizeof v) && PE_parse_boot_argn("icekit3",&k3,sizeof k3) && (k3&16))v=1;   // KIT3: icekit3 bit 4
        on=v==1;
        if(on)IOLog("disp: icevsync_order=1: write-back pages of a flipped surface cleaned before its flush, DSB before a GPU copy's done, frames counted shown at their latch\n");}return on==1;}
    uint32_t vo[6];               // KIT3 G5: flips cleaned, pages cleaned, pages left (not write-back), latched, let go, GPU copies (no initializer)
    uint64_t voAt;uint32_t voLines;
    void orderClean(int slot) {
        if(!vsyncOrder() || slot<0)return;
        IOMemoryDescriptor *memory=directSlots[slot].memory;
        if(!memory)return;
        uint32_t cleaned=0,left=0;
        SegWalk walk(memory);   // S13-004
        for(IOByteCount offset=0;offset<memory->getLength();) {
            IOByteCount length=0;
            const addr64_t pa=walk.seg(offset,&length);
            if(!pa || !length)break;
            for(IOByteCount at=0;at<length && offset+at<memory->getLength();at+=4096) {
                if((pmap_cache_attributes((unsigned int)((pa+at)>>12))&0xff)==0x2){flush_dcache64(pa+at,4096,true);cleaned++;}
                else left++;
            }
            offset+=length;
        }
        __asm__ volatile("dsb sy" ::: "memory");
        vo[0]++;vo[1]+=cleaned;vo[2]+=left;
    }
    void orderLatch(bool latched) {
        if(!vsyncOrder())return;
        vo[latched?3:4]++;
        const uint64_t now=mach_absolute_time();
        if(!voAt){voAt=now;return;}
        uint64_t ns=0;absolutetime_to_nanoseconds(now-voAt,&ns);
        if(ns<(voLines<3?10ull:60ull)*1000000000ull)return;
        icequiet_stat(IOLog, "disp: icevsync_order: %llu s: flips cleaned %u (pages %u cleaned, %u not write-back); shown at the latch %u, let go unlatched %u; GPU copies %u\n",
              ns/1000000000ull,vo[0],vo[1],vo[2],vo[3],vo[4],vo[5]);
        bzero(vo,sizeof(vo));voAt=now;voLines++;
    }
    // CHK D1, the probe (read only, always): the flipped surface's first page's attribute, a line when it differs from the last
    // flip's (at most 16 lines; the counts stay in native_legacy_wimg).
    static void probeWimg(uint64_t physical) {
        const unsigned w=pmap_cache_attributes((unsigned int)(physical>>12))&0xff;
        const unsigned k=w==0x6?0:w==0x2?1:2;
        native_legacy_wimg[k]=native_legacy_wimg[k]+1;
        if(w!=native_legacy_wimg[3] || (native_legacy_wimg[0]+native_legacy_wimg[1]+native_legacy_wimg[2])==1) {
            const uint32_t was=native_legacy_wimg[3];native_legacy_wimg[3]=w;
            const uint32_t n=native_legacy_wimg[4];native_legacy_wimg[4]=n+1;
            if(n<16)IOLog("icefb: flip page wimg %#x (was %#x): wc %u cb %u other %u\n",w,was,
                          native_legacy_wimg[0],native_legacy_wimg[1],native_legacy_wimg[2]);
        }
    }
    // The pipes keep the panel's stride, size and format (only their address changes): any other surface is copied.
    bool directStrideFits(uint64_t stride) const {return stride==directPanelStride;}
    // S10G-K1 (14 Dec 2026), boot-arg icedisp_zc (built in =1, icedisp_zc=0 off): LOG ONLY. A swap the display pipes scan out themselves
    // (hakios_iceland_dpu.c, dpu-direct) counts as zc; every swap that falls to the copy is counted with its cause, and every 10 s one
    // "disp: [ZC]" line gives the deltas: zc and copy swaps, the copies by cause (direct off, half-float surface, GPU bypass, a flip still
    // in flight for its latch, a scaled frame, a stride that is not the panel's, no slot for the surface), the GPU-fence waits (begun,
    // 8 ms or more, cut at 50 ms, the longest) and the latches (count, mean, longest). Nothing here changes a decision. Model: Pudding's
    // [PUDPU] counters (daisukiKaffuChino/UniXNU-pudding scripts/pudding_dpu.c, BSD-2-Clause-Patent); the scanout is not theirs, it is ours.
    uint32_t unstuck=0;
    static bool unstickOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icedisp_unstick",&v,sizeof v);on=v!=0;}return on==1;}
    static bool zcOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icedisp_zc",&v,sizeof v);on=v!=0;}return on==1;}
    uint32_t zcWhy[8]={},zcPrev[16]={};
    uint64_t zcAt=0;
    void zcNote(unsigned why) {if(why<8)zcWhy[why]=zcWhy[why]+1;}
    void zcTick() {
        const uint64_t now=mach_absolute_time();
        const uint32_t cur[8]={native_legacy_direct[0],uint32_t(native_legacy_swapstat[7]),native_legacy_direct[9],native_legacy_direct[13],
                               native_legacy_direct[12],native_legacy_direct[5],uint32_t(native_legacy_swapstat[10]),native_legacy_fence250};
        uint64_t ns=0;
        if(zcAt)absolutetime_to_nanoseconds(now-zcAt,&ns);
        if(zcAt && ns<10000000000ull)return;
        if(zcAt) {
            uint32_t d[8],w[8];
            for(unsigned i=0;i<8;++i){d[i]=cur[i]-zcPrev[i];w[i]=zcWhy[i]-zcPrev[8+i];}
            IOLog("disp: [ZC] %u s: direct %s; zc %u copy %u (off %u half %u bypass %u latch %u scaled %u stride %u slot %u); fence waits %u (8 ms or more %u, cut %u, longest %u us); latches %u (mean %u us, longest %u us); released with no latch %u; 250 ms waits %u\n",
                  unsigned(ns/1000000000ull),directOn?"on":"off",d[0],d[1],w[0],w[1],w[2],w[3],w[4],w[5],w[6],d[2],d[3],d[4],
                  uint32_t(native_legacy_direct[11]),d[6],d[6]?d[5]/d[6]:0,uint32_t(native_legacy_direct[4]),w[7],d[7]);
        }
        for(unsigned i=0;i<8;++i){zcPrev[i]=cur[i];zcPrev[8+i]=zcWhy[i];}
        zcAt=now;
    }
    // S13-010 (S13 lane, 14 Dec 2026), boot-arg icedisp_zch (built in =1, icedisp_zch=0 off): LOG ONLY, the direct-scanout route's health
    // over the boot. xifan's ul223 -> ul224 counters (the producer verdict no longer closes the direct route: direct hits 2 -> 505 in
    // the first two minutes) asked one question we had never counted: how often does the route leave and come back, and does anything
    // close it for good? The audit of our rule: directOn is cleared only by directFailed() (the display bank faulted: hakios_iceland_dpu
    // put the pipes back on the panel memory and turned translation off, so a close is a fault, never a producer check that read 0 a
    // moment after it passed, and never one underrun), and by stop(); every other fall to the copy (half-float, GPU bypass, a latch in
    // flight, a scaled frame, a stride that is not the panel's, no slot) only flips the pipes back to the boot memory for that frame
    // (directToBoot) and the next eligible swap takes the route up again; no count of them is held against the route. This line says so
    // with numbers every 10 s: frames by the route and by the copy, returns to the boot memory, reopens, the longest run of copies in a
    // row, closes (with the cause: 1 the flip was refused, 2 the bank faulted at a latch), and the release-buffer / frame-info
    // capability WindowServer is offered (SupportRelbufInfoCb published, relbufinfo dispatches ok / failed, icefb_finfo's answers).
    // The line is said once more, immediately, at a close. Nothing here changes a decision.
    static bool zchOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icedisp_zch",&v,sizeof v);on=v!=0;}return on==1;}
    uint32_t zchFlips=0,zchCopies=0,zchReopen=0,zchBoot=0,zchRun=0,zchRunMax=0,zchClosed=0,zchWhy=0,zchPrev[5]={};
    bool zchSeen=false,zchPublished=false;
    uint64_t zchAt=0;
    void zchDirectFlip(bool wasBoot) {if(!hakios_iceland_first_direct_at)hakios_iceland_first_direct_at=mach_absolute_time();   // S16 K4 PT-01: icecpu_boostend's "first desktop frame"
        if(!zchOn())return;if(wasBoot && zchSeen)zchReopen++;zchSeen=true;zchFlips++;zchRun=0;}
    void zchCopyFrame() {if(!zchOn())return;zchCopies++;if(++zchRun>zchRunMax)zchRunMax=zchRun;}
    void zchClose(unsigned why) {if(!zchOn())return;zchClosed++;zchWhy=why;zchLine(true);}
    void zchTick() {
        if(!zchOn())return;
        const uint64_t now=mach_absolute_time();
        uint64_t ns=0;
        if(zchAt)absolutetime_to_nanoseconds(now-zchAt,&ns);
        if(zchAt && ns<10000000000ull)return;
        if(zchAt)zchLine(false);
        zchAt=now;
    }
    void zchLine(bool closing) {
        const uint32_t cur[5]={zchFlips,zchCopies,zchReopen,uint32_t(native_legacy_direct[8]),zchClosed};
        uint32_t d[5];
        for(unsigned i=0;i<5;++i){d[i]=cur[i]-zchPrev[i];zchPrev[i]=cur[i];}
        const uint32_t total=d[0]+d[1];
        IOLog("disp: [ZCH]%s direct %s; frames by the route %u (%u%%), by the copy %u; returns to the boot memory %u, reopens %u; longest copy run %u; closes %u (last cause %u); "
              "relbuf: SupportRelbufInfoCb %s, dispatches ok %u failed %u; finfo: answered false %u, key offers %llu\n",closing?" CLOSE":"",directOn?"on":"off",d[0],total?d[0]*100/total:0,d[1],d[3],d[2],zchRunMax,
              zchClosed,zchWhy,zchPublished?"published":"not published",tpRelbufStat[0],tpRelbufStat[1],uint32_t(native_legacy_finfo_stats[0]),(unsigned long long)native_legacy_finfo_stats[1]);
        zchRunMax=0;
    }
    // A fault in the bank (hakios_iceland_dpu_faulted put the pipes back on the panel memory and turned translation off): the
    // copy from now on. The slots let go of their surfaces.
    void directFailed(unsigned why=0) {
        if(!directOn)return;
        zchClose(why);   // S13-010
        directOn=false;directBoot=true;shownSlot=-1;retiringSlot=-1;
        scanNote(-1);   // K19 icefb_latch: nothing of the slots on the screen any more
        for(auto &slot:directSlots)if(slot.surface){slot.memory->complete();OSSafeReleaseNULL(slot.memory);OSSafeReleaseNULL(slot.surface);}
    }
#else
    void startDirect() {
        unsigned mode=0;PE_parse_boot_argn("dpu-scanout",&mode,sizeof(mode));
        if(mode<2 || !&native_ufs_dpu_map || !&native_ufs_dpu_state || !(native_ufs_dpu_state>>31) || !primary)return;
        IODeviceMemory *memory=IODeviceMemory::withRange(0xae01000,0x8f000);
        mdpMap=memory?memory->map(kIOMapAnywhere|kIOMapInhibitCache):nullptr;
        if(memory)memory->release();
        directPages=static_cast<uint64_t *>(IOMallocData(8192*sizeof(uint64_t)));
        IOWorkLoop *loop=getWorkLoop();
        latchTimer=loop?IOTimerEventSource::timerEventSource(this,&NativeLegacyDisplay::latchFired):nullptr;
        fenceTimer=loop?IOTimerEventSource::timerEventSource(this,&NativeLegacyDisplay::fenceFired):nullptr;
        if(!mdpMap || !directPages || !latchTimer || !fenceTimer || loop->addEventSource(fenceTimer)!=kIOReturnSuccess || loop->addEventSource(latchTimer)!=kIOReturnSuccess) {
            OSSafeReleaseNULL(mdpMap);OSSafeReleaseNULL(latchTimer);OSSafeReleaseNULL(fenceTimer);
            if(directPages){IOFreeData(directPages,8192*sizeof(uint64_t));directPages=nullptr;}
            return;
        }
        mdp=reinterpret_cast<volatile uint32_t *>(mdpMap->getVirtualAddress());
        directOn=true;setDirectDisplay(this);
    }
#endif
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // iceland w2-vsync, boot-arg dpu-scanout-probe=1: what a direct scanout on this board would start from, READ ONLY (both mappings
    // are read-only; nothing is written). SM8850's display is not the SM8550 one startDirect knows: MDSS 0x9800000, DPU 13.0 (linux
    // a2e1ea44d3c3 kaanapali.dtsi:4566-4602, dpu_13_0_kaanapali.h:28-85, dpu_hw_sspp_v13.c:43-67, dpu_hw_ctl.c:25-47): CTL 0 at MDP +
    // 0x1f000, VIG 0..3 at MDP + 0x2b000 / 0x34000 / 0x3d000 / 0x46000 with rectangle 0 at + 0x1000, INTF 1 at MDP + 0x18e000; the
    // display's stream is 0x800 of the apps SMMU (0x15000000). Expected, as the boot loader leaves it (this tablet's run 18i,
    // iokit/Kernel/MiniIOMobileFramebuffer.cpp:71-91): the four VIG pipes fetch one address, the boot framebuffer, 848 columns each,
    // through a context bank whose translation is off, so they read physical addresses (32 bits). Lines "disp: dpu: ".
    void probeDpu() {
        unsigned on=0;PE_parse_boot_argn("dpu-scanout-probe",&on,sizeof(on));
        PE_Video video={};
        if(on!=1 || !primary || !bootMapping || PE_current_console(&video))return;
        // Only on this board's panel memory: anywhere else (QEMU) these addresses are not a display controller.
        if(video.v_baseAddr!=0xfc800000 || video.v_width!=3392 || video.v_height!=2400){IOLog("disp: dpu: not this board's panel: not read\n");return;}
        native_legacy_dpu_probe=1;
        auto mapped=[](uint64_t address,uint64_t length)->IOMemoryMap * {
            IODeviceMemory *memory=IODeviceMemory::withRange(address,length);
            IOMemoryMap *map=memory?memory->map(kIOMapAnywhere|kIOMapInhibitCache|kIOMapReadOnly):nullptr;
            OSSafeReleaseNULL(memory);return map;
        };
        IOMemoryMap *mdss=mapped(0x9800000,0x1c9000),*smmu=mapped(0x15000000,0x100000);
        if(!mdss || !smmu){IOLog("disp: dpu: not mapped (MDSS %d, SMMU %d)\n",mdss!=nullptr,smmu!=nullptr);OSSafeReleaseNULL(mdss);OSSafeReleaseNULL(smmu);return;}
        const volatile uint32_t *d=reinterpret_cast<const volatile uint32_t *>(mdss->getVirtualAddress());
        const volatile uint32_t *s=reinterpret_cast<const volatile uint32_t *>(smmu->getVirtualAddress());
        static constexpr uint32_t kCtl0=0x20000,kIntf1Frame=0x18f0ac,kRec0[4]={0x2d000,0x36000,0x3f000,0x48000};
        const uint32_t fetch=d[(kCtl0+0xfc)/4];
        IOLog("disp: dpu: MDSS %08x, ctl0 top %08x flush %08x intf %08x fetch %08x pipe %08x\n",d[0],d[(kCtl0+0x14)/4],d[(kCtl0+0x18)/4],
              d[(kCtl0+0xf4)/4],fetch,d[(kCtl0+0x12c)/4]);
        const uint32_t base=uint32_t(bootMapping->getPhysicalAddress());
        bool same=bootMapping->getPhysicalAddress()<=0xffffffffull && (fetch&0xf0000)==0xf0000;
        for(unsigned p=0;p<4;++p) {
            const volatile uint32_t *r=d+kRec0[p]/4;
            IOLog("disp: dpu: vig%u: format %08x size %08x xy %08x addr %08x stride %08x current %08x\n",p,r[0],r[0x14/4],r[0x18/4],r[0x4c/4],
                  r[0x5c/4],r[0x64/4]);
            same=same && r[0x4c/4]==base && r[0x64/4]==base && (r[0x5c/4]&0xffff)==video.v_rowBytes &&
                 r[0x14/4]==(uint32_t(video.v_height)<<16|uint32_t(video.v_width/4)) && r[0x18/4]==p*uint32_t(video.v_width/4);
        }
        const uint32_t frame0=d[kIntf1Frame/4];IOSleep(100);const uint32_t frame1=d[kIntf1Frame/4];
        IOLog("disp: dpu: intf1 frame %u -> %u in 100 ms (about %u Hz)\n",frame0,frame1,(frame1-frame0)*10);
        // The stream's route (SMMU v2: ID0 0x20, ID1 0x24, SMR 0x800, S2CR 0xc00; CBAR in the second page; the banks after the globals).
        const uint32_t id0=s[0x20/4],id1=s[0x24/4],page=(id1>>31)?0x10000:0x1000,pages=1u<<(((id1>>28)&7)+1);
        bool off=false;unsigned matches=0;
        for(uint32_t i=0;i<(id0&0xff) && i<128;++i) {
            const uint32_t smr=s[(0x800+4*i)/4],s2cr=s[(0xc00+4*i)/4],bank=s2cr&0xff;
            if(!(smr>>31) || ((0x800^smr)&~(smr>>16)&0x7fff))continue;
            ++matches;
            const uint64_t at=uint64_t(pages)*page+uint64_t(bank)*page;
            if(((s2cr>>16)&3) || at+page>0x100000 || page+4*bank>=0x100000){IOLog("disp: dpu: SMR %u %08x S2CR %08x: no bank read\n",i,smr,s2cr);continue;}
            const volatile uint32_t *cb=s+at/4;
            IOLog("disp: dpu: SMR %u %08x S2CR %08x bank %u: cbar %08x sctlr %08x tcr %08x ttbr0 %08x%08x fsr %08x\n",i,smr,s2cr,bank,
                  s[(page+4*bank)/4],cb[0],cb[0x30/4],cb[0x24/4],cb[0x20/4],cb[0x58/4]);
            off=matches==1 && !(cb[0]&1);
        }
        IOLog("disp: dpu: boot framebuffer %llx, %lu B a row: pipes %s, %u stream match(es), translation %s; nothing written\n",
              (unsigned long long)bootMapping->getPhysicalAddress(),video.v_rowBytes,same?"as expected":"NOT as expected",matches,
              off?"off (physical addresses)":"on or unknown");
        mdss->release();smmu->release();
    }
#endif
    // The diagnostic screenshot reads the boot memory, which the display no longer scans: draw the surface on screen into it (rows of the
    // visible width) so the picture shows what the panel shows.
    friend void native_legacy_direct_snapshot(void);
    void snapshot() {
        if(!directOn || directBoot || shownSlot<0 || !bootMapping || !shownStride)return;
        IOMemoryDescriptor *source=directSlots[shownSlot].memory;
        PE_Video video={};uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
        if(!source || PE_current_console(&video) || video.v_baseAddr!=bootMapping->getPhysicalAddress() || video.v_width!=width || video.v_height!=height)return;
        uint8_t *out=reinterpret_cast<uint8_t *>(bootMapping->getVirtualAddress());
        for(uint32_t y=0;y<height && uint64_t(y+1)*video.v_rowBytes<=bootMapping->getLength();++y)
            if(source->readBytes(uint64_t(y)*shownStride,out+uint64_t(y)*video.v_rowBytes,uint64_t(width)*4)!=uint64_t(width)*4)return;
    }
#if !(defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS)
    void flip(uint32_t iova,uint32_t stride) {
        shownStride=stride;
        for(uint32_t vig:kVig){mdp[(vig+0x14)/4]=iova;mdp[(vig+0x24)/4]=stride&0xffff;}
        __asm__ volatile("dsb sy" ::: "memory");
        mdp[kCtlFlush/4]=0x3;
        __asm__ volatile("dsb sy" ::: "memory");
    }
    bool directLatched() {return !(mdp[kCtlFlush/4]&0x3);}
    bool directStrideFits(uint64_t) const {return true;}
#endif
    // The slot that holds this surface, mapping it into a free one (never the one on screen or the one waiting to latch) the first time.
    int directSlot(OSObject *surface,IOMemoryDescriptor *memory) {
        ++directClock;
        int pick=-1;
        if(retiringSlot>=0 && directLatched())retiringSlot=-1;
        for(unsigned k=0;k<kDirectSlots;++k)if(directSlots[k].surface==surface && directSlots[k].memory==memory){directSlots[k].used=directClock;return int(k);}
        for(unsigned k=0;k<kDirectSlots;++k) {
            if(int(k)==shownSlot || int(k)==pendingSlot || int(k)==retiringSlot)continue;
            if(pick<0 || !directSlots[k].surface || (directSlots[pick].surface && directSlots[k].used<directSlots[pick].used))pick=int(k);
        }
        if(pick<0)return -1;
        DirectSlot &slot=directSlots[pick];
        if(slot.surface) {
            slot.memory->complete();OSSafeReleaseNULL(slot.memory);OSSafeReleaseNULL(slot.surface);
            native_legacy_direct[6]=native_legacy_direct[6]+1;
        }
        if(memory->getLength()>8192ull*4096 || memory->prepare()!=kIOReturnSuccess){native_legacy_direct[2]=native_legacy_direct[2]+1;return -1;}
        unsigned count=0;bool ok=true;
        SegWalk walk(memory);   // S13-004
        for(IOByteCount offset=0;offset<memory->getLength() && ok;) {
            IOByteCount length=0;
            const addr64_t pa=walk.seg(offset,&length);
            if(!pa || (pa&0xfff) || !length){ok=false;break;}
            for(IOByteCount at=0;at<length && offset+at<memory->getLength();at+=4096)directPages[count++]=pa+at;
            offset+=length;
        }
        const uint32_t iova=ok?native_ufs_dpu_map(unsigned(pick),directPages,count):0;
        if(!iova){memory->complete();native_legacy_direct[2]=native_legacy_direct[2]+1;return -1;}
        surface->retain();memory->retain();
        slot={surface,memory,iova,directClock,directPages[0],{},0};
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        agx_ub0_slot(directPages[0]);   // P123-88-0
#endif
        // perf1 (icedtr_scanw=1): one word in each of kScanwSamples evenly spaced pages, at a different column in each page
        for(unsigned i=0;i<kScanwSamples && count;++i)
            slot.sample[slot.samples++]=directPages[(uint64_t(2*i+1)*count)/(2*kScanwSamples)]+((0x100+i*0xf0)&0xff8);
        native_legacy_direct[1]=native_legacy_direct[1]+1;
        return pick;
    }
    // A provider's failed query is not completion. Poll without blocking the display work loop;
    // a slow GPU leaves the previous frame on screen until completion or family cancellation.
    bool traceGpuComplete=false;
    uint64_t fencePa;uint32_t fenceNeed,fenceOwn;   // P123-flipwait: the surface taken up (its first page), the last fence that can have drawn it, the swap's own (0: not known). No initializers
    bool gpuWrote(const OriginalLegacySwapRequest *request) {
        traceGpuComplete=false;
        const bool wasArmed=p2Wait;     // S10G-G irqdone: the watch was still armed at this call (the slice timer's, or a kick)
        if(watchOn())p2Unwatch();       // P2 / irqdone: a watch armed at the last call is let go (this call is the poll's, or the interrupt's)
        if(fenceFor!=request) {
            fenceFor=request;fenceTarget=0;fenceSince=0;fenceCaptured=false;fenceSlow=false;fenceLate=false;
        }
        uint32_t submitted=0,retired=0,detail[3]={0,0,4};
        // Preserve the CPU-only backend when no GPU fence interface is linked.
        if(!&native_adreno_fences_detail && !&native_adreno_fences) {
            gpuTraceEvent(GpuTraceDisplayFence,0,traceId(request),0,0,0,0,0,0,0,4);return true;
        }
        const bool known=&native_adreno_fences_detail?native_adreno_fences_detail(&submitted,&retired,detail):
            (&native_adreno_fences && native_adreno_fences(&submitted,&retired));
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // iceland w2-direct: no fences (icegpu's API down) is nothing to wait for, and a fence 50 ms late is not waited for
        // longer (a stuck GPU slows the display, never stops it), as the CPU copy's wait does
        if(!known){fenceFor=nullptr;return true;}
        if(fenceSince) {
            uint64_t late=0;absolutetime_to_nanoseconds(mach_absolute_time()-fenceSince,&late);
            // CHK D2, icegop_fencewait=1 (code default 0: 50 ms, as before; built in =1 since kernel C, =0 on a line = 50 ms): a late fence is not taken for done at 50 ms (the frame
            // would be scanned while the GPU still draws it; UniXNU-caihong 9977d5de CH-D2); the wait goes on to 1 s, then gives up
            // as before (a stuck GPU slows the display, never stops it)
            if(late>=(fenceWait()?1000000000ull:50000000ull)) {
                if(p2On()){p2Stat[12]++;p2Line();}   // P2: cut by the cap (the frame goes with its fence not back)
                native_legacy_direct[12]=native_legacy_direct[12]+1;fenceFor=nullptr;
                // kernel C3 (review kc2-attack-c2-kernel): [12] is raised at 250 ms (with native_legacy_fence250, same statement) and
                // here at the cap; the difference is the frames given up at the cap, this one included (the frame count, not 2 for 1)
                if(fenceWait())IOLog("icegop: icegop_fencewait=1: a fence 1 s late: the frame goes (%u so far)\n",
                                     uint32_t(native_legacy_direct[12]-native_legacy_fence250));
                return true;
            }
        }
#endif
        if(known && !fenceCaptured) {
            fenceTarget=submitted;fenceCaptured=true;fenceOwn=0;
            // FPS1, icefps_pipe=1: the frame's own fence, the last one submitted when its swap came (validateSwap, inside
            // WindowServer's swap_submit: noteOwnFence), not the one at this first take-up. With the display idle the take-up
            // is the kick inside that same swap_submit (no WindowServer submission between), so the two are the same fence but
            // for another client's work; behind a latch the take-up comes a refresh later and its fence also covers work
            // submitted after the swap (FT1's c-fence), which this frame does not need. Never earlier than the frame's work.
            uint32_t own=0;
            if(useOwnFence() && ownFenceOf(request,&own)) {   // S16-K1 LF-01: icefence_own as well as icefps_pipe / icep2
                if(p2On() && int32_t(submitted-own)>0)p2Stat[16]++;   // P2: work submitted after the swap, not waited for
                fenceTarget=own;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
                // P123-flipwait: counted; with icefence_own=2 (a test) the wait ends with the last job that can have drawn this surface
                fenceNeed=agx_flip_need(fencePa,own);fenceOwn=own;
                if(ownWord()==2)fenceTarget=fenceNeed;
#endif
            } else if(p2On())p2Stat[15]++;   // P2: no own fence recorded (the take-up's fence, as before)
        }
        if(known && int32_t(retired-fenceTarget)>=0) {
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            if(fenceOwn) {
                const uint64_t now=mach_absolute_time(),period=lockPeriodQ16>>16;
                agx_flip_waited(fenceNeed,fenceOwn,fenceSince,period && lockLastStart && now>lockLastStart?(now-lockLastStart)%period:0);
            }
#endif
            if(ftOn)hakios_ft_mark(4,request,fenceTarget,fenceSince);   // FPS1: the fence seen back (and since when polled)
            traceGpuComplete=true;
            gpuTraceEvent(GpuTraceDisplayFence,0,traceId(request),1,fenceTarget,submitted,retired,0,detail[0],detail[1],detail[2]);
            if(fenceSince)note(3,-1,request);
            if(fenceSince) {
                uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time()-fenceSince,&ns);
                const uint32_t us=uint32_t(ns/1000);
                native_legacy_direct[10]=native_legacy_direct[10]+us;
                if(us>native_legacy_direct[11])native_legacy_direct[11]=us;
                if(us>=8000)native_legacy_direct[13]=native_legacy_direct[13]+1;
            }
            if(p2On())p2Done(fenceSince);   // P2: no wait, or how long
            else if(irqSlice)irqDone(fenceSince,wasArmed && sliceCall);   // S10G-G irqdone: the wait's count, the missed interrupt
            fenceFor=nullptr;return true;
        }
        if(!fenceSince) {fenceSince=mach_absolute_time();native_legacy_direct[9]=native_legacy_direct[9]+1;stat(6);note(2,-1,request);}
        uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time()-fenceSince,&ns);
        if(ns>=250000000ull && !fenceSlow) {
            gpuTraceEvent(GpuTraceDisplayFence,0,traceId(request),2,fenceTarget,submitted,retired,ns,detail[0],detail[1],detail[2]);
            native_legacy_direct[12]=native_legacy_direct[12]+1;
            native_legacy_fence250=native_legacy_fence250+1;   // kernel C2 d: the 250 ms count alone
            fenceSlow=true;
        }
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // PERF1 item 3 (icegpu_fboost=1, built in; bsd/dev/hakios_iceland_gpu.c hakios_iceland_gpu_fence_late): the take-up's
        // own fence still out 3 ms into the wait -> named to DCVS once, which goes to its top level until that fence is back
        // (at most 50 ms). Before, lateness was only counted after the fence came back (>= 8 ms, [13] above, icegpu_dwb).
        if(!fenceLate && known && fenceCaptured && ns>=3000000ull) {fenceLate=true;hakios_iceland_gpu_fence_late(fenceTarget);}
#endif
        gpuTraceEvent(GpuTraceDisplayFence,0,traceId(request),known?3:4,fenceTarget,submitted,retired,ns,detail[0],detail[1],detail[2]);
        if(watchOn()) {
            // P2: the GPU's completion interrupt ends this wait (p2Irq); the poll stays as the backstop. The fence is read again
            // after the watch is armed, so a completion between the read above and the arming is not missed: then at once.
            // S10G-G irqdone (iceagx_irqdone, built in =1; icep2 not needed): the same arming for the fence this take-up already waits for,
            // the backstop is the slice timer (2 ms; HM-08 / S11-030) instead of a 100-200 us poll; refused (line masked, no source): the poll as before.
            if(p2Arm(fenceTarget))return gpuWrote(request);
            if(p2On())fenceTimer->setTimeoutUS(p2Wait?500:100);
            else {
                if(p2Wait)irqD[0]++;else irqD[1]++;
                fenceTimer->setTimeoutUS(p2Wait?irqSlice:(fastPoll() || pipeOn()?100:200));
            }
            return false;
        }
        fenceTimer->setTimeoutUS(fastPoll() || pipeOn()?100:200);   // FPS1: icefps_pipe polls at PR #10's 100 us
        return false;
    }
    // ---- FPS1 (01 Dec), boot-arg icefps_pipe=1 (default 0: pipeMode 1, and every use below is behind pipeOn()) -----------------
    // The direct path keeps one flip outstanding (the CTL has one set of addresses), and today swap N+1 is taken up only after N's
    // latch has retired N (latchTick -> finishTransfer -> retireSwap -> kickSwapQueue -> kickOnce), its GPU fence target taken
    // then. With the word:
    //  - each swap's own fence is taken at its validation (noteOwnFence; gpuWrote above uses it);
    //  - while N waits for its latch, the swap queued right behind it in the family's pending queue is looked at (pipeWatch: read
    //    only, the latch poll's own wake-ups; no timer of its own) and counted when its fence is back;
    //  - at N's latch (latched, not the 50 ms give-up), that swap is flipped at once if pipeAdmit takes it -- validated, the
    //    family's single main layer (+0x478 == 1, drops & ~8 clear), the family's fence-ready bit +0x47c bit 0 set (elden's
    //    NATIVE_LEGACY_SWAP_SURFACES_READY rule: never ahead of the family's IOSurface fences), the direct path's own surface
    //    conditions, and its own GPU fence back (never a buffer ahead of its fence) -- and only then is N retired, exactly as
    //    finishTransfer would (pipeAhead): N's buffer is let go no earlier than today (at its own latch, a few us later).
    //  - anything else: today's order, unchanged.
    // WindowServer's swap_submit never waits here: validateSwap only reads the fence counters, the kick inside it is today's.
    unsigned pipeMode;                                    // 0 not read (start reads it), 1 off, 2 on; no initializer (see validatedAt)
    uint32_t ownFence[8];bool ownFenceOk[8];              // index for index with validated[] (written at each validation)
    const OriginalLegacySwapRequest *watchFor;            // the queued swap whose early fence was counted (once)
    const OriginalLegacySwapRequest *pipeOrphan;          // flipped ahead but not the family's head after N's retirement
    bool ftOn,latchIrq;uint64_t vblAt;                     // FPS1 probe: iceft on; latchTick from the vblank's work; its time
    bool pipeOn() const {return pipeMode==2;}
    // S16-K1 (15 Dec 2026), SURV14 LF. Four words, each read once (argOnce), code default 1, =0 off:
    //  icefence_own  LF-01: the direct path's take-up waits for the swap's OWN fence (noteOwnFence at the validation), not the newest fence
    //                submitted at the take-up (FT1's c-fence: 91.6 % of cinst16's late frames waited for work sent AFTER the swap). It was
    //                icefps_pipe / icep2 only; the own-fence part is now its own word. Method: ours FPS1; UniXNU-xiaomipad8pro 6bc5699e
    //                and yzddmr6 54e74a17 (BSD-2-Clause-Patent / MIT, method only). Values: the A840 ring's submitted count (readFences).
    //                =2 (P123-flipwait, a test): only for the last job that can have drawn the surface (agx_flip_need), not for others' behind it
    //  icefps_stage  LF-02: with icefps_pipe=1, while a flip waits for its latch the swap queued behind it is staged: when pipeAdmit takes it
    //                (own fence back) its direct slot is mapped at once (directSlot: IOMMU map, wire) off the latch's critical path, so
    //                pipeAhead's flip at the latch is the register write only. Method: UniXNU GopFramebuffer 558108cd (3-stage); ours.
    //  icedisp_qorder LF-05 (= GN-09): the first build COUNTS inversions in the family's pending queue (read only): each swap's validation
    //                time is its submit order, the queue (+4040 next) should hold the same order. A "disp: [QO]" line every 10 s.
    //  icedisp_retfix LF-10: finishTransfer's refusal never leaves `transferred` stuck, also on the copy path (see finishTransfer).
    static unsigned ownWord() {static int64_t c=-1;return argOnce(c,"icefence_own",1);}
    static bool ownOn() {return ownWord()!=0;}
    static bool stageWord() {static int64_t c=-1;return argOnce(c,"icefps_stage",1)!=0;}
    static bool qoWord() {static int64_t c=-1;return argOnce(c,"icedisp_qorder",1)!=0;}
    static bool qoSort() {static int64_t c=-1;return argOnce(c,"icedisp_qorder",1)==2;}   // =2: also re-link an interior inversion (opt-in; default 1 counts)
    static bool retfixOn() {static int64_t c=-1;return argOnce(c,"icedisp_retfix",1)!=0;}
    // INST18WA D-RETIRE, icefb_retirefix=1 (code default 0): see finishTransfer. fixCount = failed retirements recovered, fixHead = of
    // those, the swap was still the queue's head (the two rules above need it not to be); fixLines bounds the log.
    static bool retirefixOn() {static int64_t c=-1;return argOnce(c,"icefb_retirefix",0)==1;}
    uint32_t fixCount,fixHead,fixLines;   // no initializers (see validatedAt)
    // INST21P3 P3-3, boot-arg icedmerge (code default 0, not built in; 1 counts and checks, changes no decision): the family's
    // completion is by request already (retireSwap -> activateOnlyPendingSwap(request) takes ONLY the head and only when the head
    // is that request; the hardware-cursor swap (curApply==2) retires itself through finishTransfer(request) while transferred is
    // set, so a frame behind it cannot be kicked or completed until it is done). First check of the plan, done here by reading:
    // a cursor swap that jumped to the head cannot complete a frame early, because completeCurrentSwap runs on the slot
    // activateOnlyPendingSwap filled with that very request. The merge (a ready swap behind a cursor-only swap goes in the same
    // kick pass) is kickSwapQueue's rekick loop. So the word counts and proves it, per boot: dmStat[0] merged = a cursor-only swap
    // retired with a validated swap already behind it (that one is taken by the same kick pass), [1] completed by its own ID,
    // [2] early return refused = a completion asked for a request that was not the head, refused, no other swap completed in its
    // place, [3] a cursor-only swap completed with the swap behind it NOT the one the loop takes next (never expected).
    // Method: yzddmr6 8521b56 / 98c9642 (a swap completes by its own swap ID, a late frame is refused not completed early).
    // No initializers (see validatedAt).
    static bool dmWord() {static int64_t c=-1;return argOnce(c,"icedmerge",0)==1;}
    uint32_t dmStat[4];
    uint32_t dmLines;
    void dmLine(const char *why) {
        if(dmLines++<6 || (dmStat[1]%2000)==0)
            IOLog("disp: icedmerge=1: %s: merged %u (a cursor-only swap retired with a ready swap behind it), completed by its own ID %u, "
                  "early return refused %u, odd %u\n",why,dmStat[0],dmStat[1],dmStat[2],dmStat[3]);
    }
    // retireSwap's own policy gate, so a refusal can be told from a failure: forced, or one of the two boot-args on
    static bool retireByPolicy(bool force) {
        static int64_t retireArg=-1,presentArg=-1;
        return force || argOnce(retireArg,"offline-legacy-retire",0)==1 || argOnce(presentArg,"offline-legacy-cpu-present",0)==1;
    }
    bool useOwnFence() const {return pipeOn() || p2On() || (!fake && ownOn());}
    const OriginalLegacySwapRequest *stagedFor;uint32_t stageStat[3];   // staged request; slots mapped ahead, already mapped, no slot (no initializers)
    const OriginalLegacySwapRequest *qoLast;                             // compared only, never read through
    uint32_t qoStat[4];uint64_t qoAt;uint32_t qoSwaps,qoRefused,qoHead;                                  // queue looks, pairs, inversions, longest queue (no initializers)
    uint64_t validatedAtOf(const OriginalLegacySwapRequest *request) const {
        for(unsigned i=0;i<8;++i)if(validated[i]==request)return validatedAt[i];
        return 0;
    }
    // S16-K1 LF-05 (second step, icedisp_qorder=2 only): re-link ONE interior inversion B,C -> C,B (B is not the head and not the swap the
    // pipeline watches or staged; A is B's predecessor, D may be null). The family's list is doubly linked through +4040 (next) and +4048
    // (previous, the node's base, the sentinel's at the head: pipeAhead reads it as self+8200); nothing is written unless EVERY link
    // around the pair agrees both ways (A->B->C->D and D->C->B->A), else the swap is refused and counted. Method: yzddmr6 PR #269
    // (IOMobileFramebufferLegacy::queue_move_entry_gated keeps the queue in swapID order; BSD-2-Clause-Patent, method only: ours is a
    // re-link of two nodes at the display driver, as the family's own code is not in this tree). A head inversion (a cursor swap inserted
    // at the head) is counted (qoHead), never moved: the head is the one the take-up is about to use.
    static const OriginalLegacySwapRequest *queuedBefore(const OriginalLegacySwapRequest *request) {
        const OriginalLegacySwapRequest *p=nullptr;
        if(request)memcpy(&p,reinterpret_cast<const unsigned char *>(request)+4048,sizeof(p));
        return p;
    }
    static void setLinks(const OriginalLegacySwapRequest *node,const void *next,const void *prev) {
        auto b=const_cast<unsigned char *>(reinterpret_cast<const unsigned char *>(node));
        if(next)memcpy(b+4040,&next,sizeof(next));
        if(prev)memcpy(b+4048,&prev,sizeof(prev));
    }
    void qoRelink(const OriginalLegacySwapRequest *a,const OriginalLegacySwapRequest *b) {
        const OriginalLegacySwapRequest *c=queuedBehind(b),*d=c?queuedBehind(c):nullptr;
        if(!a || !b || !c || b==watchFor || b==stagedFor || c==watchFor || c==stagedFor || b==latchRequest || c==latchRequest || b==pipeOrphan || c==pipeOrphan ||
           queuedBehind(a)!=b || queuedBefore(b)!=a || queuedBefore(c)!=b || (d && queuedBefore(d)!=c)) {qoRefused++;return;}
        // A->C->B->D and D->B->C->A
        auto sw=[&](const OriginalLegacySwapRequest *n,const void *nx,const void *pv){
            auto bytes=const_cast<unsigned char *>(reinterpret_cast<const unsigned char *>(n));memcpy(bytes+4040,&nx,sizeof(nx));memcpy(bytes+4048,&pv,sizeof(pv));};
        const void *va=a,*vb=b,*vc=c,*vd=d;
        memcpy(const_cast<unsigned char *>(reinterpret_cast<const unsigned char *>(a))+4040,&vc,sizeof(vc));
        sw(c,vb,va);sw(b,vd,vc);
        if(d)memcpy(const_cast<unsigned char *>(reinterpret_cast<const unsigned char *>(d))+4048,&vb,sizeof(vb));
        qoSwaps++;
        if(qoSwaps<=4)IOLog("disp: [QO] icedisp_qorder=2: an interior inversion re-linked (%u so far, refused %u)\n",qoSwaps,qoRefused);
    }
    // LF-05, read only: the pending queue from HEAD (at most 8 swaps) in validation order?
    void qoLook(const OriginalLegacySwapRequest *head) {
        if(fake || !qoWord() || !head || head==qoLast)return;   // once per head (a head is kicked many times)
        qoLast=head;
        const OriginalLegacySwapRequest *r=head;uint64_t last=0;unsigned n=0;
        qoStat[0]++;
        const OriginalLegacySwapRequest *prevNode=nullptr,*prev2=nullptr;
        while(r && n<8) {
            const uint64_t at=validatedAtOf(r);
            if(at) {
                if(last && at<last) {
                    qoStat[2]++;
                    if(n==1)qoHead++;                                                    // the head ran ahead of the swap behind it: counted, not moved
                    else if(qoSort() && prev2 && prevNode && validatedAtOf(prevNode)==last) {qoRelink(prev2,prevNode);break;}   // B=prevNode (not the head), C=r: C was validated first
                }
                if(n)qoStat[1]++;
                last=at;
            }
            prev2=prevNode;prevNode=r;r=queuedBehind(r);n++;
        }
        if(n>qoStat[3])qoStat[3]=n;
        const uint64_t now=mach_absolute_time();
        uint64_t ns=0;
        if(!qoAt){qoAt=now;return;}
        absolutetime_to_nanoseconds(now-qoAt,&ns);
        if(ns<10000000000ull)return;
        qoAt=now;
        IOLog("disp: [QO] 10 s: queue looked at %u, adjacent pairs %u, out of submit order %u (head ahead of its successor %u), longest %u, re-linked %u refused %u (icedisp_qorder=1 counts, =2 also re-links an interior pair; =0 off)\n",
              qoStat[0],qoStat[1],qoStat[2],qoHead,qoStat[3],qoSwaps,qoRefused);
        qoStat[0]=qoStat[1]=qoStat[2]=qoStat[3]=0;qoHead=0;
    }
    static bool readFences(uint32_t *submitted,uint32_t *retired) {
        uint32_t detail[3]={0,0,4};
        if(&native_adreno_fences_detail)return native_adreno_fences_detail(submitted,retired,detail);
        return &native_adreno_fences && native_adreno_fences(submitted,retired);
    }
    void noteOwnFence(const OriginalLegacySwapRequest *request) {
        uint32_t submitted=0,retired=0;
        const bool known=readFences(&submitted,&retired);
        if(p2On()){p2Stat[0]++;if(known && int32_t(retired-submitted)>=0)p2Stat[1]++;}   // P2: swaps; the GPU already done
        for(unsigned i=0;i<8;++i)if(validated[i]==request){ownFence[i]=submitted;ownFenceOk[i]=known;return;}
    }
    bool ownFenceOf(const OriginalLegacySwapRequest *request,uint32_t *fence) const {
        for(unsigned i=0;i<8;++i)if(validated[i]==request && ownFenceOk[i]){*fence=ownFence[i];return true;}
        return false;
    }
    // The family's words of a request (26C5035r kernel request): +0x478 the layer mask (kRequestMasks), +0x47c the next word
    // (validateSwap's "disabled" mask; piano: the family's fence-ready mask, set by swap_apply_fences / swap_signal), drops +0x48c.
    static uint64_t familyWords(const OriginalLegacySwapRequest *request,uint64_t *drops) {
        uint32_t w[2]={},d=0;auto bytes=reinterpret_cast<const unsigned char *>(request);
        memcpy(w,bytes+kRequestMasks,sizeof(w));memcpy(&d,bytes+kRequestDropReasons,sizeof(d));
        *drops=d;return uint64_t(w[0])|uint64_t(w[1])<<32;
    }
    void markWords(unsigned what,const OriginalLegacySwapRequest *request) {
        uint64_t drops=0;const uint64_t words=familyWords(request,&drops);hakios_ft_mark(what,request,words,drops);
    }
    // The swap right behind REQUEST in the family's pending queue (a request's next at +4040, as activateOnlyPendingSwap reads it)
    static const OriginalLegacySwapRequest *queuedBehind(const OriginalLegacySwapRequest *request) {
        const OriginalLegacySwapRequest *next=nullptr;
        if(request)memcpy(&next,reinterpret_cast<const unsigned char *>(request)+4040,sizeof(next));
        return next;
    }
    // 1: NEXT may be flipped now (its surface, memory and stride out); else why not: 2 not validated / path off, 3 layers / drops,
    // 4 the family's ready bit clear, 6 not the direct path's kind of surface, 5 its own fence not back (or not known).
    unsigned pipeAdmit(const OriginalLegacySwapRequest *next,OSObject **surfaceOut,IOMemoryDescriptor **memoryOut,uint64_t *strideOut) {
        if(!next || !isValidated(next) || !directOn || gpuBypass || !bootMapping)return 2;
        uint64_t drops=0;const uint64_t words=familyWords(next,&drops);
        if(uint32_t(words)!=1 || (drops&~8ull))return 3;
        if(!((words>>32)&1))return 4;
        OSObject *surfaces[4]={};memcpy(surfaces,reinterpret_cast<const unsigned char *>(next)+kRequestSurfaces,sizeof(surfaces));
        OSObject *surface=surfaces[0];
        if(!surface || surfaces[1] || surfaces[2] || surfaces[3] || !surface->metaCast("IOSurface"))return 6;
        IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);
        uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
        const uint64_t stride=native_legacy_surface_stride(surface);
        PE_Video video={};
        // kickOnce's direct-path conditions, for an unscaled 8-bit surface
        if(scaledSize(next,nullptr,nullptr) || !memory || !memory->metaCast("IOMemoryDescriptor") ||
           !native_legacy_surface_bounds(width,height,stride,native_legacy_surface_allocation(surface),memory->getLength()) ||
           native_legacy_surface_width(surface)<width || native_legacy_surface_height(surface)<height ||
           !nativeBgra(native_legacy_surface_format(surface),native_legacy_surface_planes(surface)) || !directStrideFits(stride) ||
           PE_current_console(&video) || video.v_baseAddr!=bootMapping->getPhysicalAddress() || video.v_width!=width ||
           video.v_height!=height || video.v_depth!=32 || video.v_rotate)return 6;
        uint32_t own=0,submitted=0,retired=0;
        if(!ownFenceOf(next,&own) || !readFences(&submitted,&retired) || int32_t(retired-own)<0)return 5;
        *surfaceOut=surface;*memoryOut=memory;*strideOut=stride;
        return 1;
    }
    // While latchRequest waits for its latch (latchTick's poll / the vblank's work): the swap behind it, read only, counted once
    // when it could go
    void pipeWatch() {
        const OriginalLegacySwapRequest *next=queuedBehind(latchRequest);
        if(!next || next==watchFor || pendingSwapRequest()!=latchRequest)return;
        OSObject *surface=nullptr;IOMemoryDescriptor *memory=nullptr;uint64_t stride=0;
        if(pipeAdmit(next,&surface,&memory,&stride)==1) {
            watchFor=next;if(ftOn)hakios_ft_mark(8,next,0,0);
            // S16-K1 LF-02 icefps_stage: the admitted swap's direct slot is mapped now, while the one before waits for its latch
            // (directSlot never takes the shown or pending slot, and finds the slot again at pipeAhead's call)
            if(stageWord() && stagedFor!=next) {
                stagedFor=next;
                const int before=directSlotOf(surface,memory),slot=directSlot(surface,memory);
                if(slot<0)stageStat[2]++;else if(before>=0)stageStat[1]++;else stageStat[0]++;
                if(stageStat[0]+stageStat[1]+stageStat[2]<=4)
                    IOLog("disp: icefps_stage: the queued swap's slot %d staged at the latch wait (mapped ahead %u, already %u, none %u)\n",slot,stageStat[0],stageStat[1],stageStat[2]);
            }
        }
    }
    int directSlotOf(OSObject *surface,IOMemoryDescriptor *memory) const {   // S16-K1: read only
        for(unsigned k=0;k<kDirectSlots;++k)if(directSlots[k].surface==surface && directSlots[k].memory==memory)return int(k);
        return -1;
    }
    // At REQUEST's latch (latched; shownSlot is its slot, pendingSlot -1, latchRequest cleared, transferred still set): the swap
    // queued behind it flipped first (kickOnce's direct-path steps, the same order), then REQUEST retired. False: nothing done,
    // the caller retires REQUEST as before.
    bool pipeAhead(const OriginalLegacySwapRequest *request) {
        const OriginalLegacySwapRequest *next=queuedBehind(request);
        if(!next)return false;
        auto self=reinterpret_cast<const unsigned char *>(this);
        const void *current=nullptr,*previous=nullptr;
        memcpy(&current,self+kLegacyCurrentSwap,sizeof(current));
        memcpy(&previous,reinterpret_cast<const unsigned char *>(request)+4048,sizeof(previous));
        OSObject *surface=nullptr;IOMemoryDescriptor *memory=nullptr;uint64_t stride=0;
        // activateOnlyPendingSwap's own conditions for REQUEST, so the retirement below cannot be refused
        unsigned why=(current || pendingSwapRequest()!=request || previous!=self+8200)?2:pipeAdmit(next,&surface,&memory,&stride);
        int slot=-1;
        if(why==1 && (slot=directSlot(surface,memory))<0)why=7;
        if(why!=1){if(ftOn)hakios_ft_mark(6,next,why,0);return false;}
        hakios_ft_disp(2,next,0);   // FT1: taken up (at the latch before it)
        if(ftOn) {   // FPS1: the words at this take-up; the fence it went by (~0: back before the take-up, no wait, no fo)
            markWords(2,next);uint32_t own=0;if(ownFenceOf(next,&own))hakios_ft_mark(4,next,own,~0ull);
        }
        noteSurface(surface,memory);
        native_legacy_swap_stage(1);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        hakios_iceland_dpu_trace_samples(directSlots[slot].physical,directSlots[slot].sample,directSlots[slot].samples);   // perf1
        hakios_iceland_dpu_trace_next(traceId(next),directSlots[slot].physical);   // gains2: icedtr
        probeWimg(directSlots[slot].physical);     // CHK D1 (read only)
        orderClean(slot);                          // KIT3 G5: icevsync_order (nothing without the word)
        gl4Flip(next,slot);                        // GL4 (P2: also for icefps_pipe's flip at the latch)
        if(p2On())p2Flip(directSlots[slot].physical);   // P2: the per-surface table read (counted only)
        agx_ub0_flip(directSlots[slot].physical);  // P123-88-0
        scanNote(slot);                            // K19 icefb_latch: shown + this slot on the screen from here
#endif
        if(ftOn)markWords(3,next);
        const bool pllArmed=pllOn() && latchTimer;
        if(pllArmed){latchStart=mach_absolute_time();latchTimer->setTimeoutUS(pllLatchUs(true,latchStart));}   // S13-013: armed before the flush
        flip(directSlots[slot].iova,uint32_t(stride));
        if(!directOn){if(pllArmed)latchTimer->cancelTimeout();if(ftOn)hakios_ft_mark(6,next,7,0);return false;}   // the bank faulted (directFailed): today's way from here
        directBoot=false;
        native_legacy_direct[0]=native_legacy_direct[0]+1;countFormat(5);
        stat(9);note(4,slot,next);noteFlipDelay(next);
        hakios_ft_disp(3,next,0);   // FT1: flipped
        shadowValid=false;pendingSlot=slot;latchRequest=next;transferred=true;
        if(!pllArmed){latchStart=mach_absolute_time();latchTimer->setTimeoutUS(fastPoll()?200:500);}
        if(ftOn)hakios_ft_mark(6,next,1,0);
        // REQUEST retires as finishTransfer would; transferred stays set (NEXT is in flight), so a kick from the family's
        // completion returns at once, as it does behind any flip
        if(!retireSwap(request,true) && pipeLines++<8)IOLog("disp: icefps_pipe: a latched swap was not retired (the family's head moved)\n");
        if(pendingSwapRequest()!=next) {
            // the family's queue changed under the completion: NEXT is on its way to the screen but not the head; at its latch
            // it is let go without a retirement and the head kicked (latchTick)
            pipeOrphan=next;
            if(pipeLines++<8)IOLog("disp: icefps_pipe: the flipped swap is not the family's head after the retirement: let go at its latch\n");
        }
        return true;
    }
    unsigned pipeLines;                                   // the two lines above, at most 8 (no initializer)
    // start(): the word, once, and the probe told
    void pipeStart() {
        unsigned word=0;PE_parse_boot_argn("icefps_pipe",&word,sizeof(word));
        pipeMode=word==1?2:1;
        if(pipeMode==2)IOLog("disp: icefps_pipe=1: own GPU fence per swap, the next swap flipped at the latch when the family says it is ready\n");
        // S16-K1 (SURV14 LF): the words said once, so a line shows what ran
        IOLog("disp: S16-K1: icefence_own=%u icefps_stage=%u%s icedisp_qorder=%u (1 counts, 2 re-links) icedisp_retfix=%u icedisp_tpcal=%u\n",ownWord(),stageWord()?1:0,
              pipeMode==2?"":" (idle: needs icefps_pipe=1)",qoSort()?2:(qoWord()?1:0),retfixOn()?1:0,tpCalWord()?1:0);
        if(ftOn)hakios_ft_mark(7,this,pipeMode==2,0);
        IOLog("disp: icedmerge=%u (%s)\n",dmWord()?1:0,dmWord()?"counts cursor-only swaps merged into the kick pass, swaps completed by their own ID and early returns refused; changes no decision":"as before");
        IOLog("disp: icefb_retirefix=%u (%s)\n",retirefixOn()?1:0,retirefixOn()?"a failed retirement clears transferred and forgets the swap (D-RETIRE)":"as before");
    }
    // ---- P2 (01 Dec), boot-arg icep2=1 (default 0: p2Mode 1, and every use is behind p2On()) ----------------------------------
    // WS1: a frame is one serial chain -- ~2 ms of WindowServer CPU, then ~3.7 ms of its GPU work waited for INSIDE its commit
    // (the add-on's agx-present-sync=1: a render-server command buffer that writes a surface is complete when -commit returns),
    // then the swap, the flip at the next refresh; a frame is late when that chain passes the refresh. P2 moves the GPU wait
    // from WindowServer's thread to this display path:
    //  - each swap's own fence is taken at its validation (noteOwnFence, as icefps_pipe takes it): the last fence submitted when
    //    WindowServer's swap_submit came. The GPU runs one ring in order and writes its fence word in that order, so the word
    //    reaching it means every job submitted before the swap -- the frame's surface writes among them -- has finished. That
    //    needs the frame's GPU work in the kernel BEFORE its swap: the add-on's agx-present-sync=2 (kit2-p2 userland) keeps
    //    exactly that part of present-sync (the commit returns once its command buffer is in the GPU ring, not once it is
    //    complete); with agx-present-sync=1 (p2a) the whole wait stays in the commit and this fence is always back already;
    //  - the direct path's take-up (kickOnce -> gpuWrote) waits for that fence, not for the one at the take-up (FT1's c-fence
    //    covers work submitted after the swap, which this frame does not need), at most 50 ms as before (icegop_fencewait: 1 s);
    //  - that wait ends from the GPU's completion interrupt (hakios_iceland_gpu_fence_watch -> p2Cb -> p2Source on this work
    //    loop -> p2Irq -> fenceTick), the poll kept as a 500 us backstop (100 us when the interrupt is not there);
    //  - every 10 s with frames, one line (p2Line).
    // Nothing else moves: a buffer is still flipped only after its fence (never ahead of its GPU writes), and a swap is still
    // released at its own latch, as before (GL4: not earlier). Without the word: none of this runs.
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    unsigned p2Mode;                                      // 0 not read (start reads it), 1 off, 2 on (no initializers: see validatedAt)
    bool p2Wait,p2Said;                                   // the interrupt's watch is armed for the take-up in wait; said once
    IOInterruptEventSource *p2Source;
    // this window's counts: [0] swaps validated, [1] their fence already back at the validation (the GPU was done when the swap
    // came); take-ups: [2] fence back with no wait, [3] waited, [4..11] the waits by length (us < 100, 250, 500, 1000, 2000, 4000,
    // 8000, more), [12] cut at the 50 ms cap; [13] waits ended by the interrupt, [14] by the poll; [15] no own fence recorded (the
    // take-up's fence, as before), [16] work submitted after the swap not waited for; [17] the longest wait (us); flips whose
    // surface the per-surface table names [18], and of them with that fence not back at the flip [19] (a producer's write
    // still running: glitch evidence once producers feed the table)
    uint32_t p2Stat[20];
    // right before a direct flip of the surface whose first page is PA (read only)
    void p2Flip(uint64_t pa) {
        uint32_t fence=0,submitted=0,retired=0;
        if(!agx_surface_fence(pa,&fence))return;
        p2Stat[18]++;
        if(readFences(&submitted,&retired) && int32_t(retired-fence)<0)p2Stat[19]++;
    }
    uint64_t p2LineAt;
    bool p2On() const {return p2Mode==2;}
    // INST18W4 K19, icefb_latch (code default 1, =0 off): the scanout busy / released bridge. Sheng's way first: UniXNU
    // GopFramebuffer d564ac8a + 42386303 (BSD-2-Clause-Patent; NativeLegacyDisplay native_dpu_scanout_busy /
    // native_dpu_scanout_released, bridged to native_adreno_scanout_busy / _released): the DPU says which surface it scans and
    // wakes the GPU's waiting writers at each latch (after shownSlot=pendingSlot). Ours, no backend table: right before each
    // direct flip the shown slot and the slot about to be flipped are published by their first page (the P2 key), and again
    // whenever they change (the latch, the return to the panel memory, a fault, stop); agx_scanout_set wakes a writer whose
    // surface left. The GPU half (iceagx_scansync, K18) holds a manifest write to either until then. d564ac8a's LatchupBroken is
    // ours already (tpHold / tpEst take the 2-frame latch-up stamp at once, tpStat[2] / tpEstStat[2]); its relbuf notify is
    // PERF11A's; its board DPU backend and dual-ring fences are not taken (our DPU 13 is hakios_iceland_dpu.c's one panel path,
    // one GPU ring).
    static bool fbLatchOn() {
        static int64_t c=-1;const bool first=c<0;const bool on=argOnce(c,"icefb_latch",1)!=0;
        if(first)IOLog("disp: icefb_latch=%u: the on-screen direct slots are %s (iceagx_scansync's release bridge)\n",on?1u:0u,on?"published at each flip and latch":"not published");
        return on;
    }
    void scanNote(int flipping) {
        if(!fbLatchOn())return;
        const uint64_t shown=(directOn && !directBoot && shownSlot>=0 && shownSlot<int(kDirectSlots))?directSlots[shownSlot].physical:0;
        const uint64_t next=(directOn && flipping>=0 && flipping<int(kDirectSlots))?directSlots[flipping].physical:0;
        agx_scanout_set(shown,next);
    }
    // S10G-G (14 Dec 2026) irqdone, boot-arg iceagx_irqdone (built in =1; =0 off; 2..8 = the slice in ms): the flip of a direct-path frame is made from the
    // GPU's completion interrupt (the P2 arming above, for the fence this take-up waits for; icep2 and its own-fence change are NOT needed) and the
    // backstop is a slice timer (irqSlice us, default 2000 = S11-030's 2 ms slice; the panel's refresh is 8.33 ms, so 8 = HM-08's one-refresh
    // safety) instead of the 100/200 us poll. Models: UniXNU-pudding pandora_gpu_wait (2 ms slice, missed counter, 64 empty IRQs turn the IRQ off,
    // BSD-2-Clause-Patent) and UniXNU Adreno740 3a2d3ba hwRingDoneLockFree / GopFramebuffer 5ddf55a setTimeoutUS(8000) (MIT / BSD-2-Clause-Patent), credit;
    // our line is GIC SPI 300 and our completion event the CP timestamp pair (hakios_iceland_gpu.c). A wait whose slice runs out with the fence already
    // back counts as missed; 8 missed in a row (no interrupt delivered) end the interrupt wait for the boot, and the poll as before takes over; the gpu
    // side masks the line after 64 empty-status interrupts (then the arming is refused and the poll runs).
    // irqD: [0] waits armed on the interrupt, [1] arming refused (poll), [2] waits done, [3] ended by the interrupt, [4] by the slice with the fence
    // already back (missed), [5] longest wait us, [6] interrupt to work loop sum us, [7] same, longest us, [8] slice timer wakes, [9] consecutive missed
    unsigned irqSlice;                                    // 0 off, else the slice in us
    bool sliceCall;                                       // fenceTick is the slice timer's
    uint64_t irqAt,irqLineAt;
    uint32_t irqD[10];
    bool watchOn() const {return p2Mode==2 || irqSlice!=0;}
    void irqDone(uint64_t since,bool missed) {
        uint64_t ns=0;
        if(since){absolutetime_to_nanoseconds(mach_absolute_time()-since,&ns);const uint32_t us=ns/1000>0xffffffffull?0xffffffffu:uint32_t(ns/1000);if(us>irqD[5])irqD[5]=us;}
        irqD[2]++;
        if(missed) {
            irqD[4]++;irqD[9]++;
            if(irqD[9]>=8) {
                irqSlice=0;
                IOLog("disp: iceagx_irqdone: %u waits in a row ended by the slice with the fence already back: the interrupt wait is off, the poll as before\n",irqD[9]);
            }
        }
        irqLine();
    }
    void irqLine() {
        const uint64_t now=mach_absolute_time();
        uint64_t ns=0,up=0;
        if(!irqLineAt){irqLineAt=now;return;}
        absolutetime_to_nanoseconds(now-irqLineAt,&ns);
        if(ns<10000000000ull)return;
        absolutetime_to_nanoseconds(now,&up);
        irqLineAt=now;
        uint32_t irqs=0,masked=0,woken=0,polled=0,zmax=0,missed=0,eoff=0,sms=0;
        hakios_iceland_gpu_waitstat(&irqs,&masked,&woken,&polled);
        hakios_iceland_gpu_irqdone_stat(&zmax,&missed,&eoff,&sms);
        const uint32_t woke=irqD[3];
        // (short: the console cuts a kernel line at ~330 characters) waits armed on the interrupt / refused; done: by the interrupt / by the slice with
        // the fence back (missed); longest wait us; interrupt-to-loop mean / longest us; slice wakes; gpu: interrupts since boot, line masked, empty-status
        // limit, wait-side missed, masked by the empty rule
        IOLog("disp: [IRQD] %llu s: armed %u refused %u done %u irq %u missed %u max %u us; irq->loop %u/%u us; slices %u; gpu irqs %u masked %u zmax %u wmiss %u eoff %u slice %u us\n",
              up/1000000000ull,irqD[0],irqD[1],irqD[2],woke,irqD[4],irqD[5],woke?irqD[6]/woke:0,irqD[7],irqD[8],irqs,masked,zmax,missed,eoff,irqSlice);
        irqD[0]=irqD[1]=irqD[2]=irqD[3]=irqD[4]=irqD[5]=irqD[6]=irqD[7]=irqD[8]=0;   // (irqD[9], the streak, runs on)
    }
    static void p2Cb(void *ctx) {        // interrupt context (bsd/dev/hakios_iceland_gpu.c gpu_irq -> p2_check), once per arming
        NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(ctx);
        if(self){self->irqAt=mach_absolute_time();if(self->p2Source)self->p2Source->interruptOccurred(nullptr,nullptr,0);}
    }
    static void p2Fired(OSObject *owner,IOInterruptEventSource *,int) {static_cast<NativeLegacyDisplay *>(owner)->p2Irq();}
    void p2Irq() {
        if(!p2Wait || !fenceFor || !fenceTimer){p2Wait=false;return;}   // that wait already ended (the poll first): nothing
        p2Wait=false;p2Stat[13]++;
        if(irqSlice) {   // S10G-G irqdone: the interrupt's own latency to this work loop (log only), the missed streak ends
            uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time()-irqAt,&ns);
            const uint32_t us=ns/1000>0xffffffffull?0xffffffffu:uint32_t(ns/1000);
            irqD[3]++;irqD[6]+=us;if(us>irqD[7])irqD[7]=us;irqD[9]=0;
        }
        fenceTimer->cancelTimeout();    // (a callout already on its way is dropped by the timer's generation)
        fenceTick();
    }
    // the take-up in wait: the interrupt armed for TARGET. True: the fence came back meanwhile (the watch let go): go on now.
    bool p2Arm(uint32_t target) {
        p2Wait=p2Source && hakios_iceland_gpu_fence_watch(target);
        if(!p2Wait)return false;
        if(!p2Said){p2Said=true;IOLog("disp: icep2: the first fence wait armed on the GPU's completion interrupt (fence %u)\n",target);}
        uint32_t submitted=0,retired=0;
        if(!readFences(&submitted,&retired) || int32_t(retired-target)<0)return false;
        p2Wait=false;hakios_iceland_gpu_fence_unwatch();
        return true;
    }
    void p2Unwatch() {
        if(!p2Wait)return;
        p2Wait=false;hakios_iceland_gpu_fence_unwatch();p2Stat[14]++;
    }
    void p2Start() {
        unsigned word=0;PE_parse_boot_argn("icep2",&word,sizeof(word));
        p2Mode=word==1?2:1;
        {unsigned v=1;PE_parse_boot_argn("iceagx_irqdone",&v,sizeof v);irqSlice=v==0?0:(v>=100 && v<2000?v:(v<=2?2000:(v>8?8000:v*1000)));}   // S10G-G irqdone (built in =1); S16-K1 LF-06: 100..1999 = the slice in us (an A/B value; the default stays 2000 = LF gate "slice >= 2000 us": our IRQD says the interrupt reaches the loop in 2-10 us, so a shorter slice only adds wakes)
        if(!watchOn())return;
        IOWorkLoop *loop=getWorkLoop();
        if(loop && fenceTimer) {
            p2Source=IOInterruptEventSource::interruptEventSource(this,&NativeLegacyDisplay::p2Fired);
            if(p2Source && loop->addEventSource(p2Source)!=kIOReturnSuccess)OSSafeReleaseNULL(p2Source);
            if(p2Source)hakios_iceland_gpu_fence_watch_start(&NativeLegacyDisplay::p2Cb,this);
        }
        p2LineAt=mach_absolute_time();
        if(irqSlice && !p2Source) {irqSlice=0;IOLog("disp: iceagx_irqdone: no interrupt source: polled as before\n");}
        else if(irqSlice && !p2On()) {IOLog("disp: iceagx_irqdone=1: the direct path's fence wait ends at the GPU's completion interrupt, %u us slice timer as the backstop\n",irqSlice);return;}
        if(!p2On())return;
        IOLog("disp: icep2=1: the flip waits for its swap's own GPU fence (taken at the validation); %s\n",
              p2Source?"the wait ends at the GPU's completion interrupt, the poll every 500 us as the backstop":
              fenceTimer?"polled every 100 us (no interrupt source)":"no direct path: nothing to wait for");
    }
    void p2Stop() {
        if(p2Source) {
            hakios_iceland_gpu_fence_watch_start(nullptr,nullptr);
            if(IOWorkLoop *loop=getWorkLoop())loop->removeEventSource(p2Source);
            OSSafeReleaseNULL(p2Source);
        }
        p2Wait=false;
    }
    // a take-up's fence back: SINCE the wait's start (0: no wait)
    void p2Done(uint64_t since) {
        if(!since)p2Stat[2]++;
        else {
            uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time()-since,&ns);
            const uint32_t us=ns/1000>0xffffffffull?0xffffffffu:uint32_t(ns/1000);
            static const uint32_t under[7]={100,250,500,1000,2000,4000,8000};
            unsigned by=0;
            while(by<7 && us>=under[by])by++;
            p2Stat[3]++;p2Stat[4+by]++;
            if(us>p2Stat[17])p2Stat[17]=us;
        }
        p2Line();
    }
    void p2Line() {
        const uint64_t now=mach_absolute_time();
        uint64_t ns=0,up=0;absolutetime_to_nanoseconds(now-p2LineAt,&ns);
        if(ns<10000000000ull)return;
        absolutetime_to_nanoseconds(now,&up);
        p2LineAt=now;
        // (short: the tablet's console cuts a kernel line at ~330 characters) swaps / back at the swap; take-ups with no wait /
        // waited, the waits by us (<100,<250,<500,<1000,<2000,<4000,<8000,more) and the longest; cut at the cap; ended by the
        // interrupt / the poll; no own fence; later work not waited for
        IOLog("disp: icep2: %llu s: swaps %u back %u; nowait %u waited %u us %u,%u,%u,%u,%u,%u,%u,%u max %u; cut %u; irq %u poll %u; "
              "noown %u later %u; surf %u notback %u\n",up/1000000000ull,
              p2Stat[0],p2Stat[1],p2Stat[2],p2Stat[3],p2Stat[4],p2Stat[5],p2Stat[6],p2Stat[7],p2Stat[8],p2Stat[9],p2Stat[10],
              p2Stat[11],p2Stat[17],p2Stat[12],p2Stat[13],p2Stat[14],p2Stat[15],p2Stat[16],p2Stat[18],p2Stat[19]);
        memset(p2Stat,0,sizeof(p2Stat));
    }
#else
    bool p2Wait;
    unsigned irqSlice;
    bool sliceCall;
    uint32_t irqD[10];
    bool watchOn() const {return false;}
    void irqDone(uint64_t,bool) {}
    bool p2On() const {return false;}
    bool p2Arm(uint32_t) {return false;}
    void p2Unwatch() {}
    void p2Start() {}
    void p2Stop() {}
    void p2Done(uint64_t) {}
    void p2Line() {}
    void p2Flip(uint64_t) {}
    uint32_t p2Stat[20];
#endif
    // kit2 g-gpu D7: GopFramebuffer PR #10 (open, not in sheng's tree; BSD-2-Clause-Patent): the direct-scanout fence poll
    // 100 us (was 200) and the latch poll 200 us (was 500), less wake latency after the GPU's completion at 120 Hz.
    // icegop_poll=1 takes PR #10's values; default 0 = sheng's (the PR is not merged).
    static bool fastPoll() {static int on=-1;if(on<0){unsigned v=0;PE_parse_boot_argn("icegop_poll",&v,sizeof v);on=v==1;}return on==1;}
    // S13-013 display part (S11-011 / S11-050; S14 item 3, 14 Dec 2026), boot-arg icegop_pll (built in 1; icegop_pll=0 = the latch armed after
    // the flip and polled every 200 / 500 us, as before). Two changes in one word. (1) The latch timer is armed BEFORE the flip (the CTL_FLUSH
    // write is inside it) and latchStart is taken there: the flip's own register writes, the SMMU table read and the traces can take
    // some hundred us, which the old order added to the first poll's start. (2) A PLL-aware two-stage poll: stage one sleeps to
    // 300 us before the next edge of OUR vsync (vsyncNext / vsyncInterval, the lock tick's measured period, 8333.26 us), stage two
    // polls every 150 us; a flip placed far from the next edge no longer wakes the work loop every 200 us for 8 ms. Method:
    // yzddmr6/onepluspad-2pro-macos 14894a44 (GopFB 2-stage PLL-aware latch timer, BSD-2-Clause-Patent) and c01b760 (phase lock), their
    // ideas only; THEIR 300 us lead / 150 us poll are taken as the first values and written here with the measure that decides
    // them: the "disp: icegop_pll:" line (stage-one sleeps, polls per latch, latch delay after the predicted edge) at the 1st, 2nd,
    // 4th, 8th ... latch; the lead is OURS to retune from that line (A840 wake latency, iceidle late-wake data). No edge known (the tick
    // not running, vsyncNext older than 8 periods): the old 200 / 500 us poll. The latch itself, the 50 ms mark and the 1 s end are untouched.
    static bool pllOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icegop_pll",&v,sizeof v);on=v!=0;}return on==1;}
    uint32_t pllN[6];   // [0] latches, [1] stage-one sleeps, [2] polls, [3] sum of latch delay after the predicted edge (us), [4] edge unknown, [5] max delay us (no initializer)
    uint64_t pllEdge;   // the predicted edge of the armed latch (mach abs)
    uint32_t pllLatchUs(bool first,uint64_t now) {
        const uint32_t base=fastPoll()?200:500;
        if(!pllOn())return base;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(const uint32_t left=hakios_iceland_dpu_long_left()){pllEdge=0;return left>450?left-300:150;}   // P123-64 (icevrr): nothing latches before the long frame's end
#endif
        if(!first){pllN[2]++;return 150;}
        if(!vsyncNext || !vsyncInterval){pllN[4]++;pllEdge=0;return base;}
        uint64_t edge=vsyncNext;
        if(now>edge) {
            if(now-edge>vsyncInterval*8){pllN[4]++;pllEdge=0;return base;}
            edge+=((now-edge)/vsyncInterval+1)*vsyncInterval;
        }
        uint64_t ns=0;absolutetime_to_nanoseconds(edge-now,&ns);
        const uint32_t us=uint32_t(ns/1000);
        pllEdge=edge;
        if(us>450 && us<=20000){pllN[1]++;return us-300;}
        return 150;
    }
    void pllLatched() {
        if(!pllOn())return;
        const uint64_t now=mach_absolute_time();
        uint32_t late=0;
        if(pllEdge && now>pllEdge){uint64_t ns=0;absolutetime_to_nanoseconds(now-pllEdge,&ns);late=uint32_t(ns/1000);}
        pllN[3]+=late;if(late>pllN[5])pllN[5]=late;
        const uint32_t n=++pllN[0];
        if(n<=1024 && (n&(n-1))==0)
            IOLog("disp: icegop_pll: %u latches, %u stage-one sleeps, %u stage-two polls, edge unknown %u, mean latch delay after the predicted edge %u us (max %u us) (icegop_pll=0 off)\n",n,pllN[1],pllN[2],pllN[4],pllN[3]/n,pllN[5]);
        pllEdge=0;
    }
    // CHK D2: icegop_fencewait=1 (above); CHK D1: icefb_wcview=1, the CPU views of a surface leave its page attribute alone
    // (kIOMapDefaultCache, caihong's preserveCache) while the direct path is on, instead of mapping it copyback (default 0: as before)
    static bool fenceWait() {static int on=-1;if(on<0)on=hakios_chk_word("icegop_fencewait",0x10);return on==1;}
    static bool wcView() {static int on=-1;if(on<0)on=hakios_chk_word("icefb_wcview",0x4);return on==1;}
    IOOptionBits viewCache() const {return wcView() && directOn?kIOMapDefaultCache:kIOMapCopybackCache;}
    bool latchLate;               // CHK D2: this latch's 50 ms mark counted (no initializer: IOKit objects are allocated zeroed)
    static void fenceFired(OSObject *owner,IOTimerEventSource *) {
        NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(owner);
        self->sliceCall=self->p2Wait;   // S10G-G irqdone: this timer ran out with the interrupt's watch still armed (a slice, not a poll)
        if(self->sliceCall)self->irqD[8]++;
        self->fenceTick();
        self->sliceCall=false;
    }
    void fenceTick() {transferred=false;kickSwapQueue();}
    static void latchFired(OSObject *owner,IOTimerEventSource *) {static_cast<NativeLegacyDisplay *>(owner)->latchTick();}
    void latchTick() {
        if(!latchRequest)return;
        uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time()-latchStart,&ns);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(blankEnd){blankTick(uint32_t(ns/1000));return;}   // P123-T10a: the flip to the black panel memory
        // iceland w2-direct: the bank's FSR at every latch; a fault ends the direct path (the frame is let go, the copy follows)
        if(hakios_iceland_dpu_faulted()) {
            if(zcOn())zcNote(7);   // S12-007: let go with no latch (the bank faulted)
            directFailed(2);pendingSlot=-1;
            const OriginalLegacySwapRequest *request=latchRequest;latchRequest=nullptr;
            finishTransfer(request,true);return;
        }
#endif
        const bool latched=directLatched();
        if(latched)pllLatched();   // S13-013
        gpuTraceEvent(GpuTraceDisplayLatch,0,traceId(latchRequest),latched?0:1,ns,shownSlot,pendingSlot);
        if(!latched && ns<50000000ull){if(pipeOn())pipeWatch();latchTimer->setTimeoutUS(pllOn()?pllLatchUs(false,0):(fastPoll()?200:500));return;}   // FPS1: pipeWatch; S13-013 the stage-two poll
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // CHK D2, icegop_latch2=1: a late frame is never finished early (UniXNU-caihong 9977d5de package/PadDpuScanout.inc:846-868,
        // BSD-2-Clause-Patent): past 50 ms counted once ([3]) and polled every 16 ms, finished as before only at 1 s
        if(!latched && hakios_iceland_dpu_latch2_on() && ns<1000000000ull) {
            if(!latchLate){latchLate=true;native_legacy_direct[3]=native_legacy_direct[3]+1;}
            latchTimer->setTimeoutUS(16000);return;
        }
        if(!latchLate && ns>=50000000ull)native_legacy_direct[3]=native_legacy_direct[3]+1;
        if(!latched && latchLate && native_legacy_direct[3]<=8)IOLog("icegop: icegop_latch2=1: no latch in 1 s: the frame goes (%u late)\n",native_legacy_direct[3]);
        latchLate=false;
#else
        if(ns>=50000000ull)native_legacy_direct[3]=native_legacy_direct[3]+1;
#endif
        // S12-007 (icedisp_zc): a swap let go with no latch seen (the cap's end or the 1 s of icegop_latch2): the frame before it goes
        // back to the compositor while the pipes may still scan it - the tearing case. Counted, so the line says whether it ever happens.
        if(!latched && zcOn())zcNote(7);
        const uint32_t us=uint32_t(ns/1000);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        hakios_iceland_dpu_trace_latch(traceId(latchRequest),latched,us);     // gains2: icedtr
        gl4Latch(latched,us);                                                // GL4: the buffer it took off the screen, written?
        orderLatch(latched);                                                 // KIT3 G5: shown only when latched (counted)
#endif
        if(us>native_legacy_direct[4])native_legacy_direct[4]=us;
        native_legacy_direct[5]=native_legacy_direct[5]+us;
        shownSlot=pendingSlot;pendingSlot=-1;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        scanNote(-1);                                                        // K19 icefb_latch: the buffer before it is released
#endif
        stat(10);note(5,shownSlot,latchRequest);
        if(ftOn)hakios_ft_mark(5,latchRequest,latchIrq?vblAt:0,latchIrq?1:0);   // FPS1: the latch's interrupt and frame counter
        hakios_ft_disp(4,latchRequest,latched?1:0);   // FT1: latched
        hakios_tl_latch(latchRequest,(ftOn&&latchIrq)?vblAt:0,latched);   // FPAC icetouchlat
        const OriginalLegacySwapRequest *request=latchRequest;latchRequest=nullptr;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        gl4Release(latched?0:1);                                             // GL4: completed next (its own latch, or none seen)
#endif
        if(pipeOn()) {
            // FPS1: a swap flipped ahead that the family no longer has at its head is let go here (no retirement), the head kicked
            if(request==pipeOrphan){pipeOrphan=nullptr;removeValidated(request);transferred=false;kickSwapQueue();return;}
            if(latched && pipeAhead(request))return;    // the next swap flipped at this latch, then this one retired
        }
        finishTransfer(request,true);
    }
    // Back to the boot loader's memory (the blank frame and the copy are drawn there). STAYS (the blank frame): the slot is on the screen until this
    // flip has latched; blankTick lets go of it then.
    void directToBoot(bool stays=false) {
        if(!directOn || directBoot)return;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        hakios_iceland_dpu_trace_next(0,0);                                  // gains2: icedtr (the panel memory)
        if(hakios_iceland_dpu_fix())retiringSlot=shownSlot;                  // gains2: icedtr_fix=1
        flip(hakios_iceland_dpu_panel_iova(),directPanelStride);
        directBoot=true;
        if(!stays) {
            shownSlot=-1;
            scanNote(-1);                                                    // K19 icefb_latch: the panel memory, no slot
        }
#else
        flip(kBootIova,kBootStride);directBoot=true;shownSlot=-1;
#endif
        native_legacy_direct[8]=native_legacy_direct[8]+1;
    }
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // P123-T10a (23 Dec 2026): macOS shows an empty picture (kickOnce's blank frame; csleep1 has one at the display's sleep). Before, the pipes went to
    // the panel memory first and it was painted black after that, so the panel could show what still lay there, the boot loader's picture, until the
    // paint had covered it; and the swap ended without a look at the flip, so WindowServer (and a GPU writer that waits in agx_scanout_wait) had
    // the picture before it back while the pipes could still read it. Now: painted black, flipped, and the swap ends when the flip has latched.
    // The latch timer and the vblank come back for it (latchTick): nobody waits with the work loop or WindowServer's thread held. A flip latches at
    // the next refresh; the last look is made just before two are over (behind a long frame of icevrr's: two after its end). Without a latch by
    // then the swap ends as it did before, and a line says so. With the pipes on the panel memory already (the first picture of a start, after a
    // copy) there is nothing to flip and nothing to wait for. Black first is also the way of zhangxucheng018/UniXNU-iceland ed9dc17c91
    // package/dp/NativeLegacyDisplay.cpp (BSD-2-Clause-Patent; the order only); that port does not wait for the latch.
    static constexpr uint32_t kBlankLookUs=500;
    uint64_t blankEnd;                     // latchRequest is a blank frame: its swap ends at the first look after this time; 0: none (no initializers: see validatedAt)
    uint32_t blankN,blankMiss,blankMax;    // blank frames that waited, those of them with no latch, the longest wait (us)
    bool offHeld;                          // the display's off waits for that swap's end (doPowerStateChange)
    // The panel memory is black. True: the swap ends at the latch (blankTick); false: now.
    bool blankFlip(const OriginalLegacySwapRequest *request) {
        if(blankEnd && latchRequest==request)return true;       // (kicked again meanwhile: it is on its way)
        const bool wait=directOn && !directBoot && !latchRequest;       // (a flip still on its way here: the family gave its swap up)
        directToBoot(wait);
        if(!wait)return false;
        const uint64_t tick=absToUs(vsyncInterval/rateDiv);
        const uint32_t refresh=tick && tick<8333?uint32_t(tick):8333;     // the panel's 120 Hz, or a faster tick's
        uint64_t most=0;nanoseconds_to_absolutetime(uint64_t(hakios_iceland_dpu_long_left()+2*refresh-2*kBlankLookUs)*1000,&most);
        latchRequest=request;latchStart=mach_absolute_time();blankEnd=latchStart+most;
        latchTimer->setTimeoutUS(kBlankLookUs);
        return true;
    }
    void blankTick(uint32_t us) {                               // US since the flip
        if(hakios_iceland_dpu_faulted())directFailed(2);        // (the pipes were put on the panel memory: latched)
        const bool latched=directLatched();
        if(!latched && mach_absolute_time()<blankEnd){latchTimer->setTimeoutUS(kBlankLookUs);return;}
        const OriginalLegacySwapRequest *request=latchRequest;latchRequest=nullptr;blankEnd=0;
        shownSlot=-1;scanNote(-1);                              // K19 icefb_latch: the slot has left the screen
        hakios_iceland_dpu_trace_latch(0,latched,us);           // gains2: icedtr
        ++blankN;if(us>blankMax)blankMax=us;
        if(!latched){++blankMiss;if(zcOn())zcNote(7);}
        if(latched?!(blankN&(blankN-1)):blankMiss<=4)
            IOLog("disp: blank: %u empty pictures: black painted first, %s %u us after the flip, then the swap ended (longest %u us, no latch %u)\n",
                  blankN,latched?"the pipes there":"NO latch",us,blankMax,blankMiss);
        native_legacy_transfer_observed(kIOReturnSuccess,request,0);
        finishTransfer(request);
        if(offHeld)(void)doPowerStateChange();                  // (the family had given the swap up: no completion that asks)
    }
#else
    bool blankFlip(const OriginalLegacySwapRequest *) {directToBoot();return false;}
#endif
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // GL4 (01 Dec), the glitch row. The direct path completes a swap at its own latch (latchTick -> finishTransfer -> retireSwap
    // -> completeCurrentSwap) while the pipes fetch its buffer until the next swap latches. p3g (icedtr_scanw) found shown buffers
    // written while on the screen in 0.6-1 % of move frames; p5g's hold (completion moved to the next latch) did not lower that
    // (1.4-1.7 %) and cost 16 % fps. Two causes fit: (R) WindowServer redraws a buffer it got back (the writing GPU job was
    // submitted after the release), or (L) the buffer's own frame is still being drawn when it is shown (the writing job was
    // submitted before the release: the fence taken when the swap came in did not cover it, the frame's GPU work having reached
    // the kernel after its swap).
    // icegl4_log=1 (default 0; with icedtr=3's scan-write check): each buffer found written while on the screen gets one line
    // (the first 40): its swap, how and when it was released, the GPU's submitted / retired fences at its flip, latch, release
    // and at the check, and the verdict: every job that finished while it was shown was submitted before its release (L, not a
    // reuse), or jobs submitted after the release finished too (R possible). A summary every 10 s. Read only.
    struct Gl4Rec {uint64_t id,tK,tL,tR;uint32_t vUs,sK,rK,sL,rL,sR,sNext,rNext;int slot;uint8_t path;bool on,next;};
    Gl4Rec gl4Pend,gl4Shown;            // no initializers (see validatedAt)
    uint32_t gl4Stat[8];                // latched, writes, before the flip, L, R, no job, own latch, no latch
    uint64_t gl4LastLate,gl4LastEarly,gl4SumAt;
    unsigned gl4Bits;                   // 0 not read yet, else 0x100 | 1 log
    unsigned gl4Mode() {
        if(!gl4Bits) {
            unsigned lg=0;PE_parse_boot_argn("icegl4_log",&lg,sizeof lg);
            gl4Bits=0x100|(lg==1?1:0);
            if(gl4Bits&1)IOLog("gl4: icegl4_log=1: shown buffers' writes attributed\n");
        }
        return gl4Bits&3;
    }
    static void gl4Fences(uint32_t *s,uint32_t *r) {*s=0;*r=0;if(&native_adreno_fences)(void)native_adreno_fences(s,r);}
    void gl4Flip(const OriginalLegacySwapRequest *request,int slot) {
        if(!gl4Mode())return;
        uint32_t s=0,r=0;gl4Fences(&s,&r);
        if(gl4Shown.on){gl4Shown.sNext=s;gl4Shown.rNext=r;gl4Shown.next=true;}   // the shown buffer's check runs in this flip
        gl4Pend={};gl4Pend.id=traceId(request);gl4Pend.tK=mach_absolute_time();gl4Pend.vUs=uint32_t(sinceValidated(request));
        gl4Pend.sK=s;gl4Pend.rK=r;gl4Pend.slot=slot;gl4Pend.on=true;
    }
    void gl4Latch(bool latched,uint32_t) {
        if(!gl4Mode())return;
        const uint64_t now=mach_absolute_time();
        uint64_t late=0,early=0;hakios_iceland_dpu_scanw_totals(&late,&early);
        uint32_t s=0,r=0;gl4Fences(&s,&r);
        if((gl4Mode()&1) && late>gl4LastLate && gl4Shown.on)gl4Write(early>gl4LastEarly,s,r);
        gl4LastLate=late;gl4LastEarly=early;
        gl4Shown=gl4Pend;gl4Shown.on=gl4Pend.on && latched;gl4Shown.tL=now;gl4Shown.sL=s;gl4Shown.rL=r;
        gl4Pend.on=false;
        if(latched)gl4Stat[0]++;
        if(absToUs(now-gl4SumAt)<10000000ull)return;
        gl4SumAt=now;
        IOLog("gl4: %llu s: latched %u; written on the screen %u (seen before the next flip %u): writer before its release %u, "
              "after it (a reuse possible) %u, no GPU job %u; released at its own latch %u, with no latch %u\n",
              absToUs(now)/1000000ull,gl4Stat[0],gl4Stat[1],gl4Stat[2],gl4Stat[3],gl4Stat[4],gl4Stat[5],gl4Stat[6],gl4Stat[7]);
    }
    // the buffer gl4Shown named was written while on the screen. The GPU runs one ring in order, so the writer is a job retired
    // after rL (at its latch) or still running at the check: one submitted by sAt (the submitted fence at the check: right
    // before the next flip when the check saw it there, else at this latch). None submitted after its release (sR) means
    // WindowServer had not got the buffer back when the writer was queued: not a reuse.
    void gl4Write(bool beforeFlip,uint32_t s,uint32_t r) {
        const Gl4Rec &w=gl4Shown;
        const bool atFlip=beforeFlip && w.next;
        const uint32_t sAt=atFlip?w.sNext:s,rAt=atFlip?w.rNext:r;
        unsigned k;const char *verdict;
        if(int32_t(sAt-w.rL)<=0){k=2;verdict="no GPU job ran while it was shown";}
        else if(!w.tR || int32_t(sAt-w.sR)<=0){k=0;verdict="no job submitted after its release had run: not a reuse (late GPU work)";}
        else {k=1;verdict="jobs submitted after its release ran too: a reuse is possible";}
        gl4Stat[1]++;if(beforeFlip)gl4Stat[2]++;gl4Stat[3+k]++;
        if(gl4Stat[1]>40)return;
        IOLog("gl4: write %u: swap %llu slot %d: validated->flip %u us, flip->latch %llu us; released %s %lld us after its latch; "
              "GPU s/r at the flip %u/%u, at the latch %u/%u, at the release s %u, at the check %u/%u (%s): %s\n",gl4Stat[1],w.id,w.slot,
              w.vUs,absToUs(w.tL-w.tK),!w.tR?"(not)":w.path==0?"at its own latch,":"with no latch seen,",
              w.tR?(long long)absToUs(w.tR-w.tL):0ll,w.sK,w.rK,w.sL,w.rL,w.sR,sAt,rAt,beforeFlip?"before the next flip":"by the next latch",
              verdict);
    }
    void gl4Release(unsigned path) {
        if(!(gl4Mode()&1))return;
        uint32_t s=0,r=0;gl4Fences(&s,&r);
        gl4Shown.tR=mach_absolute_time();gl4Shown.sR=s;gl4Shown.path=uint8_t(path);
        gl4Stat[6+(path?1:0)]++;
    }
#endif
    bool vsyncWanted() const {
        const void *head=nullptr;memcpy(&head,reinterpret_cast<const unsigned char *>(this)+kLegacyVsyncClients,sizeof(head));return head;
    }
    // Selector 72's registration of a vsync client ends in kickSwapQueue (slot 290), which arms the tick; the tick stops by itself once
    // the last client is removed.
    void armVsync() {
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(!fake)hakios_iceland_dpu_awake();   // P123-64 (icevrr): every kick is the first sign of a picture: 120 Hz again before it is drawn
#endif
        if(!vsyncTimer || vsyncArmed || !(kVsyncFree || vsyncWanted()) || (fake && !fakePlugged))return;
        vsyncArmed=true;vsyncNext=mach_absolute_time()+vsyncInterval;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(lockMode) {
            // vsync-lock: a tick at once, so the first swap after an idle spell reports this refresh, not one from before it
            vsyncNext=mach_absolute_time();lockBusyAt=vsyncNext;lockSwaps=native_legacy_swapstat[0];
            if(lockStopped){lockStopped=false;lockCount(4);}
        }
#endif
        wakeTick(vsyncNext);native_legacy_vsync_observed(0,vsyncHz);
    }
    static void vsyncFired(OSObject *owner,IOTimerEventSource *) {static_cast<NativeLegacyDisplay *>(owner)->vsyncTick();}
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // CH2 item 1: the next tick at `at` -- with icedpu_vblirq=2 at the vblank after it (the interrupt armed, the timer 50 ms
    // later as the backup), else the timer as before
    void wakeTick(uint64_t at) {
        vsyncArmed=true;
        // P123-64 (icevrr): in a long frame the next vblank is up to 33 ms away: the timer, so the first picture after a rest is drawn at once
        if(vblMode==2 && !hakios_iceland_dpu_long_left() && hakios_iceland_dpu_vblirq_arm()) {
            uint64_t backup=0;nanoseconds_to_absolutetime(50000000ull,&backup);
            vsyncTimer->wakeAtTime(at+backup);return;
        }
        vsyncTimer->wakeAtTime(at);
    }
    static void vblCb(void *ctx) {      // interrupt context (hakios_iceland_dpu.c vb_irq)
        NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(ctx);
        if(self && self->ftOn)self->vblAt=mach_absolute_time();   // FPS1 probe: the interrupt's time (one store, iceft=1 only)
        if(self && self->tvOn){self->tvAt=mach_absolute_time();__atomic_add_fetch(&self->tvSeq,1,__ATOMIC_RELEASE);}   // P3-2 icetp_vbl: edge time, then its sequence number
        if(self && self->vblSource)self->vblSource->interruptOccurred(nullptr,nullptr,0);
    }
    static void vblFired(OSObject *owner,IOInterruptEventSource *,int) {static_cast<NativeLegacyDisplay *>(owner)->vblWork();}
    // The work loop, after an armed vblank (or the fallback's wake): the direct path's latch is checked at the edge it latches
    // on; the tick runs unless this edge is before the refresh the tick wants (vsync=60: every second one), then the next edge.
    void vblWork() {
        if(tvOn)tvConsume();                // P3-2 icetp_vbl: this edge into the estimator
        if(!vsyncTimer || !vsyncArmed)return;
        if(latchRequest) {
            // FPS1 probe: this work is the vblank interrupt's when its time is fresh (not the fallback's wake)
            uint64_t fresh=0;if(ftOn)nanoseconds_to_absolutetime(4000000ull,&fresh);
            latchIrq=ftOn && vblAt && mach_absolute_time()-vblAt<fresh;
            latchTick();latchIrq=false;
        }
        if(!hakios_iceland_dpu_vblirq_arm()){vsyncTimer->wakeAtTime(vsyncNext);return;}   // fell back: the timer alone
        if(mach_absolute_time()+(vsyncInterval>>2)<vsyncNext)return;                       // armed again for the next edge
        vsyncTimer->cancelTimeout();
        vblTick=true;vsyncTick();vblTick=false;
    }
    void startVbl(IOWorkLoop *loop) {
        unsigned want=0,tvWord=0;PE_parse_boot_argn("icedpu_vblirq",&want,sizeof want);PE_parse_boot_argn("icetp_vbl",&tvWord,sizeof tvWord);
        tvOn=false;
        if(!want) {
            IOLog("disp: icetp_vbl=%u: %s\n",tvWord==1?1u:0u,tvWord==1?"NOT active: icedpu_vblirq is not set (the vblank interrupt is off); completions feed the estimator":"swap completions feed the icetp estimator");
            return;
        }
        if(want==2) {
            vblSource=IOInterruptEventSource::interruptEventSource(this,&NativeLegacyDisplay::vblFired);
            if(vblSource && loop->addEventSource(vblSource)!=kIOReturnSuccess)OSSafeReleaseNULL(vblSource);
        }
        vblMode=hakios_iceland_dpu_vblirq_start(vblSource?&NativeLegacyDisplay::vblCb:nullptr,this);
        if(vblMode!=2 && vblSource){loop->removeEventSource(vblSource);OSSafeReleaseNULL(vblSource);}
        tvOn=tvWord==1 && vblMode==2;
        IOLog("disp: icetp_vbl=%u: %s\n",tvWord==1?1u:0u,tvOn?"the hardware vblank edges (vblCb) feed the icetp period / phase estimator; completions feed it only with no edge for 30 refreshes":
              tvWord==1?"NOT active: the vblank interrupt does not run in mode 2 (icedpu_vblirq=2 needed); completions feed the estimator":"swap completions feed the icetp estimator");
    }
    void stopVbl() {
        if(vblMode)hakios_iceland_dpu_vblirq_off(false);
        vblMode=0;
        if(vblSource){if(IOWorkLoop *loop=getWorkLoop())loop->removeEventSource(vblSource);OSSafeReleaseNULL(vblSource);}
    }
#else
    void wakeTick(uint64_t at) {vsyncArmed=true;vsyncTimer->wakeAtTime(at);}
#endif
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    static void lockCount(unsigned index,uint64_t by=1) {native_legacy_lock[index]=native_legacy_lock[index]+by;}
    static uint64_t absToUs(uint64_t t) {uint64_t ns=0;absolutetime_to_nanoseconds(t,&ns);return ns/1000;}
    // DISP3 kit 5 (8 Dec), boot-arg icedpo_vsync=1 (built in; =0 on a line: DP-out's free 60 Hz tick, as before): DP-out's tick
    // follows the monitor. SURV8 MIRROR-EXTENDED.md 2 cause 7: the fake display ticked at 60 Hz whatever the sink's mode (59.94 /
    // 50 / 75 / 30), so swaps drifted against INTF_0's refresh (periodic judder; with kit 3 a flip then waits for a latch half a
    // frame later). Each tick reads INTF_0's frame counter and line counter (hakios_iceland_dpout_refresh: no interrupt on this
    // path, TOP bit 25's SPI is the panel's): the swap info's vblank time is the monitor's real refresh start, the interval its
    // real period, the next tick kLockLeadUs after the next refresh. Not scanning (unplugged, the dry run): the 60 Hz timer as
    // before. getRefreshAttributes reports the mode's rate. Method: sheng's timed present, GopFramebuffer d0848aa (UniXNU, its
    // latch-up hunks GPL-derived: the method only, nothing copied): the present placed by the measured vblank, as our panel's
    // vsync-lock=1 (lockTick) does from the panel's counters.
    static bool dpoVsyncOn() {static int on=-1;if(on<0){unsigned v=0;PE_parse_boot_argn("icedpo_vsync",&v,sizeof v);on=v==1;}return on==1;}
    uint32_t dpoTicks,dpoMhz;   // DISP3 kit 5: ticks placed by INTF_0; the link mode's refresh (mHz, dpoPrep). No initializers.
    bool dpoTick(uint64_t now) {
        if(fakeMode!=4 || !dpoVsyncOn())return false;
        uint32_t frame=0;uint64_t sinceNs=0,periodNs=0;
        if(!hakios_iceland_dpout_refresh(&frame,&sinceNs,&periodNs) || periodNs<4000000ull || periodNs>50000000ull)return false;
        uint64_t since=0,period=0,lead=0;
        nanoseconds_to_absolutetime(sinceNs,&since);nanoseconds_to_absolutetime(periodNs,&period);
        nanoseconds_to_absolutetime(kLockLeadUs*1000,&lead);
        const uint64_t start=now>since?now-since:now;
        vsyncInterval=period;
        vsyncNext=start+period+lead;
        while(vsyncNext<=now+(period>>2))vsyncNext+=period;
        const uint64_t cont=mach_continuous_time(),abs=mach_absolute_time();
        vsyncStamp=start+(cont-abs);
        if(vsyncWanted())native_legacy_vsync_notify(this,start,vsyncStamp,period);
        native_legacy_vsync_observed(1,vsyncHz);
        dpoTicks++;
        wakeTick(vsyncNext);
        return true;
    }
    // vsync-lock=1's tick (the work loop): stop when idle, else the panel's refresh as the swap info's time and the next tick's place.
    void lockTick(uint64_t now) {
        const uint32_t swaps=native_legacy_swapstat[0];
        if(swaps!=lockSwaps){lockSwaps=swaps;lockBusyAt=now;}
        else {
            if(!lockIdle)nanoseconds_to_absolutetime(100000000ull,&lockIdle);
            const bool fast=vbIdleOn() && lockPeriodQ16;   // INST17R5 D2: calibrated: 100 ms, else the second
            if(now-lockBusyAt>(fast?lockIdle:lockSecond)) {
                if(fast && !vbIdleSaid){vbIdleSaid=true;IOLog("disp: icedisp_vbidle: the tick stops 100 ms after the last swap (the panel's period %llu ns is measured)\n",
                                                              native_legacy_lock[5]);}
                lockStopped=true;lockCount(3);native_legacy_vsync_observed(2,vsyncHz);return;
            }
        }
        uint64_t interval=vsyncInterval,start=0;      // start: when the panel's current refresh began (absolute time), 0 not known
        uint32_t frame=0,sinceQ16=~0u;uint64_t sinceNs=~0ull,since=~0ull;
        const bool hw=lockHw && hakios_iceland_dpu_refresh(&frame,&sinceNs,&sinceQ16);
        if(hw) {
            // the time since the refresh began: the tear check's own (command mode), or the scanned fraction of the measured
            // period (video mode: known once the period is)
            if(lockPhase) {
                if(sinceNs!=~0ull)nanoseconds_to_absolutetime(sinceNs,&since);
                else if(sinceQ16!=~0u && lockPeriodQ16)since=((lockPeriodQ16>>16)*sinceQ16)>>16;
                if(since!=~0ull && since<now)start=now-since;
            }
            // The period: over every frame since the first tick (refresh starts where the phase is known, else tick times)
            const uint64_t at=start?start:now;
            // P123-64 (icevrr): the counter takes a long frame for one: the average starts anew once the panel is back at the plain 120 Hz
            const uint32_t epoch=hakios_iceland_dpu_rate_epoch();
            if(epoch!=lockEpoch || (epoch&1)){lockEpoch=epoch;lockT0=0;}
            // P123-65 (icepanel_hz=144): 120 Hz for a monitor, or back: the new length at once, measured again over the next second
            const uint32_t frameNs=hakios_iceland_dpu_frame_ns();
            if(lockFrameNs!=frameNs) {
                if(lockFrameNs && lockPeriodQ16){uint64_t t=0;nanoseconds_to_absolutetime(uint64_t(frameNs)*1000,&t);lockPeriodQ16=(t<<16)/1000;}
                lockFrameNs=frameNs;
            }
            if(!lockT0){lockT0=at;lockF0=frame;}
            else if(frame-lockF0>=64 && at-lockT0>=lockSecond) {
                lockPeriodQ16=((at-lockT0)<<16)/(frame-lockF0);
                uint64_t ps=0;absolutetime_to_nanoseconds((lockPeriodQ16*1000)>>16,&ps);native_legacy_lock[5]=ps;
            }
            if(lockPeriodQ16) {
                const uint64_t period=lockPeriodQ16>>16;
                unsigned k=unsigned((lockNominal+period/2)/period);
                lockK=k?k:1;native_legacy_lock[6]=lockK;
                interval=(lockPeriodQ16*lockK)>>16;
            }
        }
        if(start) {
            // How far this refresh's start sits from the grid of the earlier ones: large errors mean the read pointer is not
            // the panel's refresh; after 256 ticks with a mean error over a quarter period, the phase is dropped (period only).
            if(lockPeriodQ16 && lockLastStart && start>lockLastStart && start-lockLastStart<lockSecond) {
                const uint64_t diff=start-lockLastStart,n=((diff<<16)+lockPeriodQ16/2)/lockPeriodQ16,grid=(n*lockPeriodQ16)>>16;
                const uint64_t errUs=absToUs(diff>grid?diff-grid:grid-diff);
                lockErrUs+=errUs;lockErrN++;lockCount(7,errUs);lockCount(8);
                if(lockErrN>=256) {
                    if(lockErrUs/lockErrN>absToUs(lockPeriodQ16>>16)/4) {
                        lockPhase=false;native_legacy_lock[11]=1;
                        IOLog("disp: refresh lock: the read pointer's phase is off the panel's grid (%llu us mean): the period only\n",
                              lockErrUs/lockErrN);
                    }
                    lockErrUs=0;lockErrN=0;
                }
            }
            lockLastStart=start;
            lockCount(0);lockCount(9,absToUs(now-start));
            uint64_t lead=0;nanoseconds_to_absolutetime(kLockLeadUs*1000,&lead);
            vsyncNext=start+interval+lead;
            if(vsyncNext<=now){lockCount(10);native_legacy_vsync_observed(3,vsyncHz);}
            // (a tick that read the end of the refresh before: the next one at least a quarter interval away, never twice in one)
            while(vsyncNext<=now+(interval>>2))vsyncNext+=interval;
        } else {
            lockCount(hw?1:2);
            vsyncNext+=interval;
            if(vsyncNext<=now){vsyncNext=now+interval;lockCount(10);native_legacy_vsync_observed(3,vsyncHz);}
        }
        const uint64_t cont=mach_continuous_time(),abs=mach_absolute_time();
        vsyncStamp=start?start+(cont-abs):cont;
        if(vsyncWanted()) {
            if(ftOn)hakios_ft_mark(9,nullptr,start,(vblTick && vblAt)?vblAt:0);   // S10G-K1 stut: the notification's send time, its reported refresh start, the interrupt's time
            native_legacy_vsync_notify(this,start?start:now,vsyncStamp,interval);
        }
        native_legacy_vsync_observed(1,vsyncHz);
        wakeTick(vsyncNext);
    }
#endif
    void vsyncTick() {
        vsyncArmed=false;
        if(!vsyncTimer)return;
        if(fake && !fakePlugged)return;   // iceland DP2: no tick while the fake display is unplugged (its plug arms it again)
        if(!kVsyncFree && !vsyncWanted()){native_legacy_vsync_observed(2,vsyncHz);return;}
        const uint64_t now=mach_absolute_time();
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        curWindow(now);                                          // S15 Y3: the cursor-motion row
        if(vblMode)hakios_iceland_dpu_vblirq_tick(vblTick);     // CH2 item 1: counted against the vblank
        if(fake && dpoTick(now))return;                          // DISP3 kit 5: DP-out's tick at the monitor's vblank
        if(lockMode){lockTick(now);return;}
        vsyncStamp=mach_continuous_time();
        if(vsyncWanted())
#endif
        native_legacy_vsync_notify(this,now,mach_continuous_time(),vsyncInterval);
        native_legacy_vsync_observed(1,vsyncHz);
        vsyncNext+=vsyncInterval;
        if(vsyncNext<=now){vsyncNext=now+vsyncInterval;native_legacy_vsync_observed(3,vsyncHz);}
        wakeTick(vsyncNext);
    }
    void startVsync() {
        unsigned hz=fake?60:native_legacy_refresh_hz();   // iceland DP2: the fake display's tick is its 60 Hz timing's
        if(!hz || hz>240 || !scans() || !bootMapping || vsyncTimer)return;
        IOWorkLoop *loop=getWorkLoop();
        if(!loop)return;
        IOTimerEventSource *timer=IOTimerEventSource::timerEventSource(this,&NativeLegacyDisplay::vsyncFired);
        if(!timer)return;
        if(loop->addEventSource(timer)!=kIOReturnSuccess){timer->release();return;}
        // iceland w6-disp2, icedisp_rates=1: a mode WindowServer chose before the tick existed (setDigitalOutMode then) is what
        // rateDiv already says; it is 1 without that boot-arg.
        // perf1, icedisp_pace=N: the divider from the start (no mode choice comes without icedisp_rates=1)
        if(!fake && !ratesOn() && rateDiv==1 && paceDiv()>1) {
            rateDiv=paceDiv();
            IOLog("disp: pace: icedisp_pace=%u: the refresh tick and the refresh attributes at %u Hz, every %u panel refreshes\n",
                  rateDiv,hz/rateDiv,rateDiv);
        }
        nanoseconds_to_absolutetime(1000000000ull*rateDiv/hz,&vsyncInterval);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        unsigned lock=0;PE_parse_boot_argn("vsync-lock",&lock,sizeof(lock));
        if(lock==1 && !fake) {
            lockMode=lock;nanoseconds_to_absolutetime(NSEC_PER_SEC,&lockSecond);lockNominal=vsyncInterval;
            lockHw=hakios_iceland_dpu_refresh_probe();lockPhase=lockHw;
            IOLog("disp: refresh lock: vsync=%u, the tick stops after 1 s without a swap; %s\n",hz,
                  lockHw?"its time and place from the panel's counters":"its own clock (no panel counters)");
        }
#endif
        vsyncHz=hz;vsyncTimer=timer;native_legacy_vsync_observed(4,hz);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(!fake)startVbl(loop);        // CH2 item 1 (nothing without icedpu_vblirq); the DPU's vblank is the panel's
#endif
        // A client may already have registered: arm under the gate, like the registration does.
        loop->runAction([](OSObject *owner,void *,void *,void *,void *)->IOReturn {
            static_cast<NativeLegacyDisplay *>(owner)->armVsync();return kIOReturnSuccess;
        },this);
    }
    void stopVsync() {
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        wakeBusy=false;   // icedisp_wake: stop() and free() both come through here; a fence left set would hold every later copy
#endif
        if(!vsyncTimer)return;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        stopVbl();
#endif
        vsyncTimer->cancelTimeout();
        if(IOWorkLoop *loop=getWorkLoop())loop->removeEventSource(vsyncTimer);
        OSSafeReleaseNULL(vsyncTimer);vsyncArmed=false;
    }
public:
    // Called by the GPU client's completion (any thread): the swap is finished on the framebuffer's work loop.
    void gpuComplete(int status) {
        struct Args {NativeLegacyDisplay *display;int status;} args={this,status};
        IOWorkLoop *loop=getWorkLoop();
        auto action=[](OSObject *,void *a0,void *,void *,void *)->IOReturn {
            Args *a=static_cast<Args *>(a0);a->display->finishGpuSwap(a->status);return kIOReturnSuccess;
        };
        if(loop)loop->runAction(action,this,&args);else finishGpuSwap(status);
    }
    void free() override {clearDirectDisplay(this);stopVsync();if(logicalPM){PMstop();logicalPM=false;}primary=false;OSSafeReleaseNULL(bootMapping);OSSafeReleaseNULL(dpoBack);IOMobileFramebufferLegacy::free();}
    void stop(IOService *provider) override {
        clearDirectDisplay(this);   // K2 E-7: no snapshot of a stopping display (taken before the slots are let go)
        stopVsync();
        transferred=false;for(unsigned i=0;i<8;++i){validated[i]=nullptr;scaledWidth[i]=0;scaledHeight[i]=0;bzero(letterRect[i],sizeof(letterRect[i]));}gpuRequest=nullptr;gpuRetired=false;
        directToBoot();latchRequest=nullptr;pendingSlot=-1;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        scanNote(-1);   // K19 icefb_latch
#endif
        for(auto &view:views)dropView(&view);
        forgetCopyFence();
        p2Stop();                   // P2: the GPU interrupt's callback cleared before its event source goes
        if(copyFenceTimer){if(IOWorkLoop *loop=getWorkLoop())loop->removeEventSource(copyFenceTimer);OSSafeReleaseNULL(copyFenceTimer);}
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // P123-88B: the surfaces in the windows stay held (the monitor may still read them: only monGone knows)
        monFor=monReq=nullptr;
        if(monPages){IOFreeData(monPages,8192*sizeof(uint64_t));monPages=nullptr;}
        if(monTimer){monTimer->cancelTimeout();if(IOWorkLoop *loop=getWorkLoop())loop->removeEventSource(monTimer);OSSafeReleaseNULL(monTimer);}
#endif
        if(fenceTimer){fenceTimer->cancelTimeout();if(IOWorkLoop *loop=getWorkLoop())loop->removeEventSource(fenceTimer);OSSafeReleaseNULL(fenceTimer);}
        if(latchTimer){latchTimer->cancelTimeout();if(IOWorkLoop *loop=getWorkLoop())loop->removeEventSource(latchTimer);OSSafeReleaseNULL(latchTimer);}
        directOn=false;
        if(logicalPM){PMstop();logicalPM=false;}
        primary=false;IOMobileFramebufferLegacy::stop(provider);OSSafeReleaseNULL(bootMapping);
    }
    // The panel is already lit by the firmware's GOP framebuffer, which is the one thing the original code's power-state word (the "powered" word
    // of the state pair) is meant to say; the platform subclass that normally writes it is not part of this
    // port, so without it the user client's wait (selector 6) answers kIOReturnBusy forever and the compositor never presents. This is the
    // original state setter (the virtual the original code calls with this same request shape) with only the powered word named.
    void announcePoweredByFirmware() {
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // iceland disp2: macOS 27.3's family starts a submitted swap only while the requested word of the pair is set as well; with
        // it clear, swap_submit answers success and drops the swap, so the compositor's frames never reach validateSwap. The render
        // server's own power request cannot set it here: the family refuses that request (unsupported) on a display without the
        // platform subclass's power support. Name both words: the firmware left the panel requested on and powered.
        OriginalLegacyStateRequest request={0,1,0,1,1,{}};
        // disp-sleep=1: only the system word, as a display with power support starts; the render server's own power request
        // (or its first swap) then turns the display on through doPowerStateChange, which sends it the notification.
        if(sleepEnabled() && !fake)request.skipPowered=1;   // iceland DP2: the fake display has no display sleep: powered as without it
#else
        OriginalLegacyStateRequest request={1,0,0,1,1,{}};
#endif
        applyStateRequest(&request,false);
    }
    bool start(IOService *provider) override {
        if(!startDisplay(provider))return false;
        publishOneLayer();
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // iceland DP2: the fake display takes its 60 Hz tick and its watch (the plug schedule, the report); none of the panel's
        // callouts (display sleep, the MDP clock, the direct path, the copy's GPU fence wait, the DPU probe)
        if(fake){startVsync();startCopyFence();monStart();startFakeWatch();return true;}   // icedpo_fence: the DP-out display's own GPU fence wait (startCopyFence refuses the others)
        startSleepTest();
        hakios_iceland_dpu_ssip();   // GAINS-LD D1: icedpu_ssip (default 0: returns at once)
        hakios_iceland_dpout_start();   // DP10: icedp_out's watch thread (default 0: returns at once)
#endif
        startVsync();startDirect();startCopyFence();
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(directOn && !fake && curWord() && hakios_iceland_dpu_cursor_arm()){curArmed=true;curPublish();}   // S12-006
#endif
        hakios_ft_start();          // FT1: iceft=1 (nothing without the word)
        ftOn=hakios_ft_on();        // FPS1: the anchors are asked for only with iceft=1
        pipeStart();                // FPS1: icefps_pipe (off without the word)
        p2Start();                  // P2: icep2 (off without the word)
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        probeDpu();
        hakios_iceland_slp0_snap_boot();   // SLP0: bind/init-end snapshot (log only; skips itself off the Pad panel)
#endif
        return true;
    }
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // iceland w3-power (disp-sleep=1). The family keeps two power states, the system's (setPowerState) and the render server's
    // (selector 12: request_power_change -> slot 345 -> the gated slot 469 -> the power event source -> applyStateRequest), and
    // calls this slot, do_power_state_change_gated (slot 419; the original returns 0 and does nothing), on every change of
    // either, on the work loop. As Apple's virtual-machine display does it (and lenzhang/UniXNU-xiaomipad8pro's NativeGopDisplay
    // after it, NativeGopDisplay.cpp:1275-1301, BSD-2-Clause-Patent; written here): the display is on while both are non-zero;
    // a change sets the powered word and goes to the render server as a power state notification. The panel itself keeps
    // scanning (no DSI command is sent); off turns the backlight off through icebl (when icebl>=2 found the ICs), on turns it
    // back on at the kept level. An off before the first on changes nothing: the firmware's picture stays lit during boot.
    static unsigned sleepMode() {unsigned on=0;PE_parse_boot_argn("disp-sleep",&on,sizeof(on));return on;}
    static bool sleepEnabled() {const unsigned on=sleepMode();return on==1 || on==2;}
    // icedisp_wake (default on, =0 off): mask the vblank IRQ while the display is off, and hold flips until the panel's wake commands end
    static bool wakeOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icedisp_wake",&v,sizeof v);on=v!=0;}return on==1;}
    bool displayOn,backlightDark;     // no initializers (see validatedAt): off until the first on, the backlight as the firmware left it
    bool wakeBusy;                    // no initializers (see validatedAt): icedisp_wake's wake fence is up
    uint32_t powerOns,powerOffs,powerCalls;
    thread_call_t backlightCall;
    // disp-sleep=2 (w3-power): the panel itself too, by 25hot1's DCS commands (bsd/dev/hakios_iceland_dsi.c; 25d2 passed on the
    // tablet, 1 Nov): off = the backlight off, then display-off 0x28 and sleep-in 0x10 on both links; on = sleep-out 0x11 and
    // display-on 0x29, then the backlight. As Linux's panel-novatek-nt36536 orders it (the backlight before the panel's off,
    // after its on).
    static void backlightAction(thread_call_param_t param0,thread_call_param_t on) {
        NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(param0);
        const bool panel=sleepMode()==2;
        if(on && panel)IOLog("disp-sleep: panel on: %d\n",hakios_iceland_dsi_panel(1));
        const int error=hakios_iceland_backlight_power(on?1:0);
        IOLog("disp-sleep: backlight %s: %d%s\n",on?"on":"off",error,error==ENODEV?" (no icebl>=2: the backlight stays as it is)":"");
        if(!on && panel)IOLog("disp-sleep: panel off: %d\n",hakios_iceland_dsi_panel(0));
        // icedisp_wake: the panel's wake commands are done (the backlight is on), so the fence ends on the work loop, where the held swap is kicked again; with no loop the same steps run directly, so nothing stays fenced
        if(on && panel && self && self->wakeBusy) {
            IOWorkLoop *loop=self->getWorkLoop();
            if(loop)loop->runAction([](OSObject *owner,void *,void *,void *,void *)->IOReturn {NativeLegacyDisplay *d=static_cast<NativeLegacyDisplay *>(owner);d->wakeBusy=false;hakios_iceland_dpu_vblirq_pause(false);d->transferred=false;d->kickSwapQueue();IOLog("disp-sleep: wake fence done: flips and the vblank IRQ resume\n");return kIOReturnSuccess;},self);
            else {self->wakeBusy=false;hakios_iceland_dpu_vblirq_pause(false);self->transferred=false;self->kickSwapQueue();}
        }
    }
    // The family's power words as they are now, one line (w3-power opus): the started byte, the system's and the render server's
    // words, the powered word, and the render server's last request with its pending flag (request_power_change's gated half
    // stores both, then signals the power event source, whose action applies the request and clears the flag: a flag still set
    // long after a request means the event source never ran).
    void sayPowerWords(const char *when) {
        auto self=reinterpret_cast<const unsigned char *>(this);
        uint32_t w[5]={};uint8_t started=0;
        memcpy(&started,self+kLegacyHardwareStarted,1);
        memcpy(&w[0],self+kLegacySystemPower,4);memcpy(&w[1],self+kLegacyApiPower,4);memcpy(&w[2],self+kLegacyHardwarePowered,4);
        memcpy(&w[3],self+kLegacyPowerRequest,4);memcpy(&w[4],self+kLegacyPowerRequestPending,4);
        IOLog("disp-sleep: words %s: started %u, system %u, render server %u, powered %u; last request %u, pending %u; display %s\n",
              when,started,w[0],w[1],w[2],w[3],w[4],displayOn?"on":"off");
    }
    IOReturn doPowerStateChange() override {
        if(!sleepEnabled() || !primary)return IOMobileFramebufferLegacy::doPowerStateChange();
        auto self=reinterpret_cast<unsigned char *>(this);
        uint32_t system=0,api=0;memcpy(&system,self+kLegacySystemPower,4);memcpy(&api,self+kLegacyApiPower,4);
        const bool on=system && api;
        // Every call is said (a change of either word; a handful a run), also those that leave the display as it is.
        if(powerCalls++<64)sayPowerWords("at a power state change");
        // P123-T10a: macOS asks for the off right behind its empty picture (75 us later in csleep1). That picture's swap still ends first, as before, then
        // the display goes off: the family asks again whenever a swap has ended with the off still to be done (swap_complete_gated), and blankTick
        // does when the family had given the swap up. On again before that: the display never went off, the render server gets its answer.
        if(offHeld && on)native_legacy_powerstate_notify(this,true,true);
        offHeld=!on && displayOn && blankEnd;
        if(offHeld)return kIOReturnSuccess;
        if(on==displayOn)return kIOReturnSuccess;
        displayOn=on;
        hakios_iceland_slp0_display(on?1:0);   // SLP0: off edge stamps the time; on after >=60 s off diffs (log only)
        gLegacyDark=!on;    // gains1 (P1)
        if(on)__atomic_fetch_add(&gLegacyWakes,1,__ATOMIC_RELEASE);   // S12-017: the touch thread looks at it
        const uint32_t powered=on;memcpy(self+kLegacyHardwarePowered,&powered,4);
        if(on)++powerOns;else ++powerOffs;
        IOLog("disp-sleep: display %s (system %u, render server %u; %u on, %u off; %u swaps so far)\n",on?"on":"off",system,api,
              powerOns,powerOffs,(unsigned)native_legacy_swapstat[0]);
        if(!on)wakeBusy=false;   // icedisp_wake: a wake overtaken by off again leaves no fence up
        if(wakeOn()&&!on)hakios_iceland_dpu_vblirq_pause(true);   // icedisp_wake: no vblank wakes while the display is dark
        // The backlight's I2C is driven by hand (milliseconds, a mutex): on a thread call, not under the display's gate.
        if(!backlightCall)backlightCall=thread_call_allocate(backlightAction,this);
        if(backlightCall && (!on || backlightDark)) {
            // icedisp_wake: only here does the panel's DCS wake run (the first on, the backlight as left, enters no thread call); set before entering it, or no fence would follow
            if(on&&wakeOn()&&sleepMode()==2){wakeBusy=true;IOLog("disp-sleep: wake fence on: flips held until the panel's wake commands end (icedisp_wake)\n");}
            backlightDark=!on;thread_call_enter1(backlightCall,(thread_call_param_t)(uintptr_t)(on?1:0));
        }
        native_legacy_powerstate_notify(this,true,on);
        if(on&&wakeOn()&&!wakeBusy)hakios_iceland_dpu_vblirq_pause(false);   // icedisp_wake: a fenced wake unmasks at backlightAction's end instead
        if(on&&!wakeBusy)kickSwapQueue();
        return kIOReturnSuccess;
    }
    // disp-sleep-test=S (needs disp-sleep=1; a test, QEMU and tablet): S s after the first accepted swap, the render server's power
    // state is set to off for 8 s and back on, the way its own request ends (applyStateRequest with the second word), and the
    // swaps accepted before, during and after are said. Lines "disp-sleep: test ...".
    void applyApiPower(uint32_t state) {
        IOWorkLoop *loop=getWorkLoop();
        if(!loop)return;
        loop->runAction([](OSObject *owner,void *a0,void *,void *,void *)->IOReturn {
            OriginalLegacyStateRequest request={1,0,0,uint32_t(uintptr_t(a0)),1,{}};
            static_cast<NativeLegacyDisplay *>(owner)->applyStateRequest(&request,false);return kIOReturnSuccess;
        },this,reinterpret_cast<void *>(uintptr_t(state)));
    }
    // The words, looked at once a second for the whole run and said when any changed (at most 200 lines): the render server's
    // own requests (selector 12: on at its start, off when powerd's display sleep comes, on at the next touch or key) show here
    // whether or not they reach doPowerStateChange.
    uint32_t watchedWords[6];
    unsigned watchLines;
    void watchPowerWords() {
        auto self=reinterpret_cast<const unsigned char *>(this);
        uint32_t w[6]={};
        memcpy(&w[0],self+kLegacyHardwareStarted,1);memcpy(&w[1],self+kLegacySystemPower,4);memcpy(&w[2],self+kLegacyApiPower,4);
        memcpy(&w[3],self+kLegacyHardwarePowered,4);memcpy(&w[4],self+kLegacyPowerRequest,4);memcpy(&w[5],self+kLegacyPowerRequestPending,4);
        if(memcmp(w,watchedWords,sizeof(w))==0 || watchLines>=200)return;
        memcpy(watchedWords,w,sizeof(w));++watchLines;
        sayPowerWords("changed");
    }
    // The render server's request is never applied here: the QEMU smoke 20261115-140709 (d4311b8) shows selector 12 at 317 s
    // leaving "last request 1, pending 1" for the rest of the run: the family's power event source (its action fffffe000ac25714
    // clears the flag and applies the request) never runs for this display. So the watch does the action's work: on the
    // family's command gate (+0x2108, the gate the gated request sleeps on), if the flag is still set, it clears it, applies the
    // request to the render server's word as the action does (applyStateRequest, the system word untouched; doPowerStateChange
    // follows), and wakes a request waiting for the flag. Lines "disp-sleep: request N applied by the watch".
    static constexpr unsigned kLegacyCommandGate=8456;
    uint32_t requestsServed;
    void servePendingRequest() {
        auto self=reinterpret_cast<unsigned char *>(this);
        uint32_t pending=0;memcpy(&pending,self+kLegacyPowerRequestPending,4);
        if(!pending)return;
        IOCommandGate *gate=OSDynamicCast(IOCommandGate,*reinterpret_cast<OSObject *const *>(self+kLegacyCommandGate));
        if(!gate){
            if(requestsServed++==0)IOLog("disp-sleep: a request is pending and the family has no command gate at +0x2108: not applied\n");
            return;
        }
        gate->runAction([](OSObject *,void *d,void *g,void *,void *)->IOReturn {      // (the gate's owner is the family's choice)
            auto display=static_cast<NativeLegacyDisplay *>(d);
            auto bytes=reinterpret_cast<unsigned char *>(display);
            uint32_t flag=0,state=0;memcpy(&flag,bytes+kLegacyPowerRequestPending,4);
            if(!flag)return kIOReturnSuccess;
            memcpy(&state,bytes+kLegacyPowerRequest,4);
            const uint32_t clear=0;memcpy(bytes+kLegacyPowerRequestPending,&clear,4);
            OriginalLegacyStateRequest request={1,0,0,state,1,{}};
            display->applyStateRequest(&request,false);
            static_cast<IOCommandGate *>(g)->commandWakeup(bytes+kLegacyPowerRequestPending,false);
            if(display->requestsServed++<100)IOLog("disp-sleep: request %u applied by the watch (the family's power event source did not run)\n",state);
            return kIOReturnSuccess;
        },this,gate);
    }
    // One look of the watch: the pending request served, the words said; how long until the next (200 ms while the display is
    // off, so a touch or key wakes it at once; 1 s otherwise).
    unsigned watchTick() {
        servePendingRequest();
        watchPowerWords();
        return displayOn?1000:200;
    }
    static void sleepTest(void *context,wait_result_t) {
        NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(context);
        unsigned after=0;PE_parse_boot_argn("disp-sleep-test",&after,sizeof(after));
        if(after>3600)after=0;
        // The test (disp-sleep-test=S): S s after the render server's first accepted swap. Without it the thread only watches.
        uint64_t testAt=0;
        for(;;) {
            const unsigned next=self->watchTick();
            if(after && !testAt && native_legacy_swapstat[0])clock_interval_to_deadline(after,NSEC_PER_SEC,&testAt);
            if(testAt && mach_absolute_time()>=testAt)break;
            IOSleep(next);
        }
        self->sayPowerWords("before the test");
        const unsigned before=native_legacy_swapstat[0];
        IOLog("disp-sleep: test: off now for 8 s (display %s, %u swaps accepted)\n",self->displayOn?"on":"off",before);
        self->applyApiPower(0);
        IOSleep(8000);
        const unsigned during=native_legacy_swapstat[0];
        self->applyApiPower(1);
        IOSleep(8000);
        IOLog("disp-sleep: test: over: display %s; swaps accepted %u before, %u while off, %u in the 8 s after\n",
              self->displayOn?"on":"off",before,during-before,(unsigned)native_legacy_swapstat[0]-during);
        for(;;) {               // then the words are watched for the rest of the run (the display is never released here)
            IOSleep(self->watchTick());
        }
    }
    void startSleepTest() {
        unsigned after=0;PE_parse_boot_argn("disp-sleep-test",&after,sizeof(after));
        if(!sleepEnabled()){if(after)IOLog("disp-sleep: disp-sleep-test needs disp-sleep=1\n");return;}
        IOLog("disp-sleep: on: the render server's power request (selector 12) is answered; off = backlight off (icebl>=2), the panel keeps scanning\n");
        if(!primary)return;
        retain();               // the watch (and the test, disp-sleep-test=S) runs for the whole boot
        thread_t thread=nullptr;
        if(kernel_thread_start(sleepTest,this,&thread)==KERN_SUCCESS)thread_deallocate(thread);
        else release();
    }
#endif
    // CoreAnimation reads how many layers the display scans out from IOMFBNumLayers (MaxNumLayers). Without the property it may hand a
    // full-screen layer (an app's Metal layer) to the display as a detached layer of its own, copied through the IOSurfaceAccelerator
    // scaler, which does not exist here (backboardd aborts: "Failed to create IOSurfaceAccelerator"). This display scans out one layer.
    void publishOneLayer() {
        OSDictionary *layers=OSDictionary::withCapacity(1);
        OSNumber *count=OSNumber::withNumber(1ULL,32);
        if(layers && count && layers->setObject("MaxNumLayers",count))setProperty("IOMFBNumLayers",layers);
        OSSafeReleaseNULL(count);OSSafeReleaseNULL(layers);
    }
    bool startDisplay(IOService *provider) {
        if(!IOMobileFramebufferLegacy::start(provider))return false;
        if(!native_legacy_ring) {
            const uint32_t cap=65536;
            volatile uint64_t (*memory)[2]=(volatile uint64_t (*)[2])IOMallocZero(sizeof(uint64_t)*2*cap);
            if(memory) {native_legacy_ring=memory;native_legacy_ring_cap=cap;}
        }
        if(scans() && bootMapping)announcePoweredByFirmware();
        unsigned enabled=0;PE_parse_boot_argn("offline-legacy-pm",&enabled,sizeof(enabled));
        if(!enabled)return true;
        unsigned phase=0;PE_parse_boot_argn("offline-legacy-phase",&phase,sizeof(phase));
        if(enabled!=1 || phase!=4 || !provider || !bootMapping || !scans()) {
            native_legacy_pm_observed(1,kIOReturnNotReady,0);IOMobileFramebufferLegacy::stop(provider);return false;
        }
        // Actual IOKit PM lifecycle for logical scanout scheduling only. GOP
        // provides no panel power switch: neither state advertises physical
        // power output, power control or a hardware power transition.
        static IOPMPowerState states[2]={};
        states[0].version=states[1].version=1;
        states[1].capabilityFlags=kIOPMDeviceUsable;
        PMinit();logicalPM=initialized;
        if(!logicalPM){native_legacy_pm_observed(1,kIOReturnNotReady,0);IOMobileFramebufferLegacy::stop(provider);return false;}
        provider->joinPMtree(this);
        IOReturn status=registerPowerDriver(this,states,2);native_legacy_pm_observed(1,status,0);
        if(status==kIOReturnSuccess){status=changePowerStateToPriv(1);native_legacy_pm_observed(2,status,1);}
        if(status!=kIOReturnSuccess){PMstop();logicalPM=false;IOMobileFramebufferLegacy::stop(provider);return false;}
        return true;
    }
    IOReturn setPowerState(unsigned long ordinal,IOService *device) override {
        if(!logicalPM)return IOMobileFramebufferLegacy::setPowerState(ordinal,device);
        if(ordinal>1 || !bootMapping){native_legacy_pm_observed(3,kIOReturnUnsupported,ordinal);return kIOReturnUnsupported;}
        native_legacy_pm_observed(3,kIOReturnSuccess,ordinal);
        IOReturn status=IOMobileFramebufferLegacy::setPowerState(ordinal,device);
        native_legacy_pm_observed(4,status,ordinal);return status;
    }
    // The explicit offline system-client experiment publishes only the real
    // GOP mode. Unknown backend calls retain their stop-with-caller guards.
    void registerService(IOOptionBits options=0) override {
        unsigned enabled=0;PE_parse_boot_argn("offline-legacy-register",&enabled,sizeof(enabled));
        if(enabled!=1)native_legacy_backend_guard(84,this,__builtin_return_address(0));
        // Nothing in the family publishes IOMFBDisplayRefresh (its platform subclass does), and without it the render server keeps its own
        // 1/60 s heartbeat (int-210: refresh=0). Publish it before any client can find the display, only when vsync asks for more.
        unsigned hz=native_legacy_refresh_hz();
        if(primary && hz>60 && hz<=240 && refreshFollowsVsync())native_legacy_set_refresh_properties(this);
        // PERF11A rank8: with icetp on (default since EN11A; icetp=0 off) the family may use the relbufinfo callback (collectCompletionReports sends it);
        // SupportRelbufInfoCb is published only then (and only on the real panel, not the fake displays, which
        // share this class), before any client can subscribe, so the family never waits for a callback we cannot
        // send.
        if(tpEstOn() && !fake){
            setProperty("SupportRelbufInfoCb",(unsigned long long)1,32);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            zchPublished=true;   // S13-010
#endif
        }
        IOService::registerService(options);native_legacy_registration_observed(this);
    }
    bool isMainDisplay() override {return primary;}
    // iceland w2-vsync, boot-arg vsync-refresh=0 (default 1, as before): with vsync above 60 the display's timing element and the tick
    // follow it, but the refresh properties stay the family's (no IOMFBDisplayRefresh published, the 1/60 s refresh attributes). Tablet run
    // vs-1 changed all three at once (vsync=120 vsync-fixed=1) and WindowServer fell to a swap every 3 s: this takes them apart.
    static bool refreshFollowsVsync() {static int64_t on=-1;return argOnce(on,"vsync-refresh",1)!=0;}   // CHK D5
    // iceland w6-disp2, boot-arg icedisp_rates=1 (default 0: one timing element, as before): the panel's size is published twice,
    // once at the panel's rate (vsync=, 120 here) and once at half of it (60), the two rates this panel can be paced at.
    // WindowServer's refresh choice is a choice between timing elements that share their active size and differ in
    // SyncRate/PreciseSyncRate (their IDs differ too), and the element with the higher score is the preferred one. Only the
    // compositor's refresh tick follows the choice (setDigitalOutMode below): the panel, the DSI links and the DPU keep scanning
    // at the panel's own rate, so no timing register is written. The tick's divider is rateDiv (1: every refresh, 2: every second).
    static bool ratesOn() {static int on=-1;if(on<0){unsigned v=0;PE_parse_boot_argn("icedisp_rates",&v,sizeof v);on=v==1;}return on==1;}
    static unsigned rateCount(unsigned hz) {return ratesOn() && hz>=60 && !(hz&1)?2:1;}
    static unsigned rateHz(unsigned hz,unsigned index) {return index?hz/2:hz;}
    // perf1, boot-arg icedisp_pace=N (2..4; default 1 = off, as before; ignored with icedisp_rates=1): the compositor's pace from
    // boot is every Nth panel refresh, with no mode choice. The timing element, the refresh attributes (IOMFBDisplayRefresh, fixed
    // with vsync-fixed=1) and the refresh tick all say vsync/N (icedisp_pace=2 with the built-in vsync=120: 60 Hz, locked to every
    // second refresh by vsync-lock=1), so WindowServer composes for a 60 Hz display, as macOS does on Apple's own phone-chip Mac
    // (MacBook Neo, A18 Pro, a 60 Hz panel). The panel, the DSI links and the DPU keep scanning at their own rate; no register is
    // written. Why: r8g composed ~46 fps for a 120 Hz tick, frames 1, 2, 3 or more refreshes apart (judder); with 16.7 ms a frame
    // the ~13-14 ms critical path fits, and a frame shown for two refreshes is even pacing.
    static unsigned paceDiv() {
        static int div=-1;
        if(div<0){unsigned v=1;PE_parse_boot_argn("icedisp_pace",&v,sizeof v);div=(v>=2 && v<=4 && !ratesOn())?int(v):1;}
        return unsigned(div);
    }
    // The render server paces its display timer by the minimum refresh interval in IOMFBDisplayRefresh (int-209: no vsync client ever
    // registered, frames came every 16.7 ms), and the generic slot 301 fixes it at 1/60 s. With vsync=<Hz> it reports the panel's
    // own rate instead; the maximum interval and the step keep the original values. Words in 32.32 seconds, then their mach times.
    // The original maximum interval is 1/24 s (int-240), which offers the render server a 24 to vsync Hz range. The panel has no
    // variable refresh, so vsync-fixed=1 reports the maximum interval equal to the minimum: one fixed rate.
    bool getRefreshAttributes(uint64_t *words,bool fixed) override {
        if(!IOMobileFramebufferLegacy::getRefreshAttributes(words,fixed) || !words)return false;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // DISP3 kit 5, icedpo_vsync=1: DP-out reports the link mode's own rate (its tick follows INTF_0); the maximum interval
        // as the family's unless asked fixed
        if(fake && fakeMode==4 && dpoVsyncOn() && dpoMhz>=23000 && dpoMhz<=121000) {
            const uint64_t interval=(1000ull<<32)/dpoMhz;
            uint64_t machTime=0;nanoseconds_to_absolutetime(interval*1000000000ull>>32,&machTime);
            words[0]=interval;words[1]=machTime;
            if(fixed){words[2]=interval;words[3]=machTime;}
            return true;
        }
#endif
        if(fake)return true;   // iceland DP2: the fake display is the family's 60 Hz
        unsigned hz=native_legacy_refresh_hz();
        if(hz<=60 || hz>240 || !refreshFollowsVsync())return true;
        // iceland w6-disp2, icedisp_rates=1: after WindowServer chooses the half-rate timing, the interval this reports is the pace
        // the tick actually keeps (2/120 s), so a refresh re-read after a mode change sees the chosen rate.
        if(ratesOn() && rateDiv>1)hz/=rateDiv;
        else if(!ratesOn())hz/=paceDiv();      // perf1: icedisp_pace=N
        static int64_t fixedArg=-1;const unsigned locked=argOnce(fixedArg,"vsync-fixed",0);   // CHK D5
        const uint64_t interval=(1ull<<32)/hz;
        uint64_t machTime=0;nanoseconds_to_absolutetime(interval*1000000000ull>>32,&machTime);
        words[0]=interval;words[1]=machTime;
        if(fixed || locked==1){words[2]=interval;words[3]=machTime;}
        native_legacy_vsync_observed(5,hz);
        return true;
    }
    // A swap the client submitted while the previous one was still on its way (transferred) is not kicked by the family again: without the
    // re-kick after each retirement it waited for the next submission (int-143: every offer came one frame late, a still screen showed the
    // previous frame until the user touched it again). A retirement inside a kick only asks the running kick to loop.
    bool kicking=false,rekick=false;
    void kickSwapQueue() override {
        armVsync();
        if(kicking){rekick=true;return;}
        kicking=true;
        do {
            rekick=false;
            kickOnce();
            gpuBypass=false;
        } while(rekick && !transferred);
        kicking=false;
    }
    void kickOnce() {
        static int64_t transferArg=-1;const unsigned enabled=argOnce(transferArg,"offline-legacy-transfer",0);   // CHK D5
        stat(1);
        if(enabled!=1 || !logicalPM || !bootMapping || !scans()){stat(3);return;}
        if(transferred){stat(2);return;}
        const OriginalLegacySwapRequest *request=pendingSwapRequest();
        if(!request || !isValidated(request)){stat(4);return;}
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        qoLook(request);                // S16-K1 LF-05 icedisp_qorder: the queue's order, counted (read only)
        if(curArmed && curApply(request)==2) {   // S12-006: a swap that only moves / changes / hides the pointer: registers, then retired
            if(dmWord()) {   // P3-3 icedmerge: counted only
                const OriginalLegacySwapRequest *behind=queuedBehind(request);
                if(behind && isValidated(behind)) {dmStat[0]++;dmLine("a cursor-only swap with a ready swap behind it");}
                else if(behind)dmStat[3]++;
            }
            transferred=true;native_legacy_transfer_observed(kIOReturnSuccess,request,0);finishTransfer(request,true);return;
        }
        if(tpHold(request))return;      // CAIHONG1 icedisp_tp: a swap meant for a later refresh waits for it (tpHold)
        if(tpEstHold(request))return;   // KERNB Task3 icetp (default on since EN11A): the estimator's timed present (tpEstHold)
#endif
        // This bounded first-frame transfer preserves the original queue's
        // resource ownership. Separately gated retirement follows the copy;
        // neither path signals a hardware fence, announces a vblank or
        // claims general producer synchronization.
        // The owned GPU instrument completes its work before submission.
        // The separate original software-renderer experiment uses completed
        // synchronous CPU surfaces, with no GPU or display fence fabricated.
        OSObject *surface=nullptr;
        memcpy(&surface,reinterpret_cast<const unsigned char *>(request)+kRequestSurfaces,sizeof(surface));
        if(!surface) {
            // Validated blank swap (all layers disabled over black): solid-fill the actual GOP.
            PE_Video blank={};
            uint32_t bw=0,bh=0;getDisplayDimensions(&bw,&bh);
            uint64_t blankLength=(uint64_t)bw*bh*4;
            if(scanVideo(&blank) || blank.v_baseAddr!=bootMapping->getPhysicalAddress() ||
               blank.v_width!=bw || blank.v_height!=bh || blank.v_depth!=32 || blank.v_rotate ||
               !native_legacy_surface_bounds(bw,bh,blank.v_rowBytes,bootMapping->getLength(),bootMapping->getLength())) {
                native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;
            }
            if(!native_legacy_prepare_scanout()) {native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;}
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            if(!dpoBegin()){if(!monAgain(request))dpoDrop(request);return;}   // DISP3 kit 3: DP-out's blank goes to the buffer not on the screen
#endif
            IOMemoryMap *out=outMap();
            if(!native_legacy_fill_pixels(reinterpret_cast<volatile void *>(out->getVirtualAddress()),
                out->getLength(),blank.v_rowBytes,bw,bh,0xff000000U)) {
                native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
            }
            __asm__ volatile("dsb sy" ::: "memory");
            setDrawn(0,0,0,0);   // DISP3 kit 1: this buffer is all black (any letterbox's bars are there already)
            shadowValid=false;
            transferred=true;
            native_legacy_frame_observed(1,0,0,0,0,0);
            stat(8);note(8,-1,request);
            hakios_ft_disp(7,request,0);   // FT1: a blank frame
            if(blankFlip(request))return;  // P123-T10a: the pipes go to the black memory only now, and the swap ends when they are there
            {const uint32_t colors[4]={0xff000000U,0,0,0};const uint64_t counts[4]={(uint64_t)bw*bh,0,0,0};native_legacy_frame_colors_observed(colors,counts,0);}
            native_legacy_transfer_observed(kIOReturnSuccess,request,blankLength);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            if(monHold(request))return;   // P123-88B
#endif
            finishTransfer(request);
            return;
        }
        if(!surface->metaCast("IOSurface"))return;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(fake && native_legacy_surface_format(surface)==DPF_B3A8){fakeXrFrame(request,surface);return;}   // iceland DP3
#endif
        IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);
        PE_Video video={};
        uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
        uint64_t length=(uint64_t)width*height*4;
        uint64_t sourceStride=native_legacy_surface_stride(surface);
        uint64_t allocation=native_legacy_surface_allocation(surface);
        // iceland w6-disp2, icedisp_scaler=1: the source size the validator recorded for this request, when it is not the panel's (a
        // compositor rendering a scaled mode's backing size). Everything the source surface itself must satisfy is asked of that
        // size; the panel's own size stays the destination's, here and in the copy. Half-float frames are never recorded (validateSwap
        // refuses them with reason 6). Without the boot-arg nothing is recorded and both sizes are the panel's, as before.
        uint32_t scaledW=0,scaledH=0;
        const bool recorded=scaledSize(request,&scaledW,&scaledH);
        // DISP3 kit 1 / 2: a letterboxed frame (sx, sy, dx, dy, dw, dh): its source rectangle sits at sx, sy of the surface
        uint32_t letterR[6]={};
        const bool letter=recorded && letterOf(request,letterR);
        const uint32_t copyWidth=letter?letterR[0]+scaledW:recorded?scaledW:width,copyHeight=letter?letterR[1]+scaledH:recorded?scaledH:height;
        if(!memory || !memory->metaCast("IOMemoryDescriptor") || !native_legacy_surface_bounds(copyWidth,copyHeight,sourceStride,allocation,memory->getLength()) ||
           native_legacy_surface_width(surface)<copyWidth || native_legacy_surface_height(surface)<copyHeight ||
           !nativeScanoutFormat(native_legacy_surface_format(surface),native_legacy_surface_planes(surface)) ||
           scanVideo(&video) || video.v_baseAddr!=bootMapping->getPhysicalAddress() ||
           video.v_width!=width || video.v_height!=height || video.v_depth!=32 || video.v_rotate ||
           !native_legacy_surface_bounds(width,height,video.v_rowBytes,bootMapping->getLength(),bootMapping->getLength())) {
            native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;
        }
        // The diagnostic renderer repaints the page over the scanout until it is told the system owns the display; the GPU path needs that as much
        // as the CPU copy (int-093: accepted swaps were GPU-copied under a page that kept drawing).
        if(!gpuBypass) {
            if(!native_legacy_prepare_scanout()) {native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;}
        }
        noteSurface(surface,memory);
        const bool half=nativeHalf(native_legacy_surface_format(surface),native_legacy_surface_planes(surface));
        if(half) {
            // Every 32nd half-float frame: the centre pixel's four raw components and the sample count, for the boot log. They tell
            // whether a compositor writes linear or encoded values (a mid grey is 0.214 linear and 0.5 encoded).
            static uint32_t tick;
            if((tick++&31)==0) {
                uint16_t pixel[4]={};
                IOMemoryDescriptor *descriptor=OSDynamicCast(IOMemoryDescriptor,memory);
                const uint64_t offset=(uint64_t)(height/2)*sourceStride+(uint64_t)(width/2)*8;
                if(descriptor && offset+8<=descriptor->getLength() && descriptor->readBytes(offset,pixel,8)==8) {
                    native_legacy_center_half[0]=(uint64_t)pixel[0]|(uint64_t)pixel[1]<<16|(uint64_t)pixel[2]<<32|(uint64_t)pixel[3]<<48;
                    native_legacy_center_half[1]=native_legacy_center_half[1]+1;
                }
            }
        }
        if(directOn && !half && !gpuBypass && latchRequest)stat(5);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // S10G-K1 icedisp_zc: the cause when this swap will not be scanned out (the order is the decision's below); log only
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(!fake)zchTick();   // S13-010
#endif
        if(!fake && zcOn()) {
            const bool scaledNow=!half && recorded;
            if(!directOn)zcNote(0);
            else if(half)zcNote(1);
            else if(gpuBypass)zcNote(2);
            else if(latchRequest)zcNote(3);
            else if(scaledNow)zcNote(4);
            else if(!directStrideFits(sourceStride))zcNote(5);
            zcTick();
        }
#endif
        // iceland w6-disp2, icedisp_scaler=1: a scaled frame never goes through the pipes or the GPU client (this backend's pipes
        // fetch the panel's own geometry, and there is no board scaler here), so it takes the scaled copy at the end of this function.
        const bool scaled=!half && recorded;
        if(directOn && !half && !gpuBypass && !latchRequest && !scaled && directStrideFits(sourceStride)) {
            hakios_ft_disp(2,request,0);   // FT1: taken up by the direct path (the probe keeps the first time)
            if(ftOn)markWords(2,request);  // FPS1: the family's words at the take-up (the probe keeps the first)
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            {const int at=directSlotOf(surface,memory);fencePa=at<0?0:directSlots[at].physical;}   // P123-flipwait (a surface's first flip: not known)
#endif
            if(!gpuWrote(request)) {transferred=true;return;}
            const int slot=directSlot(surface,memory);
            bool pllArmed2=false;
            if(slot>=0) {
                native_legacy_swap_stage(1);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
                hakios_iceland_dpu_trace_samples(directSlots[slot].physical,directSlots[slot].sample,directSlots[slot].samples);   // perf1
                hakios_iceland_dpu_trace_next(traceId(request),directSlots[slot].physical);   // gains2: icedtr
                probeWimg(directSlots[slot].physical);     // CHK D1 (read only)
                gl4Flip(request,slot);                     // GL4: this flip's record (and the GPU state right before it)
                if(p2On())p2Flip(directSlots[slot].physical);   // P2: the per-surface table read (counted only)
                agx_ub0_flip(directSlots[slot].physical);  // P123-88-0
                orderClean(slot);                          // KIT3 G5: icevsync_order (nothing without the word)
                scanNote(slot);                            // K19 icefb_latch: shown + this slot on the screen from here
#endif
                if(ftOn)markWords(3,request);  // FPS1: the words and the frame counter right before the flip
                if(pllOn() && latchTimer){latchStart=mach_absolute_time();latchTimer->setTimeoutUS(pllLatchUs(true,latchStart));pllArmed2=true;}   // S13-013: armed before the flush
                flip(directSlots[slot].iova,uint32_t(sourceStride));
            }
            if(slot>=0 && directOn) {
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
                zchDirectFlip(directBoot);   // S13-010
#endif
                directBoot=false;
                native_legacy_direct[0]=native_legacy_direct[0]+1;countFormat(5);
                stat(9);note(4,slot,request);noteFlipDelay(request);
                hakios_ft_disp(3,request,0);   // FT1: flipped
                shadowValid=false;pendingSlot=slot;latchRequest=request;transferred=true;
                if(!pllArmed2){latchStart=mach_absolute_time();latchTimer->setTimeoutUS(fastPoll()?200:500);}
                return;
            }
            native_legacy_direct[7]=native_legacy_direct[7]+1;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            if(!fake && zcOn())zcNote(6);   // S10G-K1 icedisp_zc: no slot for the surface (or the bank faulted during the take-up)
#endif
        }
        directToBoot();
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(monOn()) {                                                       // P123-88B: the monitor's pipe reads it itself
            monTidy();
            if(!fakePlugged){transferred=true;finishTransfer(request,true);return;}   // (nobody sees it: no copy, no kept view)
            if(!half && !scaled && monTake(request,surface,memory,sourceStride))return;
        }
        zchCopyFrame();   // S13-010
#endif
        stat(7);note(7,-1,request);
        hakios_ft_disp(6,request,0);   // FT1: copied instead
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        const bool dpoCopyOnly=fake && fakeMode==4 && dbufOn();   // DISP3 kit 3: DP-out's frames by the copy alone (into its buffers)
#else
        const bool dpoCopyOnly=false;
#endif
        if(!gpuBypass && !scaled && !dpoCopyOnly &&
           native_legacy_gpu_offer(this,memory,sourceStride,width,height,half?halfOfferFormat():NGP_BGRX8888)) {
            // The GPU writes the scanout memory behind the CPU's back: the differential copy's picture of it is stale from now on.
            native_legacy_swap_stage(1);countFormat(half?7:6);
            shadowValid=false;gpuRequest=request;gpuTraceRequest=traceId(request);gpuLength=length;transferred=true;
            // The compositor renders the next frame only after this swap retires, so retiring at the end of the copy serialized render and
            // copy (int-243: about 4.4 ms render then about 3 ms copy per frame). Retire now: the presenter holds its own reference to this
            // frame's memory, the previous frame's copy has finished (transferred held this one back), and the next swap still waits for
            // the copy because transferred stays set until finishGpuSwap.
            static int64_t earlyArg=-1;const unsigned early=argOnce(earlyArg,"early-retire",1);   // CHK D5
            if(early==1 && retireSwap(request,true)) {
                gpuRetired=true;native_legacy_early_retires=native_legacy_early_retires+1;
            }
            return;
        }
        // fb-view=1: not before the GPU has finished the work submitted up to now (the frame's own included); meanwhile swap_end
        // returns and the copy is made from the work loop once the fence is back (copyFenceTick).
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(wakeBusy){transferred=true;return;}   // icedisp_wake: no copy / flip into a panel that is still waking; backlightAction's end kicks the queue again
#endif
        if(!gpuFinished(request)){transferred=true;return;}
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(copyFenceLate){copyFenceLate=false;dpoDrop(request);return;}   // icedpo_fence: DP-out keeps the previous frame when the GPU fence did not come back in time (a half-drawn frame is never copied)
#endif
        // fb-early=1: the frame is complete in memory now; the swap retires before the clean and the copy (copyEarly)
        cpuRetired=false;
        if(!monOnScreen() && earlyOn() && retireSwap(request,true)){cpuRetired=true;native_legacy_early_retires=native_legacy_early_retires+1;}
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(!dpoBegin()){if(!monAgain(request))dpoDrop(request);return;}   // DISP3 kit 3: DP-out's copy goes to the buffer not on the screen
#endif
        IOMemoryMap *outMem=outMap();               // DISP3 kit 3: that buffer (the display's own memory otherwise)
        const bool diffOk=!dpoSel;                  // (the differential copy needs the last frame in the buffer it writes)
        // Surfaces may be write-combined (iPadOS 27 display surfaces are): reading them uncached costs seconds per frame. Read through
        // a cacheable view, after cleaning and invalidating it so lines from the previous frame are not reused.
        // iceland w2-vsync: where a swap's time goes before and after its copy (native_legacy_phase, the report's "phases").
        const uint64_t phase0=mach_absolute_time();
        if(!fake){native_legacy_phase[0]=native_legacy_phase[0]+1;native_legacy_phase[1]=native_legacy_phase[1]+sinceValidated(request);}
        SourceView *view=sourceView(surface,memory);   // fb-view=1: the surface's kept view; the exits below release one reference
        IOMemoryMap *source=view?view->map:memory->map(kIOMapAnywhere|kIOMapReadOnly|viewCache());   // CHK D1: icefb_wcview
        if(view)source->retain();
        if(!source || !source->getVirtualAddress() || source->getLength()<allocation) {
            OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnNoMemory,request,0);return;
        }
        const uint64_t phase1=mach_absolute_time();
        // fb-view=2: the cleaning goes band by band into the plain copy below (not with half-float frames or fb-diff=1, which read
        // the whole surface their own way: those clean it all first, as before)
        const bool banded=view && viewMode==3 && !half && !scaled && !diffWanted();
        if(!banded)flush_dcache64((addr64_t)source->getVirtualAddress(),(unsigned)source->getLength(),false);
        const uint64_t phase2=mach_absolute_time();
        if(!fake){native_legacy_phase[2]=native_legacy_phase[2]+(phase1-phase0);native_legacy_phase[3]=native_legacy_phase[3]+(phase2-phase1);}
        if(half) {
            if(!native_legacy_prepare_scanout()) {OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;}
            const uint64_t copyStart=mach_absolute_time();
            if(!convertHalfRows(reinterpret_cast<volatile void *>(outMem->getVirtualAddress()),outMem->getLength(),video.v_rowBytes,
                reinterpret_cast<const void *>(source->getVirtualAddress()),source->getLength(),sourceStride,width,height)) {
                OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
            }
            __asm__ volatile("dsb sy" ::: "memory");
            setDrawn(0,0,width,height);   // DISP3 kit 1: no bars left in this buffer
            {const uint64_t copyEnd=mach_absolute_time();native_legacy_copy_timing_observed(copyEnd-copyStart,length);}
            shadowValid=false;OSSafeReleaseNULL(source);transferred=true;countFormat(9);
            native_legacy_transfer_observed(kIOReturnSuccess,request,length);
            endCopy(request);
            return;
        }
        if(scaled) {
            // iceland w6-disp2, icedisp_scaler=1: the scaled presentation. The panel's framebuffer is written from the sw x sh source
            // row by row; the differential copy is not used (its shadow holds the panel's own pixels) and the banded cleaning is off
            // for these frames, so the whole surface was cleaned above. The work loop, as the plain copy.
            if(!native_legacy_surface_bounds(copyWidth,copyHeight,sourceStride,native_legacy_surface_allocation(surface),source->getLength()) ||
               !native_legacy_prepare_scanout()) {
                OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
            }
            // DISP3 kit 1 / 2: a letterboxed frame goes into its target rectangle (dx, dy, dw x dh) from its source rectangle at sx,
            // sy; the bars around it are written only when this buffer does not have them yet (fillBars). Otherwise the whole display.
            const uint32_t tx=letter?letterR[2]:0,ty=letter?letterR[3]:0,tw=letter?letterR[4]:width,th=letter?letterR[5]:height;
            if(scaledFrames++==0 || scaledW!=lastScaledW || scaledH!=lastScaledH || tw!=lastScaledTw || th!=lastScaledTh) {
                lastScaledW=scaledW;lastScaledH=scaledH;lastScaledTw=tw;lastScaledTh=th;
                IOLog("%s: geometry: scaling %ux%u at %u,%u -> %ux%u at %u,%u of %ux%u in the copy (filter %s%s)\n",fake?"dpfake":"disp",
                      scaledW,scaledH,letter?letterR[0]:0,letter?letterR[1]:0,tw,th,tx,ty,width,height,scaleFilter()?"bilinear":"nearest",
                      letter?", letterboxed: mirror":"");
            }
            volatile uint8_t *outBase=reinterpret_cast<volatile uint8_t *>(outMem->getVirtualAddress());
            const uint8_t *inBase=reinterpret_cast<const uint8_t *>(source->getVirtualAddress());
            uint64_t copyStart;__asm__ volatile("isb\n\tmrs %0, cntpct_el0":"=r"(copyStart));
            if(letter) {
                const uint32_t R[4]={tx,ty,tw,th};
                fillBars(outBase,video.v_rowBytes,width,height,R);
                letterFrames++;
            }
            if(!scaleRows(outBase+uint64_t(ty)*video.v_rowBytes+uint64_t(tx)*4,video.v_rowBytes,tw,th,
                inBase+(letter?uint64_t(letterR[1])*sourceStride+uint64_t(letterR[0])*4:0),sourceStride,scaledW,scaledH,0,th)) {
                OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
            }
            setDrawn(tx,ty,tw,th);
            __asm__ volatile("dsb sy" ::: "memory");
            {uint64_t copyEnd;__asm__ volatile("isb\n\tmrs %0, cntpct_el0":"=r"(copyEnd));native_legacy_copy_timing_observed(copyEnd-copyStart,length);}
            shadowValid=false;OSSafeReleaseNULL(source);transferred=true;countFormat(8);
            native_legacy_transfer_observed(kIOReturnSuccess,request,length);
            endCopy(request);
            return;
        }
        if(!native_legacy_copy_layout(reinterpret_cast<volatile void *>(outMem->getVirtualAddress()),
            outMem->getLength(),video.v_rowBytes,reinterpret_cast<const void *>(source->getVirtualAddress()),
            source->getLength(),sourceStride,width,height)) {
            OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
        }
        if(!native_legacy_prepare_scanout()) {
            OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;
        }
        const uint64_t copyStart=mach_absolute_time();
        uint64_t stored=UINT64_MAX;
        {
            // Store only what changed since the previous frame (the scanout memory is slow device memory).
            uint64_t need=(uint64_t)width*height*4;
            // Differential copy is opt-in (fb-diff=1): on hardware it reads the whole source every frame and was not faster
            // than the plain copy (143-285 ms per swap either way), and the first boots with it were followed by an unresponsive
            // lock screen that disappeared with the plain copy (int-005).
            static int diffOff=-1;
            if(diffOff<0){unsigned v=0;PE_parse_boot_argn("fb-diff",&v,sizeof v);diffOff=(v!=1);}
            if(!diffOff && !shadow && need<=(64ull<<20)){shadow=IOMallocAligned((vm_size_t)need,16384);if(shadow){shadowBytes=need;shadowValid=false;}}
            if(!diffOff && diffOk && shadow && shadowBytes>=need)
                stored=native_legacy_copy_diff(reinterpret_cast<volatile void *>(outMem->getVirtualAddress()),
                    outMem->getLength(),video.v_rowBytes,reinterpret_cast<const void *>(source->getVirtualAddress()),
                    source->getLength(),sourceStride,width,height,shadow,shadowValid);
            if(stored!=UINT64_MAX)shadowValid=true;
        }
        if(stored==UINT64_MAX && banded) {
            // fb-view=2: band by band, each band's source rows cleaned and invalidated right before they are copied, so the cleaning
            // runs inside the copy's own memory stream instead of a 32 MB pass before it (the order stays clean, then read)
            shadowValid=false;
            const uintptr_t out=uintptr_t(outMem->getVirtualAddress()),in=uintptr_t(source->getVirtualAddress());
            for(uint32_t row=0;row<height;row+=kBandRows) {
                const uint32_t rows=height-row<kBandRows?height-row:kBandRows;
                const uint64_t inAt=uint64_t(row)*sourceStride,outAt=uint64_t(row)*video.v_rowBytes;
                flush_dcache64((addr64_t)(in+inAt),(unsigned)(uint64_t(rows-1)*sourceStride+uint64_t(width)*4),false);
                if(!native_legacy_copy_pixels(reinterpret_cast<volatile void *>(out+outAt),outMem->getLength()-outAt,video.v_rowBytes,
                    reinterpret_cast<const void *>(in+inAt),source->getLength()-inAt,sourceStride,width,rows)) {
                    OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
                }
            }
            stored=length;
        }
        if(stored==UINT64_MAX) {
            shadowValid=false;
            if(!native_legacy_copy_pixels(reinterpret_cast<volatile void *>(outMem->getVirtualAddress()),
                outMem->getLength(),video.v_rowBytes,reinterpret_cast<const void *>(source->getVirtualAddress()),
                source->getLength(),sourceStride,width,height)) {
                OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
            }
            stored=length;
        }
        __asm__ volatile("dsb sy" ::: "memory");
        setDrawn(0,0,width,height);   // DISP3 kit 1: no bars left in this buffer
        {const uint64_t copyEnd=mach_absolute_time();native_legacy_copy_timing_observed(copyEnd-copyStart,stored);}
        const uint64_t phase3=mach_absolute_time();
        OSSafeReleaseNULL(source);transferred=true;countFormat(8);
        if(!fake)native_legacy_phase[4]=native_legacy_phase[4]+(mach_absolute_time()-phase3);
        native_legacy_transfer_observed(kIOReturnSuccess,request,length);
        endCopy(request);
    }
    // iceland w2-vsync, boot-arg fb-early=1 (default 0: as before; only with fb-view=1 or 2, the copy's GPU fence wait being what
    // makes it safe). Tablet run w2-vsync-6 (icegpu_dcvs=1): hold ~16.5 ms = W ~7.6 (the GPU fence) + C ~3.6 (the clean) + the copy
    // ~5.7 + its end, and WindowServer starts a frame only once the swap before it retired (selector 6 0x80000001 answers busy
    // until then), so each frame missed the next 60 Hz tick. Once the GPU wrote the frame, the swap retires before the clean and
    // the copy: the compositor may then draw into the buffer of the frame before this one, which nothing reads any more (this
    // copy reads this frame's own buffer, which the family keeps until the next swap retires, and the next swap cannot retire
    // before this copy ends: transferred stays set until endCopy, as the GPU copy's early-retire does).
    bool cpuRetired;   // no initializer (see validatedAt)
    // iceland w6-disp2, icedisp_scaler=1: the scaled copies made and the source size last said in the log (work loop only).
    unsigned scaledFrames=0;
    uint32_t lastScaledW=0,lastScaledH=0;
    uint32_t lastScaledTw,lastScaledTh;   // DISP3 kit 1: the target size last said (no initializers: see validatedAt)
    bool earlyOn() {
        static int on=-1;
        if(on<0){unsigned v=0;PE_parse_boot_argn("fb-early",&v,sizeof v);on=v==1;}
        return on==1 && viewsOn();
    }
    void endCopy(const OriginalLegacySwapRequest *request) {
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(monHold(request))return;   // P123-88B
#endif
        if(!cpuRetired){finishTransfer(request);return;}
        cpuRetired=false;transferred=false;kickSwapQueue();
    }
    // iceland w2-vsync, boot-arg fb-view=1 (default 0: as before). The family kicks the queue inside WindowServer's own swap_end call
    // (its gated enqueue calls kickSwapQueue), so the whole CPU copy path runs on WindowServer's thread and holds it. Tablet run
    // w2-vsync-1: a swap is held about 14 ms from validation to retirement while its copy takes 2.9 ms; with the compositor's ~4.5 ms
    // of its own after each 60 Hz tick, swap_end returns ~20 ms after the tick and every second tick is missed (uc-trace: selector 5
    // returns 15.5 ms after selector 4; the waits of selector 6 return 33.3 ms apart). The first frame of that run puts ~9 ms between
    // noteSurface and the end of the copy outside the copy itself: before each copy the surface (32 MB in 7950 pages of 4 KiB, two
    // surfaces in turn) is mapped into the kernel and unmapped after it. With fb-view=1 a read-only cacheable view of each surface is
    // kept instead (4 at most, the least recently used dropped, and any not used for kViewIdle swaps; the surface and its memory are
    // retained with it and released at stop), so a frame neither maps nor unmaps. The view is still cleaned and invalidated right
    // before every copy, as the per-frame map was: the GPU writes the memory behind the processor's cache, and only cleaning between
    // the GPU's writes and the copy's reads keeps the copy from reading lines of an older frame (a processor may fill its caches from
    // any cacheable mapping at any time, so cleaning earlier, e.g. after the retirement, would not be enough).
    struct SourceView {OSObject *surface;IOMemoryDescriptor *memory;IOMemoryMap *map;uint64_t used;};
    static constexpr uint64_t kViewIdle=240;   // swaps (4 s at 60 a second): a view kept longer unused is dropped at the next copy
    SourceView views[4];   // no initializers (see validatedAt)
    uint64_t viewClock;
    unsigned viewMode;     // 0 not read yet, 1 off, 2 on
    // A view takes no prepare() of its own (the map keeps a reference to the descriptor, released with it); dropping it releases
    // the map, the descriptor and the surface it retained, nothing else. why: 0 replaced or stop, 1 the surface freed elsewhere, 2 idle.
    void dropView(SourceView *view,unsigned why=0) {
        if(!view->surface)return;
        const uint64_t bytes=view->map?view->map->getLength():0;
        OSSafeReleaseNULL(view->map);OSSafeReleaseNULL(view->memory);OSSafeReleaseNULL(view->surface);view->used=0;
        if(fake)return;   // iceland DP2: the views line is the panel's
        native_legacy_views[0]=native_legacy_views[0]-1;native_legacy_views[1]=native_legacy_views[1]-bytes;
        native_legacy_views[3]=native_legacy_views[3]+1;
        if(why)native_legacy_views[3+why]=native_legacy_views[3+why]+1;
    }
    // viewMode 3 (fb-view=2): the kept views, and each band's cleaning right before its copy (kBandRows rows, 868 KB of this
    // panel's frame, so a band's lines are cleaned and read while the copy streams; the order stays clean, then read)
    static constexpr uint32_t kBandRows=64;
    bool viewsOn() {
        if(!viewMode){unsigned on=0;PE_parse_boot_argn("fb-view",&on,sizeof(on));viewMode=on==1?2:on==2?3:1;}
        return viewMode>=2;
    }
    static bool diffWanted() {static int wanted=-1;if(wanted<0){unsigned v=0;PE_parse_boot_argn("fb-diff",&v,sizeof v);wanted=v==1;}return wanted==1;}
    SourceView *sourceView(OSObject *surface,IOMemoryDescriptor *memory) {
        if(!viewsOn())return nullptr;
        SourceView *pick=nullptr,*found=nullptr;
        ++viewClock;
        for(auto &view:views) {
            if(view.surface==surface && view.memory==memory){view.used=viewClock;found=&view;continue;}
            // Only this display still holds the surface (its compositor freed it), or the compositor no longer swaps it.
            if(view.surface && view.surface->getRetainCount()<=heldHere(view.surface))dropView(&view,1);   // (P123-88B: a window may hold it as well)
            if(view.surface && viewClock-view.used>kViewIdle)dropView(&view,2);
            if(!pick || (pick->surface && (!view.surface || view.used<pick->used)))pick=&view;
        }
        if(found)return found;
        dropView(pick);
        IOMemoryMap *map=memory->map(kIOMapAnywhere|kIOMapReadOnly|viewCache());   // CHK D1: icefb_wcview
        if(!map)return nullptr;
        surface->retain();memory->retain();
        pick->surface=surface;pick->memory=memory;pick->map=map;pick->used=viewClock;
        if(fake)return pick;   // iceland DP2: the views line is the panel's
        native_legacy_phase[5]=native_legacy_phase[5]+1;
        native_legacy_views[0]=native_legacy_views[0]+1;native_legacy_views[1]=native_legacy_views[1]+map->getLength();
        native_legacy_views[2]=native_legacy_views[2]+1;
        return pick;
    }
    // iceland w2-vsync, fb-view=1: the CPU copy waits for the GPU. The compositor submits a frame's GPU work and then its swap, and the
    // kick comes inside that swap_end, so the copy could read a surface the GPU is still drawing (a torn or half-drawn frame); with the
    // map gone from the path it starts ~9 ms sooner than before. native_adreno_fences (this board: icegpu's last submitted fence and
    // the one the GPU wrote back) gives the fences; the copy waits until every fence submitted when it was first asked for is back,
    // polled every 200 us from the work loop (no spinning: a timer, and swap_end returns meanwhile), at most kCopyFenceLimitUs, then
    // it goes ahead (a stuck GPU slows the display, never stops it). Without fences (no GPU, QEMU) the copy goes at once, as before.
    static constexpr uint64_t kCopyFenceLimitUs=50000;
    IOTimerEventSource *copyFenceTimer=nullptr;
    const OriginalLegacySwapRequest *copyFenceFor=nullptr;
    uint32_t copyFenceTarget=0;
    uint64_t copyFenceSince=0;
    uint32_t ttStat[3];   // S11-006: [0] swaps stamped, [1] sum of the lead over the vblank stamp (us), [2] max (no initializer)
    bool copyFenceWaited=false;
    bool copyFenceResampled;bool copyFenceKept;   // S14 item 1 (no initializers)
    bool copyFenceLate;
    void startCopyFence() {
        if(!viewsOn() || copyFenceTimer || !(primary || (fake && fakeMode==4 && fenceOn())))return;
        IOWorkLoop *loop=getWorkLoop();
        IOTimerEventSource *timer=loop?IOTimerEventSource::timerEventSource(this,&NativeLegacyDisplay::copyFenceFired):nullptr;
        if(!timer)return;
        if(loop->addEventSource(timer)!=kIOReturnSuccess){timer->release();return;}
        copyFenceTimer=timer;
    }
    static void copyFenceFired(OSObject *owner,IOTimerEventSource *) {static_cast<NativeLegacyDisplay *>(owner)->copyFenceTick();}
    void copyFenceTick() {transferred=false;kickSwapQueue();}
    void forgetCopyFence() {if(copyFenceTimer)copyFenceTimer->cancelTimeout();copyFenceFor=nullptr;copyFenceWaited=false;}
    // S13 / S14 item 1 (14 Dec 2026), two words, the sample and the late fence of the copy path (NOT the swap pacing: D-S1 / D-S2 / D-S3 stay
    // stop-listed; nothing here changes when a swap is taken, only which fence it waits for and what happens when that is late).
    //  icefb_draintonow (S11-033; built in 1; 0 = the fence sampled ONCE at the first ask, as before): gpuFinished takes the GPU's
    //  submitted fence again at every re-check inside the first 16.6 ms of the wait (two of OUR 8333 us frames; the 0281 patch's own
    //  "about 16 ms" bound, the 50 ms cap stays the end of it) and waits for that, so a compositor draw committed AFTER the swap arrived
    //  (the fence taken at the swap passed at once in 0281's measurement) is waited for before the panel is handed the frame.
    //  Re-samples counted; our timer poll (200 us) kept, their IODelay poll not taken. Method: pass-1 patch 0281 (facts only, no SPDX).
    //  icegop_keepprev (S11-007; built in 1; 0 = the old 50 ms end: the copy goes ahead with a fence still outstanding): between 50 ms and
    //  250 ms a fence still outstanding keeps the PREVIOUS frame on the panel (the frame is not copied yet, the retry is the next 200 us
    //  tick) instead of copying a frame the GPU has not finished; at 250 ms (OURS, not measured: the lateness of the fence on this
    //  panel is what the counters below report, the cap is retuned from them) the copy goes ahead as it did at 50 ms. Method: yzddmr6
    //  ea4760be (BSD-2-Clause-Patent): "on a fence > 50 ms late keep the previous frame and retry next tick". Counted: kept_prev, longest wait.
    //  "disp: icefb_fence:" at the 1st, 2nd, 4th ... swap that re-sampled or kept the previous frame.
    static bool drainOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icefb_draintonow",&v,sizeof v);on=v!=0;}return on==1;}
    static bool keepPrevOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icegop_keepprev",&v,sizeof v);on=v!=0;}return on==1;}
    uint32_t fenceN[6];   // [0] waits that re-sampled, [1] re-samples, [2] kept the previous frame (past 50 ms), [3] ended at the 250 ms cap, [4] longest wait us, [5] events said (no initializer)
    void fenceSay(const char *why,uint64_t ns) {
        const uint32_t n=++fenceN[5];
        if(n<=1024 && (n&(n-1))==0)
            IOLog("disp: icefb_fence: %s after %llu us: %u waits re-sampled the fence (%u re-samples), %u kept the previous frame, %u ended at the 250 ms cap, longest wait %u us (icefb_draintonow=0 / icegop_keepprev=0 off)\n",
                  why,ns/1000,fenceN[0],fenceN[1],fenceN[2],fenceN[3],fenceN[4]);
    }
    bool gpuFinished(const OriginalLegacySwapRequest *request) {
        copyFenceLate=false;
        uint32_t submitted=0,retired=0;
        if(!copyFenceTimer || !&native_adreno_fences || !native_adreno_fences(&submitted,&retired)){copyFenceFor=nullptr;return true;}
        const uint64_t now=mach_absolute_time();
        if(copyFenceFor!=request){copyFenceFor=request;copyFenceTarget=submitted;copyFenceSince=now;copyFenceWaited=false;copyFenceResampled=false;}
        uint64_t ns=0;absolutetime_to_nanoseconds(now-copyFenceSince,&ns);
        if(drainOn() && ns<16600000ull && int32_t(submitted-copyFenceTarget)>0) {
            copyFenceTarget=submitted;fenceN[1]++;
            if(!copyFenceResampled){copyFenceResampled=true;fenceN[0]++;if(fenceN[0]==1)fenceSay("first re-sample",ns);}
        }
        const bool back=int32_t(retired-copyFenceTarget)>=0;
        if(!back && ns<kCopyFenceLimitUs*1000){copyFenceWaited=true;copyFenceTimer->setTimeoutUS(200);return false;}
        if(!back && keepPrevOn() && ns<250000000ull) {
            if(!copyFenceKept){copyFenceKept=true;fenceN[2]++;fenceSay("fence 50 ms late: the previous frame stays",ns);}
            copyFenceWaited=true;copyFenceTimer->setTimeoutUS(200);return false;
        }
        if(!back && keepPrevOn())fenceN[3]++;
        if(uint32_t(ns/1000)>fenceN[4])fenceN[4]=uint32_t(ns/1000);
        copyFenceKept=false;
        if(copyFenceWaited){if(fake){dpf[kFkFenceWaits]++;dpf[kFkFenceWaitUs]+=uint32_t(ns/1000);}else{native_legacy_gpuwait[0]=native_legacy_gpuwait[0]+1;native_legacy_gpuwait[1]=native_legacy_gpuwait[1]+ns/1000;}}
        if(!back){copyFenceLate=fake;if(fake)dpf[kFkFenceTimeouts]++;else native_legacy_gpuwait[2]=native_legacy_gpuwait[2]+1;}
        copyFenceFor=nullptr;copyFenceWaited=false;
        return true;
    }
    // The GPU client reported its copy (status 0) or lost it. Success retires the swap like a finished copy; anything else uses the CPU copy.
    void finishGpuSwap(int status) {
        const OriginalLegacySwapRequest *request=gpuRequest;
        if(!request)return;
        gpuRequest=nullptr;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(vsyncOrder()){__asm__ volatile("dsb sy" ::: "memory");vo[5]++;}   // KIT3 G5: the copy's writes ordered before its done
#endif
        if(gpuRetired) {
            // The swap retired when the client took it; its copy ending only releases the next frame. A failed copy loses this frame
            // (the next one takes the CPU copy).
            gpuRetired=false;
            if(status==0)native_legacy_transfer_observed(kIOReturnSuccess,request,gpuLength);
            else {native_legacy_early_failures=native_legacy_early_failures+1;native_legacy_gpu_fallback_observed(status);gpuBypass=true;}
            transferred=false;kickSwapQueue();return;
        }
        if(status==0) {
            native_legacy_transfer_observed(kIOReturnSuccess,request,gpuLength);
            finishTransfer(request,true);return;
        }
        native_legacy_gpu_fallback_observed(status);
        transferred=false;gpuBypass=true;kickSwapQueue();
    }
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // S12-006 (14 Dec 2026), boot-arg icedisp_hwcur (built in =1; =0 off): the pointer on the DPU's cursor plane (bsd/dev/
    // hakios_iceland_dpu.c, which armed it only after its own census of the panel's mixers). Method: yzddmr6/onepluspad-2pro-macos
    // (BSD-2-Clause-Patent; written here): WindowServer gets two layers (MaxNumLayers=2: read once at login, so published only
    // when armed), layer 1 a BGRA glyph of 256 x 256 at most, no multi-plane RGB, no YUV, the cursor allowed over a scaled region;
    // a swap that updates layer 1 (and maybe layer 0) moves / changes / hides the plane; one that updates ONLY layer 1 is a
    // register write and retires at once (the desktop's frame is not redrawn). The glyph's pages are cleaned to the point of
    // coherency on every update (the display reads them through a non-cacheable SMMU window). A swap the cursor cannot take is
    // refused as before (WindowServer then draws the pointer itself). "disp: [CUR]" lines: the first layer-1 rectangles, then counts.
    static bool curWord() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icedisp_hwcur",&v,sizeof v);on=v!=0;}return on==1;}
    // S15 Y3 (14 Dec 2026): the cursor-motion rows of icedisp_hwcur (no word of their own: the plane is S12-006; yzddmr6 c2562cbb / 35c9531f / 04e241ee are
    // already carried by it: DMA4+DMA5 on the two mixers, MaxNumLayers 2, layer 1 up to 256x256, the YUV / multi-plane keys). Row "disp: [CUR] motion:" =
    // seconds in which the plane took updates, the desktop layer's flips in those seconds (flips per second = the fps of whatever animates under the
    // pointer, 120 at best) and the plane updates per second; closed on the vsync tick, first row at the first such second, then every 10th.
    uint64_t curWinAt;uint32_t curWinFlips,curWinPuts,curMotSec,curMotFlips,curMotPuts,curMotMin;   // no initializers
    void curWindow(uint64_t now) {
        if(!curArmed)return;
        if(!curWinAt){curWinAt=now;curWinFlips=native_legacy_direct[0];curWinPuts=curPut;return;}
        uint64_t ns=0;absolutetime_to_nanoseconds(now-curWinAt,&ns);
        if(ns<1000000000ull)return;
        const uint32_t flips=native_legacy_direct[0]-curWinFlips,puts=curPut-curWinPuts;
        if(puts) {
            curMotSec++;curMotFlips+=flips;curMotPuts+=puts;
            if(!curMotMin || flips<curMotMin)curMotMin=flips;
            if(curMotSec==1 || (curMotSec%10)==0)
                IOLog("disp: [CUR] motion: %u s with plane updates: desktop flips %u in the last one (mean %u/s, lowest second %u), plane updates %u in it (mean %u/s)\n",
                      curMotSec,flips,curMotFlips/curMotSec,curMotMin,puts,curMotPuts/curMotSec);
        }
        curWinAt=now;curWinFlips=native_legacy_direct[0];curWinPuts=curPut;
    }
    bool curArmed;OSObject *curSurface;IOMemoryDescriptor *curMemory;uint32_t curIova,curPut,curFail,curSaw;const OriginalLegacySwapRequest *curLast;unsigned curLastKind;   // no initializers
    bool curValid(const unsigned char *bytes,OSObject *surface) {
        if(!surface || !surface->metaCast("IOSurface"))return false;
        uint32_t s[4],t[4];memcpy(s,bytes+kRequestRect0+16,16);memcpy(t,bytes+kRequestRect1+16,16);
        IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);
        const uint64_t stride=native_legacy_surface_stride(surface);
        const bool ok=s[0]<16384 && s[1]<16384 && s[2]==t[2] && s[3]==t[3] && s[2] && s[2]<=256 && s[3] && s[3]<=256 && memory &&
            memory->metaCast("IOMemoryDescriptor") && memory->getLength()<=(2u<<20) &&
            nativeBgra(native_legacy_surface_format(surface),native_legacy_surface_planes(surface)) &&
            native_legacy_surface_width(surface)>=s[0]+s[2] && native_legacy_surface_height(surface)>=s[1]+s[3] &&
            native_legacy_surface_bounds(s[0]+s[2],s[1]+s[3],stride,native_legacy_surface_allocation(surface),memory->getLength());
        if(curSaw==0) {   // the yz layout (src +33, dst +97) is unverified here: the raw bytes once, so the first run shows if it is right
            uint32_t r[8];memcpy(r,bytes+33,16);memcpy(r+4,bytes+97,16);
            IOLog("disp: [CUR] raw layer-1 rects: +33 %08x %08x %08x %08x  +97 %08x %08x %08x %08x\n",r[0],r[1],r[2],r[3],r[4],r[5],r[6],r[7]);
        }
        // out of the panel (a rect that is not where the layout says): the plane is not armed from here on, layer 1 is refused
        const int32_t px=int32_t(t[0]),py=int32_t(t[1]);uint32_t pw=0,ph=0;getDisplayDimensions(&pw,&ph);
        if(ok && (px<-256 || py<-256 || px>=int32_t(pw)+256 || py>=int32_t(ph)+256 || s[0]>=pw || s[1]>=ph)) {
            IOLog("disp: [CUR] layer-1 rects out of the panel %ux%u (src %u,%u dst %d,%d): not armed, the pointer stays with WindowServer\n",
                pw,ph,s[0],s[1],px,py);
            curArmed=false;hakios_iceland_dpu_cursor_hide();
            return false;
        }
        if(curSaw++<6)IOLog("disp: [CUR] layer 1: src %u,%u %ux%u dst %d,%d %ux%u surface %ux%u fmt %08x stride %u: %s\n",s[0],s[1],s[2],s[3],
            int32_t(t[0]),int32_t(t[1]),t[2],t[3],unsigned(native_legacy_surface_width(surface)),unsigned(native_legacy_surface_height(surface)),
            unsigned(native_legacy_surface_format(surface)),unsigned(stride),ok?"taken":"refused");
        return ok;
    }
    // 0: not a cursor swap (the rules as before); 1: layer 0 with the cursor's state; 2: the cursor only
    unsigned curKind(const unsigned char *bytes,OSObject *const *surfaces) {
        if(!curArmed || surfaces[2] || surfaces[3])return 0;
        uint32_t m[3];memcpy(m,bytes+kRequestMasks,12);
        if(!(m[0]&2))return 0;
        if(((m[0]|m[1])&~0x8000000fu) || (m[1]&~m[0]))return 0;
        if((m[1]&2)?surfaces[1]!=nullptr:!curValid(bytes,surfaces[1]))return 0;
        for(unsigned o=kRequestOptions;o<=kRequestOptions+8;o+=4){uint32_t v;memcpy(&v,bytes+o,4);if(v)return 0;}
        if((m[0]&~2u)==0)return 2;
        return native_legacy_single_layer_state(m[0]&~2u,m[1]&~2u,m[2])?1:0;
    }
    void curDrop() {
        hakios_iceland_dpu_cursor_hide();
        if(curMemory){curMemory->complete();OSSafeReleaseNULL(curMemory);}
        OSSafeReleaseNULL(curSurface);
    }
    void curShow(const unsigned char *bytes,OSObject *surface) {
        uint32_t s[4],t[4];memcpy(s,bytes+kRequestRect0+16,16);memcpy(t,bytes+kRequestRect1+16,16);
        IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);
        const uint64_t stride=native_legacy_surface_stride(surface);
        if(!memory || !directPages)return;
        const bool fresh=surface!=curSurface || memory!=curMemory;
        if(fresh && memory->prepare()!=kIOReturnSuccess){curFail++;return;}
        unsigned count=0;bool ok=true;
        SegWalk walk(memory);   // S13-004
        for(IOByteCount offset=0;offset<memory->getLength() && ok;) {
            IOByteCount length=0;
            const addr64_t pa=walk.seg(offset,&length);
            if(!pa || (pa&0xfff) || !length){ok=false;break;}
            for(IOByteCount at=0;at<length && offset+at<memory->getLength();at+=4096) {
                if(count>=512){ok=false;break;}
                directPages[count++]=pa+at;
            }
            offset+=length;
        }
        // the glyph's rows to the point of coherency, every update (the SMMU window is non-cacheable)
        const uint64_t bytesUsed=uint64_t(s[1]+s[3])*stride;
        for(unsigned i=0;ok && i<count && uint64_t(i)*4096<bytesUsed;++i)flush_dcache64(directPages[i],4096,true);
        __asm__ volatile("dsb sy" ::: "memory");
        if(fresh) {
            const uint32_t iova=ok?hakios_iceland_dpu_cursor_map(directPages,count):0;
            if(!iova){memory->complete();curFail++;return;}
            surface->retain();memory->retain();
            if(curMemory)curMemory->complete();
            OSSafeReleaseNULL(curMemory);OSSafeReleaseNULL(curSurface);
            curSurface=surface;curMemory=memory;curIova=iova;
        }
        if(hakios_iceland_dpu_cursor_put(curIova,uint32_t(stride),s[0],s[1],s[2],s[3],int32_t(t[0]),int32_t(t[1])))curPut++;
        else curFail++;
        if(curPut==1 || (curPut%2000)==0)IOLog("disp: [CUR] %u cursor updates on the plane, %u not taken\n",curPut,curFail);
    }
    // kickOnce: the cursor's part of the head swap (once per swap). 0: nothing; 1: layer 0 follows; 2: the cursor was all it had
    unsigned curApply(const OriginalLegacySwapRequest *request) {
        if(request==curLast)return curLastKind;
        curLast=request;curLastKind=0;
        auto bytes=reinterpret_cast<const unsigned char *>(request);
        uint32_t m[3];memcpy(m,bytes+kRequestMasks,12);
        if(!(m[0]&2))return 0;
        OSObject *surfaces[4]={};memcpy(surfaces,bytes+kRequestSurfaces,sizeof(surfaces));
        if((m[1]&2) || !surfaces[1])curDrop();else curShow(bytes,surfaces[1]);
        return curLastKind=(m[0]&~2u)?1:2;
    }
    void curPublish() {
        // the layer contract, read once at login: published only now that the plane is armed
        OSDictionary *layers=OSDictionary::withCapacity(1);
        OSNumber *count=OSNumber::withNumber(2ULL,32);
        if(layers && count && layers->setObject("MaxNumLayers",count))setProperty("IOMFBNumLayers",layers);
        OSSafeReleaseNULL(count);OSSafeReleaseNULL(layers);
        setProperty("IOMFBRGBMultiPlaneSupportKey",false);setProperty("IOMFBYUVSupportKey",false);setProperty("IOMFBRGBSupportsCursorOnSCLregionKey",true);
        IOLog("disp: [CUR] icedisp_hwcur=1: the cursor plane is armed: MaxNumLayers 2, layer 1 up to 256x256 BGRA\n");
    }
#endif
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // S12-013 (14 Dec 2026), boot-arg icedisp_swwait (built in =1, icedisp_swwait=0 off): MEASURE ONLY, nothing here changes a decision.
    // The framebuffer swap-wait selector (the wait for a swap to show; flag bit 31 = poll) is Apple's own family code
    // (swap_wait_gated, see cancelSwapsAfterTimeout below), so there is no handler here to answer a poll early. What this driver
    // controls is when a swap counts as shown (retireSwap), so this measures how long a client that waits for a swap would sleep: the
    // time from validateSwap to the swap's retirement, in buckets (0-2, 2-4, 4-8.3, 8.3-16.7, 16.7-33, over 33 ms), and how many swaps
    // were submitted while another was still in flight (a waiter exists only then). One "disp: [SW]" line every 10 s. Method: NMattyy/
    // IOS-veux 0c6fdf072b patches/0048 measured 1935 polls a minute at 4 ms each; no code taken (MIT, the counters are ours).
    static bool swwOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icedisp_swwait",&v,sizeof v);on=v!=0;}return on==1;}
    uint32_t swwB[6],swwN,swwMax,swwOver,swwDepth;uint64_t swwSum,swwAt;   // no initializers (see validatedAt)
    void swwSubmit() {
        if(fake || !swwOn())return;
        const unsigned depth=validatedCount();
        if(depth){swwOver++;swwDepth+=depth;}
    }
    void swwRetire(const OriginalLegacySwapRequest *request) {
        if(fake || !swwOn())return;
        const uint64_t us=sinceValidated(request),now=mach_absolute_time();
        if(us){
            static const uint32_t edge[5]={2000,4000,8333,16667,33333};
            unsigned b=0;while(b<5 && us>=edge[b])b++;
            swwB[b]++;swwN++;swwSum+=us;if(us>swwMax)swwMax=uint32_t(us>0xffffffffull?0xffffffffull:us);
        }
        uint64_t ns=0;
        if(swwAt)absolutetime_to_nanoseconds(now-swwAt,&ns);
        else swwAt=now;
        if(!ns || ns<10000000000ull)return;
        IOLog("disp: [SW] %u s: swaps %u, validate-to-retire mean %u max %u us; <2 %u <4 %u <8.3 %u <16.7 %u <33 %u more %u ms; submitted with another in flight %u (depth sum %u)\n",
              unsigned(ns/1000000000ull),swwN,swwN?uint32_t(swwSum/swwN):0,swwMax,swwB[0],swwB[1],swwB[2],swwB[3],swwB[4],swwB[5],swwOver,swwDepth);
        bzero(swwB,sizeof(swwB));swwN=swwMax=swwOver=swwDepth=0;swwSum=0;swwAt=now;
    }
#endif
    // Hands the pending head to the unchanged family's completion. Leaves transferred alone: the callers decide when the next frame may go.
    bool retireSwap(const OriginalLegacySwapRequest *request,bool force) {
        static int64_t retireArg=-1,presentArg=-1;   // CHK D5
        const unsigned retire=argOnce(retireArg,"offline-legacy-retire",0),cpuPresent=argOnce(presentArg,"offline-legacy-cpu-present",0);
        if(!(retire==1 || cpuPresent==1 || force))return false;
        if(!activateOnlyPendingSwap(request)) {
            if(dmWord()){dmStat[2]++;dmLine("a completion for a swap that is not the head was refused");}   // P3-3: nothing else completed in its place
            return false;
        }
        if(dmWord()){dmStat[1]++;if(dmStat[1]==1)dmLine("first swap completed by its own ID");}   // P3-3
        stat(11);note(6,-1,request);
        hakios_ft_disp(5,request,0);   // FT1: retired
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        swwRetire(request);            // S12-013: the swap's validate-to-retire time (measure only)
        curLast=nullptr;               // S12-006: the next swap at this address is a new swap
#endif
        removeValidated(request);
        IOMobileFramebufferLegacy::completeCurrentSwap();
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        tpEstFromCompletion(mach_absolute_time());   // KERNB Task3 icetp: a confirmed completion feeds the period estimator (P3-2: unless icetp_vbl=1 has a fresh hardware edge)
#endif
        native_legacy_retirement_observed(this);
        return true;
    }
    // Separately gated retirement after a real scanout store, shared by copied and blank frames.
    void finishTransfer(const OriginalLegacySwapRequest *request,bool force=false) {
        // Only after the real copy and store barrier: select the actual pending head and let the unchanged family release it and wake
        // waiters. This reports memory scanout completion, not a panel vblank or hardware fence.
        if(!retireSwap(request,force)) {
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            // S12-022 (icedisp_unstick, built in 1; =0 off). A forced retirement the family refuses because the swap is no longer at
            // its queue's head (cancelled, or the head moved on) left transferred set for good: every later swap was refused ([2] of
            // the swap counts) and the picture froze. Method: GopFramebuffer c840874 (retireSwap false left transferred = true;
            // BSD-2-Clause-Patent), checked against our own paths: nothing else in flight (no latch, no GPU copy) and not the head.
            if(force && transferred && !latchRequest && !gpuRequest && unstickOn() && pendingSwapRequest()!=request) {
                transferred=false;removeValidated(request);
                unstuck++;
                if(unstuck<=4)IOLog("disp: icedisp_unstick=1: a swap the queue no longer has at its head was let go (%u so far); the next swap is not refused\n",unstuck);
                kickSwapQueue();
            } else if(!force && transferred && !latchRequest && !gpuRequest && retfixOn() && pendingSwapRequest()!=request) {
                // S16-K1 LF-10, icedisp_retfix (code default 1, =0 off): the same rule for the copy path's unforced retirement (the
                // three finishTransfer(request) calls of the CPU copy). A refusal because the swap is no longer the queue's head left
                // `transferred` set and every later swap refused (a stuck flip); it is cleared, the swap forgotten and the head kicked.
                // Not for a refusal by policy (offline-legacy-retire=0: the swap IS the head). Method: GopFramebuffer PR #16 33e1ccbd
                // (open), huanmeng 62114c0 (2-layer freeze), BSD-2-Clause-Patent; extends our pipeAhead rule. Said 4 times.
                transferred=false;removeValidated(request);
                if(retfixCount++<4)IOLog("disp: icedisp_retfix=1: a copy-path retirement refused (the swap is not the queue's head, %u so far): the next swap is not refused\n",retfixCount);
                kickSwapQueue();
            } else if(retirefixOn() && retireByPolicy(force) && transferred && !latchRequest && !gpuRequest) {
                // INST18WA D-RETIRE, icefb_retirefix=1 (code default 0): UniXNU/GopFramebuffer PR #16 33e1ccb (BSD-2-Clause-Patent; method
                // only, written here). The two rules above act only when the swap is no longer the queue's head. A retirement the family
                // refuses while the swap still IS the head (or the queue is empty) was left `transferred` for good too: every later swap
                // was refused. As 33e1ccb's finishTransfer / latchTick branches: the swap is forgotten, `transferred` cleared, and the head
                // kicked only if it is another swap (kicking the same head again would run the refused retirement in a loop). Not for a
                // refusal by policy (retirement off by boot-arg: the single-frame latch is kept) nor with a latch / GPU copy in flight.
                // 33e1ccb's timedKickDeferred and snapshotPin endAction have no counterpart in this tree; pipeAhead's retirement (REQUEST at
                // its latch) keeps `transferred` on purpose, NEXT being in flight, and is not touched.
                const OriginalLegacySwapRequest *head=pendingSwapRequest();
                transferred=false;removeValidated(request);
                fixCount++;if(head==request)fixHead++;
                if(fixLines++<4)IOLog("disp: icefb_retirefix=1: a failed retirement no longer holds the display (%u recovered, %u with the swap still the head)\n",fixCount,fixHead);
                if(head && head!=request)kickSwapQueue();
            }
#endif
            return;
        }
        // The unchanged family has retired this generation and released its current reference. Permit the next independently validated
        // single pending frame. Keep the latch set while completion can reenter this method, and whenever retirement remains disabled.
        transferred=false;
        kickSwapQueue();
    }
#if defined(NATIVE_LEGACY_CANCEL_SWAPS) && NATIVE_LEGACY_CANCEL_SWAPS
    // swap_wait_gated gives up on a swap that has not completed in 5 s ("CommandWake didn't happen even after 5 seconds ... cancelling
    // swaps") and calls this first, then cancels its own queue. Forget the swaps this class tracks: a GPU copy that ends later finds no
    // request (finishGpuSwap), a request the family cancelled is no longer its queue's head, so nothing completes twice and the next
    // frame is not held behind the cancelled one. The family only logs the result; the slot used to be a guard that panicked.
    bool cancelSwapsAfterTimeout() override {
        native_legacy_swap_timeouts=native_legacy_swap_timeouts+1;
        if(fenceTimer)fenceTimer->cancelTimeout();
        fenceFor=nullptr;fenceTarget=0;fenceSince=0;fenceCaptured=false;fenceSlow=false;fenceLate=false;traceGpuComplete=false;
        forgetCopyFence();
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(monTimer)monTimer->cancelTimeout();
        monFor=monReq=monKeep=nullptr;monNext=0;monFlip=0;   // P123-88B (its slot stays among those that may be on the screen)
#endif
        // The swaps this class tracks are forgotten, with the source sizes the scaled copy would read for them.
        for(unsigned i=0;i<8;++i){validated[i]=nullptr;scaledWidth[i]=0;scaledHeight[i]=0;}
        gpuRequest=nullptr;gpuRetired=false;transferred=false;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // macOS names this slot are_timings_enabled: disp_has_no_clients_gated reprograms the display with a dummy swap when it is
        // true. The virtual-machine display answers false, as a display with no timing generator does.
        return false;
#else
        return true;
#endif
    }
#endif
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    // macOS: the family calls this slot (notify_swap_done_gated) as the current swap completes. Its swap info goes to the clients
    // that asked for it (swap_info_notify_dispatch_gated, which calls doSwapInfoNotify per request) unless notifications are held,
    // then the held ones go first. Layout and words as the virtual-machine display fills them: swap ID, then the family's swap time,
    // 0, and the swap's two completion words.
    struct SwapInfo {uint32_t swapID,pad;uint64_t words[5];};
    static_assert(sizeof(SwapInfo)==48,"IOMobileFramebufferLegacy::SwapInfoBlob");
    static constexpr unsigned kSwapInfoRing=6;
    SwapInfo swapInfo[kSwapInfoRing];   // no initializers: IOKit objects are allocated zeroed (see validatedAt)
    unsigned swapInfoRead,swapInfoWrite;
    IOReturn collectCompletionReports(uint32_t swapID,void *,uint32_t *,uint32_t) override {
        auto self=reinterpret_cast<unsigned char *>(this);
        const unsigned char *swap=nullptr;memcpy(&swap,self+kLegacyCurrentSwap,sizeof(swap));
        uint32_t dropped=0;
        if(swap)memcpy(&dropped,swap+kRequestDropReasons,4);
        if(!swap || dropped)return kIOReturnUnsupported;
        // PERF11A rank8: PR #14's release notification, behind icetp on (default since EN11A; icetp=0 off; see tpEstOn; GopFramebuffer PR #14's
        // BSD notify shape, re-implemented here on our completion point): this swap's buffer is retiring now,
        // so clients subscribed to relbufinfo learn of the release without polling. Times are mach_absolute_time
        // at the completion (both words, as PR #14 sends them); the fake displays are not notified.
        if(swapID && !fake && tpEstOn()) {
            const uint64_t nowAbs=mach_absolute_time();
            const IOReturn relbuf=native_legacy_relbufinfo_notify_dispatch(this,swapID,nowAbs,nowAbs);
            if(relbuf==kIOReturnSuccess) {
                if(tpRelbufStat[0]++==0)IOLog("disp: icetp: relbufinfo notify: first swap %u released (SupportRelbufInfoCb=1)\n",swapID);
            } else if(tpRelbufStat[1]++<4) {
                IOLog("disp: icetp: relbufinfo notify swap %u -> %#x (%u failures so far)\n",swapID,(unsigned)relbuf,tpRelbufStat[1]);
            }
        }
        SwapInfo &info=swapInfo[swapInfoWrite];
        info={};info.swapID=swapID;
        memcpy(&info.words[0],self+kLegacySwapInfoTime,8);
        // The family's swap time is the time of its last vblank, which only a platform's vblank handler writes: it stays 0 here. With
        // the refresh tick running (vsync=), the last tick is that time.
        if(vsyncStamp)info.words[0]=vsyncStamp;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // S11-006 / S14 item 1, boot-arg icefb_truetime (built in 1; icefb_truetime=0 = the stamp above, the last vsync tick, as before): the
        // swap time handed to the family's swap-info clients (and to icefb_finfo's key, which stays default-off and was NOT turned on by
        // this word) is the time of the swap's TRUE completion (this call: the latch of the direct path / the end of the copy), in the same
        // continuous-time units, not the older vblank stamp, so a frame that completed late reports its late time. Method: LLM-Docs C2
        // (facts only): record the swap time at true completion. The stamp's lead over the old one is counted ("disp: icefb_time:" at the 1st, 2nd, 4th ...
        // swap: mean and max in us). It only moves forward: a completion earlier than the last tick keeps the tick.
        {
            static int ttOn=-1;if(ttOn<0){unsigned v=1;PE_parse_boot_argn("icefb_truetime",&v,sizeof v);ttOn=v!=0;}
            if(ttOn==1 && !fake && vsyncStamp) {   // only where the tick's stamp was in words[0] (before the first tick there is none to improve)
                const uint64_t cont=mach_continuous_time();
                const uint64_t old=info.words[0];
                uint64_t ns=0;
                if(cont>old)absolutetime_to_nanoseconds(cont-old,&ns);
                if(cont>old && ns<1000000000ull) {   // a stamp older than 1 s is a stale tick, not a completion time: left as it was
                    info.words[0]=cont;
                    const uint32_t us=uint32_t(ns/1000);
                    ttStat[1]+=us;if(us>ttStat[2])ttStat[2]=us;
                }
                const uint32_t n=++ttStat[0];
                if(n<=4096 && (n&(n-1))==0)
                    IOLog("disp: icefb_time: %u swaps stamped at true completion, mean %u us after the old vblank stamp (max %u us) (icefb_truetime=0 off)\n",n,ttStat[1]/n,ttStat[2]);
            }
        }
#endif
        memcpy(&info.words[2],swap+kRequestSwapInfoA,8);
        uint32_t second=0;memcpy(&second,swap+kRequestSwapInfoB,4);info.words[3]=second;
        uint16_t held=0;memcpy(&held,self+kLegacySwapInfoHeld,2);
        if(held){swapInfoWrite=(swapInfoWrite+1)%kSwapInfoRing;return kIOReturnSuccess;}
        for(;swapInfoRead!=swapInfoWrite;swapInfoRead=(swapInfoRead+1)%kSwapInfoRing)native_legacy_swap_info_dispatch(this,&swapInfo[swapInfoRead]);
        native_legacy_swap_info_dispatch(this,&info);
        return kIOReturnSuccess;
    }
    // The client's async result: the mask, the swap ID and each word the mask asks for (word 1 is the time since its previous
    // notification), as 64-bit values or, with mask bit 31, 32-bit halves; at most 12 values.
    IOReturn doSwapInfoNotify(void *request,const void *blob) override {
        auto r=static_cast<unsigned char *>(request);
        auto info=static_cast<const SwapInfo *>(blob);
        uint32_t mask=0;memcpy(&mask,r+kNotifyMask,4);
        uint64_t last=0;memcpy(&last,r+kNotifyLastTime,8);
        io_user_reference_t args[12]={mask,info->swapID};
        unsigned count=2;
        for(unsigned word=0;word<5;++word) {
            if(!(mask>>word&1))continue;
            const uint64_t value=word==1?info->words[0]-last:info->words[word];
            const unsigned need=mask>>31?2:1;
            if(count+need>12){IOLog("IOMFB Packer put: ran out of space\n");continue;}
            if(need==2){args[count++]=uint32_t(value);args[count++]=value>>32;}
            else args[count++]=value;
        }
        // KERNB Task3 (9 Dec): a zero presentation time (no tick stamp yet) must not clobber the last time: the
        // next delta would read as the whole continuous uptime. Upstream GopFramebuffer 3aa8f891 guards the
        // same store (BSD-2-Clause-Patent); written here on our words[0]. The QEMU crash loop of Nov (bars
        // all1nf/k2on on 642f4b8/48c768c) did NOT reproduce on gain9 in the gain9-bar configuration (KERNB bar,
        // 9 Dec: finfo engaged at 320 s, WindowServer alive to settle), so icefb_finfo stays default-off and
        // this guard is hardening for the pre-tick stamp, not a claimed fix.
        if(info->words[0])memcpy(r+kNotifyLastTime,&info->words[0],8);
        return nativeSendAsyncResult(reinterpret_cast<io_user_reference_t *>(r+kNotifyAsyncReference),kIOReturnSuccess,args,count,
                                     kIOUserNotifyOptionCanDrop);
    }
    // Swap info notifications (type 3) keep their word mask in the request; the display has no other notification type.
    IOReturn setNotifyTagMaskGated(uint32_t type,void *request,uint32_t mask) override {
        if(type!=3)return kIOReturnBadArgument;
        memcpy(static_cast<unsigned char *>(request)+kNotifyMask,&mask,4);return kIOReturnSuccess;
    }
    // K2 E-3 (wave 1129b), boot-arg icefb_finfo=1 (default 0: the family's answer, today's behaviour). GopFramebuffer
    // a5bb76c1 + 3aa8f891 and UniXNU-sheng 22aa79e1 (BSD-2-Clause-Patent), ours written for this tree: the family's slot
    // 461 (finfo_support_io_shared_queue) answers true, so the type-3 (FrameInfo / SwapInfo) subscription skips
    // setAsyncReference64() and kNotifyAsyncReference stays zero: doSwapInfoNotify then sends to nobody. Classic
    // OSAsyncReference64 is the only type-3 transport this display has, so with the word: slot 461 says false, selector 74
    // (supportedFrameInfo) offers the three keys doSwapInfoNotify fills, and an unsubscribe clears the mask and last time.
    // Lines "icefb: finfo:" (the first of each, then counts in native_legacy_finfo_stats).
    static bool finfoEnabled() {
        static int cached=-1;
        if(cached<0){uint32_t v=0;PE_parse_boot_argn("icefb_finfo",&v,sizeof(v));cached=v!=0?1:0;}
        return cached!=0;
    }
    bool finfoSupportIOSharedQueue() override {
        if(!finfoEnabled())return IOMobileFramebufferLegacy::finfoSupportIOSharedQueue();
        native_legacy_finfo_stats[0]=native_legacy_finfo_stats[0]+1;
        if(native_legacy_finfo_stats[0]==1)
            IOLog("icefb: finfo: slot 461 answers false (the family's would be %d): type-3 subscriptions get setAsyncReference64 "
                  "(icefb_finfo=1)\n",IOMobileFramebufferLegacy::finfoSupportIOSharedQueue()?1:0);
        return false;
    }
    // No factory calibration or CRC on a GOP scanout.
    IOReturn factoryPortal(void *,task_t) override {return kIOReturnUnsupported;}
    IOReturn executeFactoryConfigurations() override {return kIOReturnUnsupported;}
    IOReturn setFrameInfoNotificationState(void *request,bool enable) override {
        if(finfoEnabled() && !enable && request) {
            auto r=static_cast<unsigned char *>(request);
            const uint32_t zeroMask=0;const uint64_t zeroTime=0;
            memcpy(r+kNotifyMask,&zeroMask,4);memcpy(r+kNotifyLastTime,&zeroTime,8);
            native_legacy_finfo_stats[2]=native_legacy_finfo_stats[2]+1;
            if(native_legacy_finfo_stats[2]==1)IOLog("icefb: finfo: unsubscribe: mask and last time cleared (icefb_finfo=1)\n");
        }
        return kIOReturnSuccess;
    }
    IOReturn notifyCrcReady(uint32_t) override {return kIOReturnSuccess;}
#else
    IOReturn collectCompletionReports(uint32_t,void *,uint32_t *count,uint32_t) override {
        // The original completion helper passes null optional outputs and
        // ignores this IOReturn. GOP exposes no hardware completion telemetry.
        if(count)*count=0;
        return kIOReturnUnsupported;
    }
#endif
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    bool consoleReleased=false;
#endif
    // iceland w6-disp2, boot-arg icedisp_scaler=1 (default 0: as before): a swap whose source is not the panel is accepted and the copy
    // scales it. SkyLight synthesises "looks like" sizes around the native timing (CD-MODES Q3) and the compositor then renders that
    // backing size, so such a swap is what a scaled mode presents; without this it was refused here and the screen froze on the last
    // frame. The geometry line is said for this boot-arg alone.
    static bool scalerOn() {static int on=-1;if(on<0){unsigned value=0;PE_parse_boot_argn("icedisp_scaler",&value,sizeof(value));on=value==1;}return on==1;}
    // DISP3 kit 1 (8 Dec, owner yes), boot-arg icedpo_mirror=1 (built in; =0 on a line: as before): the DP-out display takes
    // WindowServer's scaled and letterboxed swaps, the frames a mirror set presents on its slave display. macOS can only show a
    // mirror set whose displays share no mode (the panel 3392x2400 is 1.41:1, a monitor 16:9) by scaling the master's picture
    // into a rectangle of the slave's mode; a swap whose source or target is not the display's whole size was refused here
    // (reason 3: SURV8 MIRROR-EXTENDED.md 1), so Mirror Displays showed the panel only. Method: Linux's software mirror on this
    // SoC (drm/msm: no DSI + DP hardware clone, the compositor renders each CRTC at its own mode and scaling; GPL, facts only,
    // dpu_crtc.c:1077-1154) and our own icedisp_scaler (w6-disp2): the CPU copy scales the source into the target rectangle,
    // the rest of the buffer black, written once per geometry (fillBars), not every frame. Sheng has no second display and no
    // scaler (UniXNU-sheng, all branches, SURV8 3). IOMFBScalingLimits then says 1/4 .. 4 for DP-out, as the panel's does.
    static bool dpoMirrorOn() {static int on=-1;if(on<0){unsigned v=0;PE_parse_boot_argn("icedpo_mirror",&v,sizeof v);on=v==1;}return on==1;}
    // DISP3 kit 2 (8 Dec), boot-arg icedisp_mirror=1 (built in; =0 on a line: as before): the same on the panel, for a mirror
    // set whose master is the external display (macOS "optimise for" it): the panel then gets the monitor's picture scaled and
    // letterboxed. It takes icedisp_scaler's plainly scaled swaps too (a "looks like" size's backing store), which are refused
    // without that word. The direct pipes keep the unscaled frames; a scaled frame takes the copy into the panel's memory
    // (kickOnce: never the pipes, never the GPU client), as icedisp_scaler's do. Same method as kit 1 (Linux software mirror,
    // facts; our w6-disp2 scaler); sheng's GopFramebuffer has no scaler and no mirror.
    static bool panelMirrorOn() {static int on=-1;if(on<0){unsigned v=0;PE_parse_boot_argn("icedisp_mirror",&v,sizeof v);on=v==1;}return on==1;}
    bool letterOn() const {return fake?(fakeMode==4 && dpoMirrorOn()):(primary && panelMirrorOn());}
    bool scaleOn() const {return scalerOn() || (!fake && primary && panelMirrorOn());}
    bool geometryWanted() const {return scalerOn() || letterOn();}
    // DISP3 kit 1: a letterboxed (or plainly scaled) presentation: any source rectangle, any target rectangle inside the display,
    // each axis scaled between 1/4 and 4 (scaleRows' range), the request's dimensions the display's or the source's. The aspect
    // is not asked: macOS keeps it by the target it chooses. R: sx, sy, dx, dy, dw, dh. The caller bounds the surface by sx + sw,
    // sy + sh.
    static bool letterGeometry(const uint32_t source[4],const uint32_t target[4],uint32_t dimsWidth,uint32_t dimsHeight,
                               uint32_t displayWidth,uint32_t displayHeight,uint32_t r[6]) {
        const uint32_t sx=source[0],sy=source[1],sw=source[2],sh=source[3],dx=target[0],dy=target[1],dw=target[2],dh=target[3];
        if(!sw || !sh || !dw || !dh || sw>16384 || sh>16384 || sx>16384 || sy>16384)return false;
        if((uint64_t)dx+dw>displayWidth || (uint64_t)dy+dh>displayHeight)return false;
        if(!(dimsWidth==displayWidth && dimsHeight==displayHeight) && !(dimsWidth==sw && dimsHeight==sh) &&
           !(dimsWidth==sx+sw && dimsHeight==sy+sh))return false;
        if((uint64_t)sw>(uint64_t)dw*4 || (uint64_t)dw>(uint64_t)sw*4 || (uint64_t)sh>(uint64_t)dh*4 || (uint64_t)dh>(uint64_t)sh*4)return false;
        r[0]=sx;r[1]=sy;r[2]=dx;r[3]=dy;r[4]=dw;r[5]=dh;
        return true;
    }
    // iceland w6-disp2: whether a swap asks for a scaled presentation, and with which source size. A source rectangle at the origin;
    // the destination the whole panel or the source rectangle itself; the request's dimensions the panel's or the source's; each side
    // between a quarter and four times the panel's; the aspect within 1% (|sw*panelH - sh*panelW| * 100 <= sw*panelH). Nothing about
    // the surface is checked here: the caller bounds it with these sizes.
    static bool scaledGeometry(const uint32_t source[4],const uint32_t target[4],uint32_t dimsWidth,uint32_t dimsHeight,
                               uint32_t panelWidth,uint32_t panelHeight,uint32_t *width,uint32_t *height) {
        const uint32_t sw=source[2],sh=source[3];
        if(!sw || !sh || source[0] || source[1] || sw>16384 || sh>16384)return false;
        const bool wholeTarget=target[0]==0 && target[1]==0 && target[2]==panelWidth && target[3]==panelHeight;
        const bool sameTarget=target[0]==source[0] && target[1]==source[1] && target[2]==sw && target[3]==sh;
        if(!wholeTarget && !sameTarget)return false;
        if(!(dimsWidth==panelWidth && dimsHeight==panelHeight) && !(dimsWidth==sw && dimsHeight==sh))return false;
        if((uint64_t)sw*4<panelWidth || (uint64_t)panelWidth*4<sw)return false;
        if((uint64_t)sh*4<panelHeight || (uint64_t)panelHeight*4<sh)return false;
        const uint64_t wanted=(uint64_t)sw*panelHeight,have=(uint64_t)sh*panelWidth;
        const uint64_t difference=wanted>have?wanted-have:have-wanted;
        if(difference*100>wanted)return false;
        *width=sw;*height=sh;
        return true;
    }
    // S16-K7 / S15-03 census (SURV15 FINDINGS, L1-03), icecensus3 (built in on; icecensus3=0 off): LOG ONLY. The GPU-late
    // "heavy" boots doubled WindowServer's work per frame; before judging a word the mode has to be classified. Method (not
    // code): yzddmr6/onepluspad-2pro-macos PR 130 (decoded swap-layer telemetry: layer-mask histogram, layer-0 geometry /
    // format), BSD-2-Clause-Patent. Ours: every 10 s one line "disp: census: swaps ..." with the swaps validateSwap saw on the
    // main panel in that window (accepted or not), the number of enabled layers (updated and not disabled, bits 0..3) and the
    // layer-mask histogram, background-layer (bit 31) swaps, and the surface-slot fill. Values: our requests only (the family's
    // masks at kRequestMasks); the rest of the S15-03 census (ring, imports) is in bsd/dev/hakios_iceland_gpu.c.
    void swapCensus(const unsigned char *bytes,bool accepted) {
        static uint32_t swaps,accept,layerHist[5],maskHist[16],bgSwaps,surfHist[5];
        static uint64_t windowStart;
        uint32_t m[2]={};memcpy(m,bytes+kRequestMasks,8);
        OSObject *surfaces[4]={};memcpy(surfaces,bytes+kRequestSurfaces,sizeof(surfaces));
        const uint32_t enabled=m[0]&~m[1]&0xf;
        unsigned filled=0;for(unsigned i=0;i<4;++i)if(surfaces[i])++filled;
        const uint64_t now=nowUs();
        if(!windowStart)windowStart=now;
        ++swaps;if(accepted)++accept;
        ++layerHist[__builtin_popcount(enabled)];++maskHist[enabled];++surfHist[filled];
        if((m[0]&0x80000000u))++bgSwaps;
        if(now-windowStart<10000000)return;
        char masks[16*14+1];int at=0;masks[0]=0;
        for(unsigned i=0;i<16;++i)if(maskHist[i])at+=snprintf(masks+at,sizeof(masks)-at," %#x:%u",i,maskHist[i]);
        IOLog("disp: census: %u swaps in %llu ms (%u accepted); enabled layers 0:%u 1:%u 2:%u 3:%u 4:%u; enabled-mask histogram%s; "
              "background-layer swaps %u; surface slots filled 0:%u 1:%u 2:%u 3:%u 4:%u (icecensus3=0 off)\n",
              swaps,(unsigned long long)((now-windowStart)/1000),accept,layerHist[0],layerHist[1],layerHist[2],layerHist[3],layerHist[4],
              masks,bgSwaps,surfHist[0],surfHist[1],surfHist[2],surfHist[3],surfHist[4]);
        swaps=accept=bgSwaps=0;bzero(layerHist,sizeof(layerHist));bzero(maskHist,sizeof(maskHist));bzero(surfHist,sizeof(surfHist));
        windowStart=now;
    }
    static bool censusOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icecensus3",&v,sizeof v);on=v!=0;}return on==1;}
    bool validateSwap(const OriginalLegacySwapRequest *request) override {
        // Qualified original request fields are packed; use memcpy for each
        // access. Accept only one full-frame, untransformed, nonplanar BGRA
        // surface with real original backing memory. No generic capability
        // or success is supplied for other layer/format/geometry contracts.
        auto bytes=reinterpret_cast<const unsigned char *>(request);
        auto word=[&](unsigned offset){uint32_t value=0;memcpy(&value,bytes+offset,4);return value;};
        OSObject *surface=nullptr;unsigned reason=1;bool accepted=false;
        // iceland w6-disp2, icedisp_scaler=1: the accepted scaled swap's source size, recorded once accepted (named apart from the members).
        uint32_t scaledSourceWidth=0,scaledSourceHeight=0;
        uint32_t letterR[6]={};   // DISP3 kit 1 / 2: a letterboxed swap's sx, sy, dx, dy, dw, dh (dw 0: none)
        static int64_t validateArg=-1;const unsigned enabled=argOnce(validateArg,"offline-legacy-validate",0);   // CHK D5
        if(enabled==1 && logicalPM && scans() && bootMapping && request) {
            reason=2;OSObject *surfaces[4]={};memcpy(surfaces,bytes+kRequestSurfaces,sizeof(surfaces));surface=surfaces[0];
            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            const unsigned cursorKind=curKind(bytes,surfaces);   // S12-006: 0 none, 1 layer 0 + the cursor's state, 2 the cursor only
#else
            const unsigned cursorKind=0;
#endif
            if(cursorKind==2){reason=0;accepted=true;}
            else if(surface && surface->metaCast("IOSurface") && (!surfaces[1] || cursorKind==1) && !surfaces[2] && !surfaces[3] &&
               native_legacy_single_layer_state(cursorKind==1?word(kRequestMasks)&~2u:word(kRequestMasks),cursorKind==1?word(kRequestMasks+4)&~2u:word(kRequestMasks+4),word(kRequestMasks+8))) {
                reason=3;
                uint32_t source[4]={},target[4]={};
                memcpy(source,bytes+kRequestRect0,sizeof(source));memcpy(target,bytes+kRequestRect1,sizeof(target));
                const bool plain=source[0]==0 && source[1]==0 && source[2]==width && source[3]==height &&
                                 target[0]==0 && target[1]==0 && target[2]==width && target[3]==height;
                const bool dims=word(kRequestDims)==width && word(kRequestDims+4)==height;
                bool options=true;for(unsigned offset=kRequestOptions;offset<=kRequestOptions+8;offset+=4)options=options && word(offset)==0;
                // iceland w6-disp2, icedisp_scaler=1: a scaled swap (scaledGeometry above) is taken as well; the copy scales it.
                const bool scaled=!plain && scaleOn() && width && height && options &&   // DISP3 kit 2: or icedisp_mirror (panel)
                    scaledGeometry(source,target,word(kRequestDims),word(kRequestDims+4),width,height,&scaledSourceWidth,&scaledSourceHeight);
                // DISP3 kit 1 / 2: a letterboxed (or otherwise scaled) mirror frame, with icedpo_mirror / icedisp_mirror
                const bool letter=!plain && !scaled && letterOn() && width && height && options &&
                    letterGeometry(source,target,word(kRequestDims),word(kRequestDims+4),width,height,letterR);
                if(letter){scaledSourceWidth=source[2];scaledSourceHeight=source[3];}
                const bool geometryOk=(plain && dims) || scaled || letter;
                // iceland w6-disp2: a swap the compositor asks for at another size, refused here only for that, is said (the first
                // eight); the line exists only for a run that asked for this feature's switch (DISP3: or for a mirror word).
                if(!geometryOk && options && geometryWanted() && geometryRefusals++<8)
                    IOLog("%s: geometry: refused src %u,%u %ux%u dst %u,%u %ux%u dims %ux%u surface %ux%u (display %ux%u, scaler %u, mirror %u)\n",
                          fake?"dpfake":"disp",source[0],source[1],source[2],source[3],target[0],target[1],target[2],target[3],
                          word(kRequestDims),word(kRequestDims+4),(unsigned)native_legacy_surface_width(surface),
                          (unsigned)native_legacy_surface_height(surface),width,height,scalerOn()?1u:0u,letterOn()?1u:0u);
                if(width && height && options && geometryOk) {
                    reason=4;
                    IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);
                    // A surface larger than the display (rows or lines padded to the GPU's alignment) is accepted: only the visible rectangle,
                    // which the request's rectangles already name as the whole display, is copied.
                    const uint32_t format=native_legacy_surface_format(surface),planes=native_legacy_surface_planes(surface);
                    // DISP3 kit 1 / 2: a letterboxed swap's surface must hold its source rectangle where it is (sx + sw, sy + sh)
                    const uint32_t copyWidth=letter?letterR[0]+scaledSourceWidth:scaled?scaledSourceWidth:width;
                    const uint32_t copyHeight=letter?letterR[1]+scaledSourceHeight:scaled?scaledSourceHeight:height;
                    // iceland w6-disp2: the half-float conversion is a table of the panel's own rows, so a scaled half-float swap is
                    // refused with a reason of its own (6) instead of being scaled.
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
                    if(fake)fakeFormatSeen(format,planes,surface);   // iceland DP5: Core Animation's framebuffer format, once a connection
#endif
                    if((scaled || letter) && nativeHalf(format,planes)) reason=6;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
                    // iceland DP3: the fake display takes a full-size 'b3a8' frame whose two planes fit its memory (fakeXrLayout);
                    // one that does not goes on to the refusal below (its "refused surface" line names the format)
                    else if(fake && format==DPF_B3A8 && !scaled && !letter && memory && memory->metaCast("IOMemoryDescriptor") &&
                            fakeXrLayout(surface,memory->getLength(),width,height,nullptr)) {reason=0;accepted=true;}
#endif
                    else if(native_legacy_surface_width(surface)>=copyWidth && native_legacy_surface_height(surface)>=copyHeight &&
                       nativeScanoutFormat(format,planes) &&
                       memory && memory->metaCast("IOMemoryDescriptor") &&
                       native_legacy_surface_bounds(copyWidth,copyHeight,native_legacy_surface_stride(surface),
                           native_legacy_surface_allocation(surface),memory->getLength())) {
                        reason=0;accepted=true;
                        countFormat(nativeHalf(format,planes)?2:format==0x26424741?1:0);
                    } else {
                        if(!nativeScanoutFormat(format,planes)) {countFormat(3);native_legacy_formats[4]=format;}
                        native_legacy_surface_rejected(native_legacy_surface_width(surface),native_legacy_surface_height(surface),
                            native_legacy_surface_format(surface),native_legacy_surface_planes(surface),native_legacy_surface_stride(surface),
                            native_legacy_surface_allocation(surface),memory?memory->getLength():0);
                    }
                }
            }
        }
        if(!accepted && reason==2 && !surface && enabled==1) {
            // No surface in any slot and every updated layer disabled over black: present a blank screen.
            OSObject *none[4]={};memcpy(none,bytes+kRequestSurfaces,sizeof(none));
            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
            bool options=true;for(unsigned offset=kRequestOptions;offset<=kRequestOptions+8;offset+=4)options=options && word(offset)==0;
            if(!none[0] && !none[1] && !none[2] && !none[3] && width && height && options &&
               word(kRequestDims)==width && word(kRequestDims+4)==height && native_legacy_blank_state(word(kRequestMasks),word(kRequestMasks+4),word(kRequestMasks+8))) {
                reason=5;accepted=true;
            }
        }
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(request && !fake && censusOn())swapCensus(bytes,accepted);   // S16-K7 / S15-03: log only, every 10 s
#endif
        if(accepted){
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            swwSubmit();   // S12-013: a swap submitted while another is still in flight (measure only)
#endif
            // The OS's compositor now owns the panel: the kernel console stops drawing into the framebuffer and stays on the serial
            // console, as IOFramebuffer does when the window server takes a Mac's display over. With vc-text=1 (text console on the
            // boot framebuffer), console lines kept landing over the compositor's frames (macOS run35).
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            if(!consoleReleased && !fake){   // iceland DP2: the console is the panel's
                consoleReleased=true;
                // BUNDLE-687 item 5, iceprogress_stop=1 (default; 0 = the old way), moved here from MiniIOMobileFramebuffer.cpp
                // (iOS only: never compiled for macOS). GopFramebuffer #11 (UniXNU, BSD-2-Clause-Patent; sheng, macOS 27.3):
                // macOS starts the kernel's progress meter when the kernel takes the screen (kPEAcquireScreen) and its timer
                // (vc_progressmeter_task) draws the next piece of the bar into the boot framebuffer every 125 ms for ~24
                // minutes; the console hand-off (kPEDisableScreen: gc_pause) stops neither, the task looks at
                // vc_progressmeter_enable only. The boot framebuffer is the panel memory the compositor's frames are copied
                // into, so at the first accepted swap vc_progress_set(FALSE, 0) cancels the timer and turns the meter off.
                uint32_t stop=1;
                (void)PE_parse_boot_argn("iceprogress_stop",&stop,sizeof(stop));
                if(stop){
                    vc_progress_set(FALSE,0);
                    IOLog("NativeLegacyDisplay: the first picture: the kernel's progress meter stopped (iceprogress_stop=1)\n");
                }
                PE_initialize_console(nullptr,kPEDisableScreen);
            }
#endif
            addValidated(request);stat(0);note(1,-1,request);const unsigned depth=validatedCount();if(depth>native_legacy_swapstat[15])native_legacy_swapstat[15]=depth;
            hakios_ft_disp(1,request,0);   // FT1: validated (WindowServer's swap_submit, its own thread)
            hakios_tl_swap(request);       // FPAC icetouchlat
            hakios_wsmt_swap();            // FPAC icewsmt=1 (returns at once without it)
            if(ftOn)markWords(1,request);  // FPS1: the family's words before its finalize
            if(useOwnFence() || monOn())noteOwnFence(request);   // FPS1 icefps_pipe=1 / P2 icep2=1 / S16-K1 icefence_own: this swap's own fence (two reads, no wait)
            // iceland w6-disp2: always, with 0 when the swap is not scaled, so a slot given to this request (or reused for it) never
            // keeps an earlier request's source size.
            recordScaled(request,scaledSourceWidth,scaledSourceHeight);
            recordLetter(request,letterR);   // DISP3 kit 1 / 2: all zero when not letterboxed (same reason)
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            // MERGE (kit2-all): DP2's rule (the panel's swaps only are the governors' hint; the fake / DP-out display's are not) with
            // WS1's ramp kick inside it, so iceramp follows the same rule.
            if(!fake){
                const uint64_t swapBefore=hakios_ui_swap_at;
                hakios_ui_swap_at=mach_absolute_time();   // the governors' "the window server is drawing" hint (MiniDriversMacOS.cpp)
                hakios_ui_kick(swapBefore);               // WS1 iceramp=1: after a quiet spell, both governors' tick at once
            }
#endif
        }
        else removeValidated(request);
        native_legacy_swap_validation_observed(accepted,reason,request,surface);return accepted;
    }
    // The original slot-188 caller passes a uint32_t output and consumes an
    // IOReturn. Its implementation assumes an AppleARMIODevice provider.
    // Query our actual generic provider instead; GOP supplies no dot pitch.
    // iceland w2-vsync, boot-arg dot-pitch=<pixels per inch> (default absent: as before): the panel's density when the provider has
    // none (the GOP has none; 13.2" at 3392 x 2400 is about 315). It also sizes DisplayAttributes' image size and the EDID's.
    IOReturn getDotPitch(uint32_t *pitch) override {
        if(!pitch)return kIOReturnBadArgument;
        *pitch=0;IOService *provider=getProvider();if(!provider)return kIOReturnNotReady;
        OSObject *property=provider->getProperty("dot-pitch");
        if(!property) {
            uint32_t ppi=0;
            if(PE_parse_boot_argn("dot-pitch",&ppi,sizeof(ppi)) && ppi>=50 && ppi<=1000){*pitch=ppi;return kIOReturnSuccess;}
            return kIOReturnNotFound;
        }
        OSData *data=OSDynamicCast(OSData,property);
        if(!data || data->getLength()!=sizeof(*pitch))return kIOReturnBadArgument;
        memcpy(pitch,data->getBytesNoCopy(),sizeof(*pitch));return kIOReturnSuccess;
    }
    // Selector 74 enumerates optional frame-info trace keys, not display
    // modes. This backend implements no trace-key subscription contract.
    // K2 E-3, icefb_finfo=1 (above): the three keys doSwapInfoNotify fills, mask 0 (the classic OSAsyncReference64 way).
    IOReturn supportedFrameInfo(uint32_t index,uint32_t *count,char *key,uint32_t *mask) override {
        if(!count || !key || !mask)return kIOReturnBadArgument;
        *count=0;*mask=0;bzero(key,64);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(finfoEnabled()) {
            static const char kKeys[3][24]={"Presentation_time","Presentation_delta","Requested_presentation"};
            *count=3;
            native_legacy_finfo_stats[1]=native_legacy_finfo_stats[1]+1;
            if(native_legacy_finfo_stats[1]==1)IOLog("icefb: finfo: selector 74 offers 3 keys (icefb_finfo=1)\n");
            if(index>=3)return kIOReturnBadArgument;
            memcpy(key,kKeys[index],sizeof(kKeys[index]));
            return kIOReturnSuccess;
        }
#endif
        (void)index;
        return kIOReturnUnsupported;
    }
    IOReturn newUserClient(task_t task,void *security,UInt32 type,IOUserClient **client) override {
        native_legacy_client_enter(task,type);
        IOReturn status=IOMobileFramebufferLegacy::newUserClient(task,security,type,client);
        native_legacy_client_observed(status,status==kIOReturnSuccess && client?*client:nullptr);return status;
    }
    bool startHardware() override {
        unsigned enabled=0;
        PE_parse_boot_argn("offline-legacy-gop",&enabled,sizeof(enabled));
        if(enabled!=1)return false;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // iceland DP2: the nub NativeGopDisplayProbe.cpp makes for icedpfake= carries the mode; this instance is then the fake display
        if(IOService *nub=getProvider())
            if(OSNumber *mode=OSDynamicCast(OSNumber,nub->getProperty("icedpfake")))return startFake(mode->unsigned32BitValue());
#endif
        PE_Video video={};IOService *provider=getProvider();
        if(!provider || PE_current_console(&video) || !video.v_baseAddr ||
           !video.v_width || !video.v_height || video.v_depth!=32 || video.v_rotate ||
           video.v_width>16384 || video.v_height>16384 || video.v_rowBytes<video.v_width*4 ||
           video.v_rowBytes>UINT64_MAX/video.v_height)return false;
        IOMemoryMap *mapping=provider->mapDeviceMemoryWithIndex(0,kIOMapInhibitCache);
        if(!mapping)return false;
        bool valid=mapping->getVirtualAddress() && mapping->getPhysicalAddress()==video.v_baseAddr &&
                   mapping->getLength()==video.v_rowBytes*video.v_height;
        if(valid) {
            installBootDimensions((uint32_t)video.v_width,(uint32_t)video.v_height);
            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
            valid=width==video.v_width && height==video.v_height;
            if(valid) {
                OSSafeReleaseNULL(bootMapping);bootMapping=mapping;mapping=nullptr;primary=video.v_display==1;
                valid=native_legacy_gop_mapping_observed(this,bootMapping,width,height);
#if defined(NATIVE_LEGACY_DEFAULT_SURFACE) && NATIVE_LEGACY_DEFAULT_SURFACE
                // The family calls its void slot 316 after startHardware. Our backend supplies the client's default surface.
                if(valid)valid=installDefaultSurface(width,height);
#endif
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
                if(valid && primary)hakios_iceland_dpu_panel_start();   // P123-65: icepanel_hz=144, before anything names the rate
                if(valid && !publishDisplayAttributes(width,height))IOLog("NativeLegacyDisplay: display attributes not published\n");
                if(valid)publishPanelNoIcc();   // S16-K7 / S15-09: icedisp_noicc (built in on)
                if(valid)publishDisplayContainer(width,height);
                // The panel is always connected: reported plugged in, as Apple's virtual-machine display does in start_hardware. While the
                // state stays unplugged, WindowServer keeps this display disabled and composites a virtual main display (macOS-DroidVM).
                if(valid)native_legacy_hotplug_notify(this,1);
                // disp-sleep=1: the hardware is started, so the family lets the render server's power request through.
                if(valid && primary && sleepEnabled()) {
                    const uint8_t started=1;memcpy(reinterpret_cast<unsigned char *>(this)+kLegacyHardwareStarted,&started,1);
                }
#endif
            }
        }
        OSSafeReleaseNULL(mapping);return valid;
    }
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    static bool putNumber(OSDictionary *d,const char *key,uint64_t value,unsigned bits=32) {
        OSNumber *n=OSNumber::withNumber(value,bits);bool ok=n && d->setObject(key,n);OSSafeReleaseNULL(n);return ok;
    }
    static bool putString(OSDictionary *d,const char *key,const char *value) {
        OSString *v=OSString::withCString(value);bool ok=v && d->setObject(key,v);OSSafeReleaseNULL(v);return ok;
    }
    static OSDictionary *point(uint32_t x,uint32_t y) {
        OSDictionary *d=OSDictionary::withCapacity(3);
        if(d && (!putNumber(d,"X",x) || !putNumber(d,"Y",y)))OSSafeReleaseNULL(d);
        return d;
    }
    static bool putPoint(OSDictionary *d,const char *key,uint32_t x,uint32_t y) {
        OSDictionary *v=point(x,y);bool ok=v && d->setObject(key,v);OSSafeReleaseNULL(v);return ok;
    }
    // iceland w6-disp2, icedisp_rates=1 (see ratesOn above): the same panel size published once per rate, the first (the panel's
    // own, vsync=) preferred. Nothing else about the elements differs.
    // The display as macOS reads it: one timing element (two with icedisp_rates=1) and one color element, the display attributes,
    // the transport and the source and scaling limits, as the virtual-machine display (AppleParavirtDisplay) publishes them for its
    // single mode. What is measured: the active size is the GOP mode this backend scans out, the refresh rate is the rate of its own
    // refresh tick (vsync=, 60 by default). What is derived: the blanking, from the CVT reduced-blanking rule for that size (a GOP
    // display has no timing generator), and the pixel clock from it. The color element is 8-bit RGB SDR with sRGB chromaticities.
    // The physical size comes only from the provider's dot pitch; without one it is left out, as no panel size is known here.
    // S16-K7 / S15-09 (SURV15), icedisp_noicc (built in on; icedisp_noicc=0 off): IOMFBSupportsICC=false on the MAIN panel.
    // Method: yzddmr6/onepluspad-2pro-macos PR 292 (NativeGopDisplay.cpp createDisplayAttributes, +3 lines, BSD-2-Clause-Patent,
    // method only). QuartzCore 27.3 AppleDisplay::update_display_limits takes supports_icc = true when the property is absent;
    // swap_set_layer then sets an ICC matrix / curve per layer, the legacy family base answers 0xE00002C7 and WindowServer logs
    // and retries (their count: 3472 pairs in 10 h). Ours: the main panel did not publish it (only the fake display, startFake
    // below, DP5) and we override swapSetColorMatrix only (returns success), not the ICC selectors, so the same retry loop is
    // possible here. CAUTION from our DP5 note (startFake): an ICC-managed display on a universal-compression device gets the
    // 10-bit 'b3a8' framebuffer, which SkyLight cannot composite; false closes that branch too. Test: the panel's first-surface
    // format must stay 'BGRA', ws cpu/frame not higher, no "Failed to set ICC" lines in WindowServer's log. Value: n/a (a property).
    static bool noIccOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icedisp_noicc",&v,sizeof v);on=v!=0;}return on==1;}
    void publishPanelNoIcc() {
        if(fake || !noIccOn())return;
        setProperty("IOMFBSupportsICC",false);
        IOLog("disp: icedisp_noicc: IOMFBSupportsICC false on the main panel (S15-09; icedisp_noicc=0 off): QuartzCore sets no ICC "
              "matrix / curve per layer; expect 'BGRA' in the first-surface line\n");
    }
    bool publishDisplayAttributes(uint32_t width,uint32_t height) {
        unsigned hz=60;
        if(!fake) {   // iceland DP2: the fake display is 60 Hz, one timing
            hz=native_legacy_refresh_hz();if(!hz || hz>240)hz=60;
            if(!ratesOn() && paceDiv()>1 && hz/paceDiv()>=24)hz/=paceDiv();   // perf1: icedisp_pace=N, the timing element at the pace
        }
        const unsigned rates=fake?1:rateCount(hz);
        const bool dpout=fake && fakeMode==4,dpo=dpout && dpoL;   // iceland DP10: the link's modes (dpoPrep), else the placeholder
        // iceland DP5: the fake display's colour element names Colorimetry 0, not 16 (boot-arg icedpfake_cm=N, fake only, gives N;
        // 16 is DP2 / DP3's). QuartzCore 27.3 IOMFBDisplay::update_digital_modes classes an 8-bit RGB full-range colour mode with
        // Colorimetry 16 as mode class 13 when the display's flag +0x7848 is set, and update_framebuffer_locked then sets the
        // display's flag 0x8 for a class-13 mode (or any class 16-28), which makes framebuffer_pixel_format answer 'b3a8': SkyLight
        // aborts on it (DP2 / DP3 QEMU stderr, DP5 bar dpx3 with IOMFBSupportsICC false alone). Another Colorimetry leaves the mode
        // class 1 (the 8-bit SDR class), flag 0x8 clear: 'BGRA'. The panel's element is unchanged.
        unsigned colorimetry=16;
        if(fake){colorimetry=0;PE_parse_boot_argn("icedpfake_cm",&colorimetry,sizeof(colorimetry));}
        OSObject *color=native_legacy_ioav_color(2,8,0,0,0,colorimetry,false,nullptr,nullptr,nullptr,nullptr);
        if(fake)IOLog("dpfake: colour element: RGB 8-bit, Colorimetry %u (icedpfake_cm; DP2 / DP3: 16, mode class 13 -> 'b3a8'): %s\n",
                      colorimetry,color?"made":"NOT MADE");
        OSDictionary *attributes=OSDictionary::withCapacity(16),*product=OSDictionary::withCapacity(8),*chromaticity=OSDictionary::withCapacity(3);
        OSDictionary *white=point(20493,21561),*transport=OSDictionary::withCapacity(2),*source=OSDictionary::withCapacity(5),*scaling=OSDictionary::withCapacity(2);
        OSArray *colors=OSArray::withCapacity(1),*timings=OSArray::withCapacity(rates),*timingColors=OSArray::withCapacity(1);
        bool done=false;
        do {
            if(!color || !attributes || !product || !chromaticity || !white || !transport || !source || !scaling ||
               !colors || !timings || !timingColors)break;
            auto ident=[](OSObject *element,uint64_t id,uint32_t score){
                auto base=reinterpret_cast<uint8_t *>(element);
                memcpy(base+kIOAVElementID,&id,8);memcpy(base+kIOAVElementScore,&score,4);
            };
            ident(color,kDisplayColorID,uint32_t(kDisplayColorID));
            if(!colors->setObject(color) || !timingColors->setObject(color))break;
            bool timingsDone=true;
            // iceland DP10: the DP-out display publishes every mode of the link that one layer mixer and a 32 MiB window take
            // (dpoFits), as DP9 listed them (EDID + link budget + the branch's downstream limit); the mode the link runs scores
            // highest (WindowServer's default), then the EDID's preferred one, then DP9's order. Element kDpoTimingID + k.
            if(dpo) {
                dpoModes=0;dpoCurrent=0;
                for(uint32_t i=0;i<dpoL->n_modes && i<HAKIOS_DP_MODES && timingsDone;++i) {
                    const hakios_dp_mode &m=dpoL->modes[i];
                    if(!dpoFits(m))continue;
                    uint8_t timingData[80]={};
                    auto word=[&](unsigned offset,uint32_t value){memcpy(timingData+offset,&value,4);};
                    const uint32_t hTotal=uint32_t(m.hdisplay)+m.hfp+m.hsync+m.hbp,vTotal=uint32_t(m.vdisplay)+m.vfp+m.vsync+m.vbp;
                    word(4,hTotal);word(8,m.hdisplay);word(12,m.hsync);word(16,m.hbp);word(20,m.hfp);word(28,1);
                    word(36,vTotal);word(40,m.vdisplay);word(44,m.vsync);word(48,m.vbp);word(52,m.vfp);
                    word(56,uint32_t((uint64_t(m.vrefresh_mhz)<<16)/1000));word(68,m.pclk_khz*1000);
                    OSObject *timing=native_legacy_ioav_timing(timingData,2,4);
                    if(!timing){timingsDone=false;break;}
                    const uint32_t k=dpoModes++;
                    dpoIndex[k]=uint8_t(i);
                    if(i==dpoL->chosen)dpoCurrent=k;
                    ident(timing,kDpoTimingID+k,i==dpoL->chosen?3000u:m.preferred?2500u:2000u-k);
                    native_legacy_ioav_timing_colors(timing,timingColors);
                    timingsDone=timings->setObject(timing);
                    OSSafeReleaseNULL(timing);
                }
                if(!dpoModes)timingsDone=false;
            }
            for(unsigned index=0;!dpo && index<rates && timingsDone;++index) {
                const unsigned rate=rateHz(hz,index);
                uint8_t timingData[80]={};
                uint32_t hTotal=width+160,vTotal=height+23;
                auto word=[&](unsigned offset,uint32_t value){memcpy(timingData+offset,&value,4);};
                // iceland DP2: the fake display's 1920x1080 is CEA-861's 1080p60 (VIC 16: 148.5 MHz, 2200 x 1125; sync 44 / 5, back
                // porch 148 / 36, front porch 88 / 4), the same timing as its EDID's detailed timing
                const bool cea=fake && width==1920 && height==1080;
                if(cea){hTotal=2200;vTotal=1125;}
                word(4,hTotal);word(8,width);word(12,cea?44:32);word(16,cea?148:80);word(20,cea?88:48);word(28,1);
                word(36,vTotal);word(40,height);word(44,cea?5:6);word(48,cea?36:14);word(52,cea?4:3);word(56,rate<<16);
                word(68,(uint32_t)((uint64_t)hTotal*vTotal*rate));
                OSObject *timing=native_legacy_ioav_timing(timingData,2,4);
                if(!timing){timingsDone=false;break;}
                // The first element is the panel's own rate and the preferred one (score == id, as it always was); the second is
                // the half rate, one score lower.
                ident(timing,kDisplayTimingID+index,index?uint32_t(kDisplayTimingID-1):uint32_t(kDisplayTimingID));
                native_legacy_ioav_timing_colors(timing,timingColors);
                timingsDone=timings->setObject(timing);
                OSSafeReleaseNULL(timing);
            }
            if(!timingsDone)break;
            // P123-88A: a monitor is told apart by its own numbers. WindowServer names an external display by vendor, model, serial number,
            // year and week and keeps its set-up under that name (SkyLight 27.3 _GenerateInternalUUIDForDisplay 1828611a4); it asks for the
            // display's own UUID only when it is built in. QuartzCore reads the numbers here (18e2019b8 to 18e201b7c), the vendor as the EDID
            // has it (0x610: Apple). Until now only the product differed: an old 1280x720 choice came back for every monitor.
            const bool known=dpo && dpoId.mfr[0];
            if(!putString(product,"ManufacturerID",known?dpoId.mfr:"UNX") ||
               !putNumber(product,"ProductID",known?dpoId.product:fake?kFakeProductId:0) || !putNumber(product,"SerialNumber",known?dpoId.number:0) ||
               !putString(product,"ProductName",dpo && dpoId.name[0]?dpoId.name:dpout?kDpoName:fake?kFakeName:"UniXNU Display"))break;
            if(known && (!putNumber(product,"LegacyManufacturerID",dpoId.vendor) || !putNumber(product,"WeekOfManufacture",dpoId.week) ||
               !putNumber(product,"YearOfManufacture",dpoId.year) || (dpoId.serial[0] && !putString(product,"AlphanumericSerialNumber",dpoId.serial))))break;
            if(!putPoint(chromaticity,"Red",41943,21627) || !putPoint(chromaticity,"Green",19661,39322) ||
               !putPoint(chromaticity,"Blue",9830,3932) || !putNumber(white,"Gamma",144179))break;
            if(!attributes->setObject("SupportsPQEOTF",kOSBooleanFalse) || !attributes->setObject("ProductAttributes",product) ||
               // iceland DP2: the fake display says its default color space is sRGB (QEMU bar dpf1, 3526fde: without it WindowServer
               // gave the second display a 10-bit 'b3a8' framebuffer, which its software compositor cannot write: SkyLight abort in
               // WSCompositeDestinationCreateWithIOSurface, three times; the panel's sRGB comes from the ADT's artwork-display-gamut)
               !attributes->setObject("Chromaticity",chromaticity) ||
               !attributes->setObject("DefaultColorSpaceIsSRGB",fake?kOSBooleanTrue:kOSBooleanFalse) ||
               !attributes->setObject("DefaultWhitePoint",white) || !attributes->setObject("SupportsStandby",kOSBooleanTrue) ||
               !putNumber(attributes,"ContinuousFrequencySupport",3) ||
               !putNumber(attributes,"NativeFormatHorizontalPixels",nativeW(width)) ||
               !putNumber(attributes,"NativeFormatVerticalPixels",nativeH(height)) ||
               !putNumber(attributes,"PreciseAspectRatio",((uint64_t)nativeW(width)<<16)/nativeH(height)))break;
            uint32_t pitch=0;
            if(dpo && dpoL->edid_len>=128 && dpoL->edid[21] && dpoL->edid[22]) {   // DP10: the sink's own size (cm)
                if(!putNumber(attributes,"MaxHorizontalImageSize",dpoL->edid[21]) || !putNumber(attributes,"MaxVerticalImageSize",dpoL->edid[22]))break;
            } else if(getDotPitch(&pitch)==kIOReturnSuccess && pitch) {
                // Dot pitch in dots per inch; image size in centimetres.
                if(!putNumber(attributes,"MaxHorizontalImageSize",(width*254ULL/pitch+50)/100) ||
                   !putNumber(attributes,"MaxVerticalImageSize",(height*254ULL/pitch+50)/100))break;
            }
            if(!putString(transport,"Upstream","Other") || !putString(transport,"Downstream","Other"))break;
            if(!putNumber(source,"MaxSrcBufferWidth",16384) || !putNumber(source,"MaxSrcBufferHeight",16384) ||
               !putNumber(source,"MaxSrcRectWidth",8192) || !putNumber(source,"MaxSrcRectTotal",0) ||
               !putNumber(source,"IOMFBMaxCompressedSizeInBytes",0))break;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            if(curArmed && !fake) {   // S12-006: pipe 1 (the cursor) takes at most 256 x 256; pipe 0 as the whole-source limits say
                OSArray *pw=OSArray::withCapacity(2),*ph=OSArray::withCapacity(2);
                OSNumber *w0=OSNumber::withNumber(8192ULL,32),*w1=OSNumber::withNumber(256ULL,32),*h0=OSNumber::withNumber(16384ULL,32);
                bool ok=pw && ph && w0 && w1 && h0 && pw->setObject(w0) && pw->setObject(w1) && ph->setObject(h0) && ph->setObject(w1) &&
                    source->setObject("MaxSrcRectWidthForPipe",pw) && source->setObject("MaxSrcRectHeightForPipe",ph);
                OSSafeReleaseNULL(pw);OSSafeReleaseNULL(ph);OSSafeReleaseNULL(w0);OSSafeReleaseNULL(w1);OSSafeReleaseNULL(h0);
                if(!ok)break;
            }
#endif
            // iceland DP10: the DP-out display's DMA pipe has no scaler (the VIG pipes are the panel's): no layer scaling claimed, so
            // WindowServer renders a HiDPI mode's backing store and scales it to the mode itself; the DPU scans 1:1.
            // P123-88A, icedpo_scale (code default 11, hakios_iceland_dpu.c says why): the claim is a word of its own. icedpo_mirror only says
            // that the kernel takes a scaled or letterboxed picture when one comes all the same.
            const uint32_t claim=dpout?hakios_iceland_dpout_scale():44;
            if(!putNumber(scaling,"RGBLayer_MinScaleFraction",claim/10) || !putNumber(scaling,"RGBLayer_MaxScale",claim%10))break;
            done=setProperty("DisplayAttributes",attributes) && setProperty("Transport",transport) && setProperty("ColorElements",colors) &&
                 setProperty("TimingElements",timings) && setProperty("IOMFBMaxSrcPixels",source) && setProperty("IOMFBScalingLimits",scaling);
        } while(false);
        OSSafeReleaseNULL(attributes);OSSafeReleaseNULL(product);OSSafeReleaseNULL(chromaticity);OSSafeReleaseNULL(white);
        OSSafeReleaseNULL(transport);OSSafeReleaseNULL(source);OSSafeReleaseNULL(scaling);OSSafeReleaseNULL(colors);
        OSSafeReleaseNULL(timings);OSSafeReleaseNULL(timingColors);OSSafeReleaseNULL(color);
        return done;
    }
    // The display's container identifier, as macOS ties a touch screen to its display: WindowServer (WSHIDDisplayEventListener) takes
    // a digitizer's kUSBContainerID string as a UUID and finds the display whose CoreDisplay container ID equals it
    // (CGXDisplayDeviceWithContainerID). CoreDisplay reads that ID (IODisplayCreateInfoDictionary, "ContainerID") from the IODisplayEDID of
    // the first IODisplay at or below the display's service: the Container ID data block (tag 0x29, revision 0, 16 bytes) of a
    // DisplayID extension (tag 0x70). So a display object of the original IOGraphicsFamily class, never started or registered (no
    // IOGraphics display behavior), sits below this framebuffer with a 256-byte EDID: a base block describing the scanned-out mode
    // (the same derived timing as the timing element) and that extension. The touch screen (ShengHidInput) publishes the same UUID.
    static void containerID(uint8_t uuid[16],const char *label="builtin-display-container") {
        // FNV-1a of /chosen/unique-chip-id, then of the label; name-based (version 5 bits), RFC 4122 variant. The touch device makes it the
        // same way (NativeHidInput.cpp); without a chip id both use the label alone.
        uint64_t seed=0;
        if(IORegistryEntry *chosen=IORegistryEntry::fromPath("/chosen",gIODTPlane)) {
            OSData *id=OSDynamicCast(OSData,chosen->getProperty("unique-chip-id"));
            if(id && id->getLength()>=sizeof(seed))memcpy(&seed,id->getBytesNoCopy(),sizeof(seed));
            chosen->release();
        }
        uint64_t h=0xcbf29ce484222325ull;
        for(unsigned i=0;i<8;++i)h=(h^((seed>>(8*i))&0xff))*0x100000001b3ull;
        for(unsigned half=0;half<2;++half) {
            for(const char *c=label;*c;++c)h=(h^(uint8_t)*c)*0x100000001b3ull;
            h=(h^half)*0x100000001b3ull;
            for(unsigned i=0;i<8;++i)uuid[half*8+i]=(uint8_t)(h>>(8*i));
        }
        uuid[6]=(uint8_t)((uuid[6]&0x0f)|0x50);uuid[8]=(uint8_t)((uuid[8]&0x3f)|0x80);
    }
    void publishDisplayContainer(uint32_t width,uint32_t height) {
        uint8_t edid[256]={};
        static const uint8_t header[8]={0x00,0xff,0xff,0xff,0xff,0xff,0xff,0x00};
        memcpy(edid,header,8);
        edid[8]=0x55;edid[9]=0xd8;            // manufacturer "UNX", as the display attributes' ManufacturerID
        edid[10]=0x01;                         // product 1
        edid[17]=2026-1990;edid[18]=1;edid[19]=4;   // EDID 1.4
        edid[20]=0xa0;                         // digital, 8 bits per color
        uint32_t pitch=0;
        uint32_t widthMm=0,heightMm=0;
        if(getDotPitch(&pitch)==kIOReturnSuccess && pitch){widthMm=(uint32_t)(width*254ULL/pitch/10);heightMm=(uint32_t)(height*254ULL/pitch/10);}
        edid[21]=(uint8_t)((widthMm+5)/10>255?255:(widthMm+5)/10);edid[22]=(uint8_t)((heightMm+5)/10>255?255:(heightMm+5)/10);
        edid[23]=120;                          // gamma 2.2
        edid[24]=0x02;                         // RGB 4:4:4; the preferred timing is the native mode
        static const uint8_t srgb[10]={0xee,0x91,0xa3,0x54,0x4c,0x99,0x26,0x0f,0x50,0x54};
        memcpy(edid+25,srgb,10);
        for(unsigned i=38;i<54;++i)edid[i]=0x01;   // no standard timings
        // Detailed timing: the derived reduced-blanking timing of publishDisplayAttributes (blanking 160 x 23, sync 32 x 6, front 48 x 3).
        unsigned hz=native_legacy_refresh_hz();if(!hz || hz>240)hz=60;
        const uint32_t hBlank=160,vBlank=23,hFront=48,hSync=32,vFront=3,vSync=6;
        // P123-W7: the clock field ends at 655.35 MHz; ours is 1032.8 MHz at 120 Hz and, cut off there, said 76 Hz. This block names the largest whole
        // part of the rate that fits (60 Hz), and the DisplayID extension below has the timing itself.
        const uint64_t khz=(uint64_t)(width+hBlank)*(height+vBlank)*hz/1000;
        unsigned part=1;while(khz/(10*part)>0xffff)++part;
        const uint64_t clock=khz/(10*part);
        uint8_t *d=edid+54;
        d[0]=(uint8_t)clock;d[1]=(uint8_t)(clock>>8);
        d[2]=(uint8_t)width;d[3]=(uint8_t)hBlank;d[4]=(uint8_t)(((width>>8)&0xf)<<4|((hBlank>>8)&0xf));
        d[5]=(uint8_t)height;d[6]=(uint8_t)vBlank;d[7]=(uint8_t)(((height>>8)&0xf)<<4|((vBlank>>8)&0xf));
        d[8]=(uint8_t)hFront;d[9]=(uint8_t)hSync;d[10]=(uint8_t)((vFront&0xf)<<4|(vSync&0xf));d[11]=0;
        d[12]=(uint8_t)widthMm;d[13]=(uint8_t)heightMm;d[14]=(uint8_t)(((widthMm>>8)&0xf)<<4|((heightMm>>8)&0xf));
        d[17]=0x1a;                            // digital separate sync, h- v+ (CVT reduced blanking)
        static const uint8_t name[18]={0,0,0,0xfc,0,'U','n','i','X','N','U','\n',' ',' ',' ',' ',' ',' '};
        memcpy(edid+72,name,18);
        for(unsigned at=90;at<126;at+=18)edid[at+3]=0x10;   // dummy descriptors
        edid[126]=1;
        uint8_t *x=edid+128;
        x[0]=0x70;x[1]=0x20;x[2]=19;x[3]=0;x[4]=0;   // DisplayID 2.0 section: 19 bytes of data blocks
        x[5]=0x29;x[6]=0;x[7]=16;containerID(x+8);
        if(part>1) {   // P123-W7: and, behind the container ID, a Type VII detailed timing: kHz less one (24 bits), preferred, then each count less one
            const uint16_t t[8]={uint16_t(width-1),uint16_t(hBlank-1),uint16_t(hFront-1),uint16_t(hSync-1),
                                 uint16_t(height-1),uint16_t(vBlank-1),uint16_t((vFront-1)|0x8000),uint16_t(vSync-1)};   // (bit 15 of a front porch: sync +)
            x[2]=19+23;x[24]=0x22;x[25]=0;x[26]=20;
            x[27]=(uint8_t)(khz-1);x[28]=(uint8_t)((khz-1)>>8);x[29]=(uint8_t)((khz-1)>>16);x[30]=0x88;   // preferred; no aspect ratio of the list
            memcpy(x+31,t,sizeof(t));
        }
        const unsigned end=5+x[2];
        unsigned sum=0;for(unsigned i=1;i<end;++i)sum+=x[i];x[end]=(uint8_t)(0x100-(sum&0xff));
        for(unsigned block=0;block<2;++block) {
            unsigned total=0;for(unsigned i=0;i<127;++i)total+=edid[block*128+i];edid[block*128+127]=(uint8_t)(0x100-(total&0xff));
        }
        // The display's UUID, read by QuartzCore's IOMFB display (IOMobileFramebufferCopyProperty "IOMFBUUID", a string) before it makes
        // one up. WindowServer ties a touch screen to the display whose UUID is the digitizer's "displayUUID" property
        // (WSHIDDisplayEventListener::handle_digitizer_added; macOS run41: "no usable displayUUID property; treating as no digitizer
        // added"), so the framebuffer gives the one the touch device publishes: the container UUID.
        {
            uint8_t u[16];containerID(u);char text[37];
            snprintf(text,sizeof(text),"%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",u[0],u[1],u[2],u[3],u[4],u[5],u[6],u[7],
                     u[8],u[9],u[10],u[11],u[12],u[13],u[14],u[15]);
            setProperty("IOMFBUUID",text);
        }
        OSData *data=OSData::withBytes(edid,sizeof(edid));
        if(!data)return;
        setProperty("NativeDisplayEDID",data);   // kept for the worker below, which attaches the display object
        data->release();
        retain();
        thread_t thread=nullptr;
        if(kernel_thread_start(attachDisplayObject,this,&thread)==KERN_SUCCESS)thread_deallocate(thread);
        else release();
    }
    // The IODisplay class is IOGraphicsFamily's, loaded here if nothing has loaded it yet (outside the framebuffer's start).
    static void attachDisplayObject(void *context,wait_result_t) {
        NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(context);
        const OSReturn loaded=OSKextLoadKextWithIdentifier("com.apple.iokit.IOGraphicsFamily");
        OSObject *object=(loaded==kOSReturnSuccess || loaded==kOSKextReturnStartStopError)?OSMetaClass::allocClassWithName("IODisplay"):nullptr;
        IOService *display=OSDynamicCast(IOService,object);
        OSData *edid=OSDynamicCast(OSData,self->getProperty("NativeDisplayEDID"));
        bool attached=false;
        if(display && edid && display->init()) {
            const uint8_t *bytes=static_cast<const uint8_t *>(edid->getBytesNoCopy());
            display->setProperty("IODisplayEDID",edid);
            display->setProperty("DisplayVendorID",(unsigned long long)(bytes[8]<<8|bytes[9]),32);
            display->setProperty("DisplayProductID",(unsigned long long)(bytes[10]|bytes[11]<<8),32);
            display->setName("NativeDisplay");
            attached=display->attach(self);
        }
        IOLog("%s: display object %s (kext %d)\n",self->fake?"dpfake":"NativeLegacyDisplay",attached?"attached":"not attached",(int)loaded);
        OSSafeReleaseNULL(object);
        self->release();
        thread_terminate(current_thread());
    }
    // ---- iceland DP2 (icedpfake=1|2|3): the fake external display of DP stage S0 ------------------------------------------------
    // Its identity: piano D6's product number (DpFake.h kFakeProductId), a name of ours, a 24-inch 16:9 size (piano's 527x296 mm:
    // 92 dots per inch on the nub, NativeGopDisplayProbe.cpp), a UUID of its own. The plug schedule (piano's FakeConfig / plugStep):
    // icedpfake=1 connected from the start; =2 plugged kFakePlugS s after the panel's first accepted swap (the compositor
    // presenting); =3 then unplugged kFakeUnplugS s later and plugged again after as long (two connections, ending connected).
    static constexpr uint32_t kFakeProductId=pianodp::kFakeProductId;
    static constexpr const char *kFakeName="UniXNU DPFake";   // 13 characters: the EDID's name descriptor holds it whole
    // (10 s / 25 s: the whole =3 cycle fits a QEMU bar, whose compositor presents first at ~440 s of ~540)
    static constexpr uint32_t kFakeDpi=92,kFakePlugS=10,kFakeUnplugS=25,kFakeAnchorMaxS=900,kFakeReportS=1500;
    // iceland DP3: the report line's room (DP2's 240 plus the 'b3a8' counters); one 'b3a8' conversion each 1/60 s at most
    static constexpr size_t kFakeLine=352;
    static constexpr uint64_t kFakeXrMinNs=16666667;
    // startHardware's fake branch: the RAM surface (wired kernel memory, allocated here, never a static), the size, the default
    // surface, the timing and color elements and attributes as the panel's (publishDisplayAttributes), an EDID, hot plug.
    bool startFake(unsigned mode) {
        // iceland DP10: icedpfake=4 (made for icedp_out bit 0) starts unplugged; the link's first mode resizes it (dpoPrep) before its first
        // hot plug. P123-88A: at 1920x1080 like the others, not 1280x720: WindowServer goes back to the mode a display had before when the new
        // list has it (SkyLight 27.3 182ac5058), and the first size it learns here is this one (UniXNU-sheng starts so too, BSD-2-Clause-Patent)
        const uint32_t width=1920,height=1080;
        const uint64_t bytes=uint64_t(width)*4*height;
        if(mode<1 || mode>4)return false;
        IOBufferMemoryDescriptor *ram=IOBufferMemoryDescriptor::withOptions(kIODirectionInOut,(vm_size_t)bytes,PAGE_SIZE);
        IOMemoryMap *map=ram?ram->map():nullptr;
        OSSafeReleaseNULL(ram);
        if(!map || !map->getVirtualAddress() || map->getLength()<bytes) {
            OSSafeReleaseNULL(map);IOLog("dpfake: no RAM surface of %llu bytes: not started\n",bytes);return false;
        }
        bzero(reinterpret_cast<void *>(map->getVirtualAddress()),(size_t)bytes);
        installBootDimensions(width,height);
        uint32_t w=0,h=0;getDisplayDimensions(&w,&h);
        if(w!=width || h!=height){OSSafeReleaseNULL(map);IOLog("dpfake: the display says %ux%u: not started\n",w,h);return false;}
        OSSafeReleaseNULL(bootMapping);bootMapping=map;primary=false;fake=true;fakeMode=mode;
        if(!installDefaultSurface(width,height)){IOLog("dpfake: no default surface: not started\n");return false;}
        if(!publishDisplayAttributes(width,height))IOLog("dpfake: display attributes not published\n");
        // iceland DP5: no ICC colour management on the fake display. QuartzCore 27.3 AppleDisplay::update_display_limits reads the
        // framebuffer's IOMFBSupportsICC (copy_display_property: the service's own property); absent, it takes
        // CADeviceDisplaySupportsICC (true unless the CAEnableDisplayICC preference says no) and marks the display ICC-managed.
        // IOMFBDisplay::framebuffer_pixel_format then gives an ICC-managed display on a universal-compression device the 10-bit
        // 'b3a8' framebuffer, and SkyLight's WSCompositeDestinationCreateWithIOSurface has no 'b3a8' case: "Unimplemented pixel
        // format", abort (DP2's QEMU stderr; tablet run dp3: WindowServer SIGABRT 0.06-0.5 s after each plug and again after every
        // restart while plugged). false closes that branch. It was not the one taken on QEMU (DP5 bar dpx3 still aborted with it):
        // the other one, the display's flag 0x8 from its mode class, is closed by the colour element (publishDisplayAttributes).
        setProperty("IOMFBSupportsICC",false);
        IOLog("dpfake: IOMFBSupportsICC false: no ICC colour management here, so Core Animation's ICC 'b3a8' framebuffer branch is "
              "off for this display (expect 'BGRA' in the first-surface line)\n");
        if(mode!=4)publishFakeContainer(width,height);   // DP10: the DP-out display's waits for the sink's EDID (dpoPrep)
        setProperty("external",true);
        fakePlugged=mode==1;
        native_legacy_hotplug_notify(this,fakePlugged?1:0);
        if(mode==4 && nomodeOn())withdrawModes("start: unplugged, no usable mode until the link is up");   // INST17R5 A3
        if(mode==4) {
            const int r=hakios_iceland_dpout_register(this,&dpoPrepCb,&dpoPlugCb);
            IOLog("dpout: the DP-out display waits for the link (icedp_out): %s\n",r?"NOT registered: off":"registered");
            // DISP3 kit 3: icedpo_dbuf's back buffer (made at each link mode, dpoPrep) for window half 0
            if(!r && dbufOn())IOLog("dpout: dbuf: icedpo_dbuf: double buffered (copies to the buffer not on the screen): %s\n",
                                    hakios_iceland_dpout_register_back(&dpoBackCb)?"NOT registered: one buffer":"registered");
        }
        IOLog("dpfake: RAM surface %ux%u, %u B a row (%llu bytes): frames are copied there, nothing scans it out; 1920x1080@60 "
              "(CEA 1080p60), %u dpi; hot plug %u at the start (icedpfake=%u)\n",width,height,width*4,bytes,kFakeDpi,fakePlugged?1u:0u,mode);
        return true;
    }
    // A 128-byte EDID 1.4 of a 1080p60 DisplayPort monitor: "UNX", product 0xd6, no serial number, the size, sRGB-like primaries,
    // the standard timing 1920x1080 16:9 60 Hz, the detailed timing CEA-861 VIC 16 (as the timing element), range limits, the name.
    // The IOMFBUUID comes from its own container label, so WindowServer keeps it apart from the panel.
    void publishFakeContainer(uint32_t width,uint32_t height,const struct hakios_dp_link *l=nullptr) {
        uint8_t e[256]={};
        uint32_t len=128;
        const bool dpout=fakeMode==4;
        static const uint8_t header[8]={0x00,0xff,0xff,0xff,0xff,0xff,0xff,0x00};
        memcpy(e,header,8);
        e[8]=0x55;e[9]=0xd8;e[10]=uint8_t(kFakeProductId);    // "UNX", product 0xd6 (bytes 12-15: serial number 0)
        e[16]=48;e[17]=2026-1990;e[18]=1;e[19]=4;             // week 48 of 2026, EDID 1.4
        e[20]=0xa5;                                           // digital, 8 bits per color, DisplayPort
        const uint32_t wMm=uint32_t(width*254ULL/kFakeDpi/10),hMm=uint32_t(height*254ULL/kFakeDpi/10);   // 530 x 298 mm
        e[21]=uint8_t((wMm+5)/10);e[22]=uint8_t((hMm+5)/10);e[23]=120;e[24]=0x06;   // cm; gamma 2.2; RGB 4:4:4, sRGB, native preferred
        static const uint8_t srgb[10]={0xee,0x91,0xa3,0x54,0x4c,0x99,0x26,0x0f,0x50,0x54};
        memcpy(e+25,srgb,10);
        for(unsigned i=38;i<54;++i)e[i]=0x01;                 // unused standard timings
        e[38]=0xd1;e[39]=0xc0;                                // 1920 wide, 16:9, 60 Hz
        static const uint8_t dtd[18]={0x02,0x3a,0x80,0x18,0x71,0x38,0x2d,0x40,0x58,0x2c,0x45,0x00,0,0,0,0,0,0x1e};
        memcpy(e+54,dtd,18);                                  // 148.5 MHz; 1920 + 280 (88/44); 1080 + 45 (4/5); h+ v+
        e[66]=uint8_t(wMm);e[67]=uint8_t(hMm);e[68]=uint8_t(((wMm>>8)&0xf)<<4|((hMm>>8)&0xf));
        static const uint8_t range[18]={0,0,0,0xfd,0,56,76,30,83,15,0x01,0x0a,0x20,0x20,0x20,0x20,0x20,0x20};
        memcpy(e+72,range,18);                                // 56-76 Hz, 30-83 kHz, 150 MHz
        static const uint8_t name[18]={0,0,0,0xfc,0,'U','n','i','X','N','U',' ','D','P','F','a','k','e'};
        memcpy(e+90,name,18);
        e[108+3]=0x10;                                        // a dummy descriptor; no extension
        if(dpout && l && l->chosen<l->n_modes) {              // iceland DP10: the link's mode, the DP-out name
            dpoDtd(e+54,l->modes[l->chosen],wMm,hMm);
            e[38]=uint8_t(width/8-31);e[39]=0xc0;
            static const char dn[13]={'U','n','i','X','N','U',' ','D','P','-','o','u','t'};
            memcpy(e+95,dn,13);
        }
        unsigned sum=0;for(unsigned i=0;i<127;++i)sum+=e[i];e[127]=uint8_t(0x100-(sum&0xff));
        // iceland DP10: the sink's own EDID when its base block (and first extension) check out; only the blocks passed on
        if(dpout && l && l->edid_len>=128 && dpoEdidOk(l->edid)) {
            len=l->edid_len>=256 && l->edid[126] && dpoEdidOk(l->edid+128)?256:128;
            memcpy(e,l->edid,len);
            if(len==128 && e[126]){e[126]=0;sum=0;for(unsigned i=0;i<127;++i)sum+=e[i];e[127]=uint8_t(0x100-(sum&0xff));}
        }
        uint8_t u[16];containerID(u,dpout?"dpout-display-container":"dpfake-display-container");
        char text[37];
        snprintf(text,sizeof(text),"%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",u[0],u[1],u[2],u[3],u[4],u[5],u[6],u[7],
                 u[8],u[9],u[10],u[11],u[12],u[13],u[14],u[15]);
        setProperty("IOMFBUUID",text);
        OSData *data=OSData::withBytes(e,len);
        if(!data)return;
        setProperty("NativeDisplayEDID",data);   // the IODisplay below the framebuffer gets it (attachDisplayObject)
        data->release();
        retain();
        thread_t thread=nullptr;
        if(kernel_thread_start(attachDisplayObject,this,&thread)==KERN_SUCCESS)thread_deallocate(thread);
        else release();
    }
    void startFakeWatch() {
        retain();
        thread_t thread=nullptr;
        if(kernel_thread_start(fakeWatch,this,&thread)==KERN_SUCCESS)thread_deallocate(thread);
        else{release();IOLog("dpfake: no watch thread: no plug schedule, no report\n");}
    }
    static void fakeWatch(void *context,wait_result_t) {
        NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(context);
        self->fakeRun();
        self->release();
        thread_terminate(current_thread());
    }
    // The hot plug state on the work loop (where the family's own calls run), then the tick again when connected.
    void fakePlug(bool on) {
        IOWorkLoop *loop=getWorkLoop();
        if(!loop)return;
        loop->runAction([](OSObject *owner,void *connect,void *,void *,void *)->IOReturn {
            NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(owner);
            if(onceOn() && self->fakePlugged==(connect!=nullptr))return kIOReturnSuccess;   // unchanged: no second notify, no second vsync arm (icedpo_once)
            self->fakePlugged=connect!=nullptr;
            if(connect){self->monBad=false;self->monBusy=0;}   // P123-88B: the pipe has just started on the copy's buffer
            // P123-88A: Core Animation reads an external display's limits once, and again at each plug only if this says so (QuartzCore 27.3
            // 18e193a28 to 18e193a8c, 18defc0c0); the key: brunostjohn/ios-on-switch-lmao SwitchExternalScreen.cpp (BSD-2-Clause-Patent)
            if(self->fakeMode==4)self->setProperty("IOMFBHotplugKeysChangedKey",true);
            native_legacy_hotplug_notify(self,connect?1:0);
            if(!connect && self->fakeMode==4 && nomodeOn())self->withdrawModes("unplug: hot plug 0 first, then the modes go");   // INST17R5 A3
            self->dpf[connect?kFkPlugs:kFkUnplugs]++;
            if(connect)self->armVsync();
            return kIOReturnSuccess;
        },this,on?this:nullptr);
    }
    // ---- iceland DP10 (icedp_out bit 0, icedpfake=4): the DP-out display ----------------------------------------------------------
    // bsd/dev/hakios_iceland_dpu.c's watch thread calls dpoPrep at each link up (and at each mode change, the display unplugged
    // first): the RAM surface resized to the link's chosen mode (the DPU's framebuffer: its 4 KiB pages handed back), the mode
    // list published, the container (the sink's EDID) the first time; then dpoPlug(1). Unplug: dpoPlug(0), the DPU stops after.
    static constexpr uint64_t kDpoTimingID=2000;
    static constexpr const char *kDpoName="UniXNU DP-out";
    static bool dpoFits(const hakios_dp_mode &m) {
        return !m.interlaced && m.hdisplay>=640 && m.hdisplay<=hakios_iceland_dpout_max_width() && m.vdisplay>=480 &&
               uint64_t(m.hdisplay)*m.vdisplay*4<=(32ull<<20) && m.vrefresh_mhz>=23000 && m.vrefresh_mhz<=121000 && m.pclk_khz;
    }
    static bool dpoEdidOk(const uint8_t *b) {unsigned s=0;for(unsigned i=0;i<128;++i)s+=b[i];return (s&0xff)==0;}
    // P123-88A: the monitor on the link as its EDID's base block names it (VESA E-EDID 1.4, 3.4 and 3.10.3): bytes 8-9 the vendor, 10-11 the product, 12-15 the
    // serial number, 16 the week (0xff: 17 is the model's year), 17 the year - 1990, a text descriptor 0xfc the name, 0xff the serial number as text.
    // Everything is set anew: a second monitor in one boot kept the name of the first when it had none of its own.
    static void dpoWho(const struct hakios_dp_link *l,Sink *w) {
        bzero(w,sizeof(*w));
        const uint8_t *e=l->edid;
        if(l->edid_len<128 || !dpoEdidOk(e))return;
        w->vendor=uint32_t(e[8]<<8|e[9]);
        for(unsigned i=0;i<3;++i)w->mfr[i]=char('@'+((w->vendor>>(10-5*i))&31));
        w->product=uint32_t(e[10]|e[11]<<8);
        w->number=uint32_t(e[12])|uint32_t(e[13])<<8|uint32_t(e[14])<<16|uint32_t(e[15])<<24;
        w->week=e[16]==0xff?0:e[16];w->year=1990u+e[17];
        for(unsigned k=0;k<4;++k) {
            const uint8_t *x=e+54+18*k;
            if(x[0] || x[1] || (x[3]!=0xfc && x[3]!=0xff))continue;
            char *to=x[3]==0xfc?w->name:w->serial;
            unsigned n=0;
            for(;n<13 && x[5+n]>=0x20 && x[5+n]<0x7f;++n)to[n]=char(x[5+n]);
            while(n && to[n-1]==' ')--n;
            to[n]=0;
        }
    }
    // an EDID detailed timing descriptor for mode M (VESA E-EDID 1.4 3.10.2)
    static void dpoDtd(uint8_t *x,const hakios_dp_mode &m,uint32_t wMm,uint32_t hMm) {
        const uint32_t pc=m.pclk_khz/10,hb=uint32_t(m.hfp)+m.hsync+m.hbp,vb=uint32_t(m.vfp)+m.vsync+m.vbp;
        x[0]=uint8_t(pc);x[1]=uint8_t(pc>>8);x[2]=uint8_t(m.hdisplay);x[3]=uint8_t(hb);x[4]=uint8_t((m.hdisplay>>8)<<4|(hb>>8));
        x[5]=uint8_t(m.vdisplay);x[6]=uint8_t(vb);x[7]=uint8_t((m.vdisplay>>8)<<4|(vb>>8));x[8]=uint8_t(m.hfp);x[9]=uint8_t(m.hsync);
        x[10]=uint8_t((m.vfp&0xf)<<4|(m.vsync&0xf));x[11]=uint8_t((m.hfp>>8)<<6|(m.hsync>>8)<<4|(m.vfp>>4)<<2|(m.vsync>>4));
        x[12]=uint8_t(wMm);x[13]=uint8_t(hMm);x[14]=uint8_t(((wMm>>8)&0xf)<<4|((hMm>>8)&0xf));x[15]=x[16]=0;
        x[17]=uint8_t(0x18|(m.vsync_neg?0:4)|(m.hsync_neg?0:2));
    }
    // NativeFormat*Pixels: the EDID's preferred mode among the published ones (else the mode itself)
    uint32_t nativeW(uint32_t w) const {const hakios_dp_mode *p=dpoPreferred();return p?p->hdisplay:w;}
    uint32_t nativeH(uint32_t h) const {const hakios_dp_mode *p=dpoPreferred();return p?p->vdisplay:h;}
    const hakios_dp_mode *dpoPreferred() const {
        if(!fake || fakeMode!=4 || !dpoL)return nullptr;
        for(uint32_t i=0;i<dpoL->n_modes && i<HAKIOS_DP_MODES;++i)if(dpoL->modes[i].preferred && dpoFits(dpoL->modes[i]))return &dpoL->modes[i];
        return nullptr;
    }
    static int dpoPrepCb(void *ctx,const struct hakios_dp_link *l,uint64_t *pages,uint32_t max,uint32_t *count) {
        return static_cast<NativeLegacyDisplay *>(ctx)->dpoPrep(l,pages,max,count);
    }
    // A DP-out scan-out buffer of BYTES (wired kernel memory, zeroed, cleaned to memory: the DPU reads it around the cache).
    // DISP3 kit 4 (8 Dec), boot-arg icedpo_wc=1 (built in; =0 on a line: cached memory, each frame cleaned after its copy, as
    // before): write-combined instead (Normal non-cacheable): a pageable IOBufferMemoryDescriptor whose memory entry is made
    // kIOMapWriteCombineCache (its VM object's pages take VM_WIMG_WCOMB in every mapping), wired by prepare() for the DPU (the
    // descriptor's free() completes it), mapped write-combined. SURV8 MIRROR-EXTENDED.md 2 cause 2 ("sparkles / snow" where
    // content changes): with a cached buffer, dirty lines of the copy reach DRAM in any order while the non-coherent DPU reads
    // it, until the full clean after the copy ends; write-combined stores go out in the copy's own order and need no clean.
    // Method: UniXNU-caihong patches/xnu/opd2404-scanout-memory.patch and limingerf/UniXNU-tb710fu
    // 0002-tb710fu-scanout-writecombine.patch (APSL, pmap.c: their scan-out memory mapped Normal non-cacheable, WRITECOMB,
    // instead of Device: 4.78 s for 25 MB through Device memory). Ours needs no pmap change: our buffers are ordinary RAM and the
    // VM's own WCOMB cache mode does it. Sheng copies through a cacheable view and cleans (GopFramebuffer), as ours did.
    static bool wcOn() {static int on=-1;if(on<0){unsigned v=0;PE_parse_boot_argn("icedpo_wc",&v,sizeof v);on=v==1;}return on==1;}
    // INST17R5 A3, icedpo_nomode (default 1, =0 off: the 1920x1080 placeholder mode and the display attributes stay published while
    // the DP-out display is unplugged, as before). cinst17r1 (display made at boot, unplugged): 26.4 % late frames against 17.2 %
    // with no second display, so WindowServer / CoreDisplay still treat the unplugged display as worth compositing. Method: UniXNU
    // GopFramebuffer NativeLegacyDisplay.cpp:438-439 / 2168-2171 and UniXNU-sheng scripts/gen-board-abi.py:342-344
    // (BSD-2-Clause-Patent, already credited): the display exists before WindowServer starts and only the digital out state
    // (hotPlug_notify) says whether it is usable. Here, unplugged = hotPlug_notify(0) and an empty TimingElements / ColorElements
    // and no DisplayAttributes; dpoPrep publishes the link's modes and EDID, then fakePlug(true) notifies 1; an unplug notifies 0
    // first, then withdraws the modes. Fallback if WindowServer ignores a display with no mode (the swap counter "while unplugged"
    // stays above 0 and the late frames stay near 26 %): icedpo_nomode=0 (the placeholder mode with state 0, DISPLAY as in r4).
    static bool nomodeOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icedpo_nomode",&v,sizeof v);on=v!=0;}return on==1;}
    void withdrawModes(const char *why) {
        OSArray *timings=OSArray::withCapacity(1),*colors=OSArray::withCapacity(1);
        if(timings)setProperty("TimingElements",timings);
        if(colors)setProperty("ColorElements",colors);
        removeProperty("DisplayAttributes");
        OSSafeReleaseNULL(timings);OSSafeReleaseNULL(colors);
        dpoModes=0;
        IOLog("dpout: icedpo_nomode: %s (timing / colour elements empty, no display attributes)\n",why);
    }
    // icedpo_once (default 1, =0 off): fakePlug does nothing when the state is unchanged.
    static bool onceOn() {static int on=-1;if(on<0){unsigned v=1;PE_parse_boot_argn("icedpo_once",&v,sizeof v);on=v!=0;}return on==1;}
    bool dpoWcA,dpoWcB;   // the own surface / the back buffer is write-combined (no initializers: see validatedAt)
    bool dpoWc(const IOMemoryMap *m) const {return m && ((m==bootMapping && dpoWcA) || (m==dpoBack && dpoWcB));}
    IOMemoryMap *dpoSurface(uint64_t bytes,bool *wc) {
        *wc=false;
        if(wcOn()) {
            IOBufferMemoryDescriptor *ram=IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
                kIODirectionInOut|kIOMemoryPageable|kIOMapWriteCombineCache,(vm_size_t)bytes,PAGE_SIZE);
            IOMemoryMap *map=nullptr;
            if(ram && ram->prepare()==kIOReturnSuccess)map=ram->map(kIOMapAnywhere|kIOMapWriteCombineCache);
            OSSafeReleaseNULL(ram);   // (the map holds it; its free() completes the prepare)
            if(map && map->getVirtualAddress() && map->getLength()>=bytes) {
                bzero(reinterpret_cast<void *>(map->getVirtualAddress()),(size_t)bytes);
                __asm__ volatile("dsb sy" ::: "memory");
                IOByteCount length=0;
                const addr64_t pa=map->getPhysicalSegment(0,&length,kIOMemoryMapperNone);
                const unsigned wimg=pa?pmap_cache_attributes((unsigned int)(pa>>12))&0xff:0xffu;
                if(dpoWcSaid++<4)IOLog("dpout: icedpo_wc: %llu B write-combined, first page %#llx wimg %#x (6 = write-combined)\n",bytes,
                                       (unsigned long long)pa,wimg);
                *wc=true;
                return map;
            }
            OSSafeReleaseNULL(map);
            IOLog("dpout: icedpo_wc: no write-combined buffer of %llu B: a cached one\n",bytes);
        }
        IOBufferMemoryDescriptor *ram=IOBufferMemoryDescriptor::withOptions(kIODirectionInOut,(vm_size_t)bytes,PAGE_SIZE);
        IOMemoryMap *map=ram?ram->map():nullptr;
        OSSafeReleaseNULL(ram);
        if(!map || !map->getVirtualAddress() || map->getLength()<bytes){OSSafeReleaseNULL(map);return nullptr;}
        bzero(reinterpret_cast<void *>(map->getVirtualAddress()),(size_t)bytes);
        flush_dcache64((addr64_t)map->getVirtualAddress(),(unsigned)bytes,false);
        return map;
    }
    uint32_t dpoWcSaid;
    // DISP3 kit 3: the back buffer's 4 KiB pages for window half 0 (bsd/dev/hakios_iceland_dpu.c dpo_display, right after
    // dpoPrep on the same thread, which alone replaces dpoBack: no work loop needed); its size is the surface's
    static int dpoBackCb(void *ctx,uint64_t *pages,uint32_t max,uint32_t *count) {
        NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(ctx);
        *count=0;
        uint32_t width=0,height=0;self->getDisplayDimensions(&width,&height);
        const uint64_t bytes=uint64_t(width)*4*height;
        IOMemoryMap *map=self->dpoBack;
        if(!map || !bytes || map->getLength()<bytes)return -1;
        SegWalk walk(map);   // S13-004
        for(IOByteCount offset=0;offset<bytes;) {
            IOByteCount length=0;
            const addr64_t pa=walk.seg(offset,&length,map);
            if(!pa || (pa&0xfff) || !length)return -1;
            for(IOByteCount at=0;at<length && offset+at<bytes;at+=4096) {
                if(*count>=max)return -1;
                pages[(*count)++]=pa+at;
            }
            offset+=length;
        }
        return 0;
    }
    static void dpoPlugCb(void *ctx,int on) {
        NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(ctx);
        IOLog("dpout: hot plug %d\n",on);
        self->fakePlug(on!=0);
    }
    int dpoPrep(const struct hakios_dp_link *l,uint64_t *pages,uint32_t max,uint32_t *count) {
        *count=0;
        if(!l || l->chosen>=l->n_modes || !dpoFits(l->modes[l->chosen]))return -1;
        const hakios_dp_mode &m=l->modes[l->chosen];
        const uint32_t width=m.hdisplay,height=m.vdisplay;
        const uint64_t bytes=uint64_t(width)*4*height;
        uint32_t w=0,h=0;getDisplayDimensions(&w,&h);
        // DISP3 kit 4: also when icedpo_wc wants a write-combined surface and this one is not (startFake's placeholder)
        const bool needA=w!=width || h!=height || !bootMapping || bootMapping->getLength()<bytes || (wcOn() && !dpoWcA);
        // DISP3 kit 3: icedpo_dbuf's back buffer, the same size, made with the surface (and when it is missing)
        const bool needB=dbufOn() && (needA || !dpoBack || dpoBack->getLength()<bytes);
        IOMemoryMap *mapA=nullptr,*mapB=nullptr;
        bool wcA=false,wcB=false;
        if(needA && !(mapA=dpoSurface(bytes,&wcA))){IOLog("dpout: no RAM surface of %llu bytes\n",bytes);return -1;}
        if(needB && !(mapB=dpoSurface(bytes,&wcB)))IOLog("dpout: dbuf: no back buffer of %llu bytes: one buffer\n",bytes);
        if(mapA || mapB) {
            // the swap on the work loop, where the copies run: the old surface goes once nothing copies into it (the DPU stopped first)
            struct Swap {IOMemoryMap *a,*b;uint32_t w,h;bool wcA,wcB;} swap={mapA,mapB,width,height,wcA,wcB};
            IOWorkLoop *loop=getWorkLoop();
            auto action=[](OSObject *owner,void *arg,void *,void *,void *)->IOReturn {
                NativeLegacyDisplay *self=static_cast<NativeLegacyDisplay *>(owner);
                Swap *s=static_cast<Swap *>(arg);
                if(s->a) {
                    IOMemoryMap *old=self->bootMapping;
                    self->bootMapping=s->a;self->installBootDimensions(s->w,s->h);self->shadowValid=false;
                    bzero(self->barRect[1],sizeof(self->barRect[1]));   // DISP3 kit 1: a new buffer is all black
                    self->dpoWcA=s->wcA;                                // DISP3 kit 4
                    s->a=old;
                }
                if(s->b) {
                    IOMemoryMap *old=self->dpoBack;
                    self->dpoBack=s->b;bzero(self->barRect[0],sizeof(self->barRect[0]));
                    self->dpoWcB=s->wcB;
                    s->b=old;
                }
                self->dpoSel=0;
                return kIOReturnSuccess;
            };
            if(loop)loop->runAction(action,this,&swap);
            else action(this,&swap,nullptr,nullptr,nullptr);
            OSSafeReleaseNULL(swap.a);OSSafeReleaseNULL(swap.b);
            IOLog("dpout: RAM surface %ux%u -> %ux%u (%llu bytes)%s\n",w,h,width,height,bytes,
                  mapB?", and the back buffer (icedpo_dbuf)":"");
        }
        dpoWho(l,&dpoId);
        dpoL=l;
        dpoMhz=m.vrefresh_mhz;   // DISP3 kit 5: the refresh getRefreshAttributes reports with icedpo_vsync
        const bool published=publishDisplayAttributes(width,height);
        if(!dpoContainer){publishFakeContainer(width,height,l);dpoContainer=true;}
        dpoL=nullptr;
        IOLog("dpout: %s %s, %ux%u@%u.%03u: %u of the link's %u modes published%s\n",dpoId.mfr[0]?dpoId.mfr:"-",dpoId.name[0]?dpoId.name:"-",width,height,
              m.vrefresh_mhz/1000,m.vrefresh_mhz%1000,dpoModes,l->n_modes,published?"":" (attributes NOT published)");
        // P123-88A: (the serial number itself is nobody's business in a log)
        IOLog("dpout: claim %u (icedpo_scale), vendor %04x product %04x, serial number %s, week %u of %u\n",hakios_iceland_dpout_scale(),
              dpoId.vendor,dpoId.product,dpoId.number || dpoId.serial[0]?"yes":"no",dpoId.week,dpoId.year);
        SegWalk walk(bootMapping);   // S13-004
        for(IOByteCount offset=0;offset<bytes;) {
            IOByteCount length=0;
            const addr64_t pa=walk.seg(offset,&length,bootMapping);
            if(!pa || (pa&0xfff) || !length)return -1;
            for(IOByteCount at=0;at<length && offset+at<bytes;at+=4096) {
                if(*count>=max)return -1;
                pages[(*count)++]=pa+at;
            }
            offset+=length;
        }
        return 0;
    }
    // The watch: each second the schedule, every 10 s the report (said when it changed) for kFakeReportS s; three thumbnails.
    void fakeRun() {
        pianodp::FakeArgs args;
        // DP10: icedpfake=4 (the DP-out display) follows the link: no schedule (args.dp 0)
        args.dp=fakeMode==4?0:1;args.boot=fakeMode==1;args.plug=fakeMode==1?0:kFakePlugS;args.unplug=fakeMode==3?kFakeUnplugS:0;args.cycles=fakeMode==3?2:0;
        const pianodp::FakeConfig config=pianodp::fakeConfig(args);
        const uint32_t events=pianodp::plugEvents(config);
        IOLog("dpfake: icedpfake=%u: %s; %u hot plug step(s) from the panel's first accepted swap (at most %u s)\n",fakeMode,
              config.atBoot?"connected from the start":"disconnected until the schedule plugs it",events,kFakeAnchorMaxS);
        uint32_t anchor=0,step=0,thumbs=0,thumbAt=0;
        char last[kFakeLine]="";
        for(uint32_t second=1;second<=kFakeReportS;second++) {
            IOSleep(1000);
            if(!anchor && (native_legacy_swapstat[0] || second>=kFakeAnchorMaxS)) {
                anchor=second;
                if(events)IOLog("dpfake: %u s: the schedule starts (%s)\n",second,native_legacy_swapstat[0]?"the panel's first swap":"no panel swap yet");
            }
            while(anchor && step<events) {
                const pianodp::PlugStep s=pianodp::plugStep(config,step);
                if(!s.valid || second<anchor+s.atS)break;
                fakePlug(s.connect);step++;
                IOLog("dpfake: %u s: hot plug %u, %u s into the schedule (connection %u of %u)%s\n",second,s.connect?1u:0u,s.atS,
                      s.plugNumber,config.cycles,step<events?"":"; the schedule is done");
            }
            if(!(second%10))fakeReport(second,last,sizeof(last),thumbs,thumbAt);
        }
        IOLog("dpfake: %u s: the watch ends\n",kFakeReportS);
    }
    // One look at the RAM surface (FNV-1a of every pixel, the lit share) and the counters; a line when anything changed. The power
    // words: the system's, the render server's, powered (as disp-sleep's line names them).
    void fakeReport(uint32_t second,char *last,size_t lastSize,uint32_t &thumbs,uint32_t &thumbAt) {
        if(!bootMapping)return;
        const volatile uint32_t *px=reinterpret_cast<const volatile uint32_t *>(bootMapping->getVirtualAddress());
        uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
        const uint64_t pixels=uint64_t(width)*height;
        if(!pixels || pixels*4>bootMapping->getLength())return;
        uint32_t hash=2166136261u;uint64_t lit=0;
        for(uint64_t i=0;i<pixels;++i){const uint32_t p=px[i];hash=(hash^p)*16777619u;if(p&0xffffff)++lit;}
        const uint64_t perMille=lit*1000/pixels;
        auto self=reinterpret_cast<const unsigned char *>(this);
        uint32_t words[3]={};memcpy(&words[0],self+kLegacySystemPower,4);memcpy(&words[1],self+kLegacyApiPower,4);memcpy(&words[2],self+kLegacyHardwarePowered,4);
        char line[kFakeLine];
        // iceland DP3: and the 'b3a8' frames: converted, retired unconverted, failed, refused (the last refusal's code), slowest
        snprintf(line,sizeof(line),"plugged %u (+%u -%u), opens %u/%u, modes %u, power %u/%u/%u, swaps %u ok %u refused (%u; %u while unplugged), %u copied "
                 "(%u us max), b3a8 %u conv %u skip %u fail %u refused (%u; %u us max), blank %u, retired %u, ticks %u; RAM %08x %llu.%llu%% lit",
                 fakePlugged?1u:0u,dpf[kFkPlugs],dpf[kFkUnplugs],
                 dpf[kFkOpens],dpf[kFkOpenFails],dpf[kFkModes],words[0],words[1],words[2],dpf[kFkAccepted],dpf[kFkRefused],dpf[kFkReason],dpf[kFkUnplugSwaps],
                 dpf[kFkCopies],dpf[kFkCopyUsMax],dpf[kFkXr],dpf[kFkXrSkips],dpf[kFkXrFails],dpf[kFkXrRefused],dpf[kFkXrBad],dpf[kFkXrUsMax],
                 dpf[kFkBlank],dpf[kFkRetired],dpf[kFkTicks],hash,perMille/10,perMille%10);
        if(strcmp(line,last)){IOLog("dpfake: %u s: %s\n",second,line);strlcpy(last,line,lastSize);}
        if(fakeMode==4)dpoReport(second);   // DISP3: the DP-out counters (icequiet=0 only)
        if(lit && thumbs<3 && second>=thumbAt){thumbs++;thumbAt=second+120;fakeThumb(second,px,width,height,perMille);}
    }
    // DISP3: one counter line for DP-out, said every 10 s when it changed, only with icequiet=0 (ICEQUIET_STATS: quiet by
    // default, as the other periodic statistics): mirror frames (letterboxed copies) and bar fills, geometry refusals, the
    // per-swap copy time (last / max, us).
    char dpoLast[kFakeLine];   // no initializer (see validatedAt)
    uint32_t dpoCopyUsLast;
    void dpoReport(uint32_t second) {
        char line[kFakeLine];
        // DISP3 kit 3: + the double buffer's flips, the waits for a latch before a copy (and the longest), the longest flip to
        // latch, latch timeouts, the DPU lock busy, frames dropped, INTF_0 underruns seen at a swap, SRC0 not read back
        uint32_t st[10];hakios_iceland_dpout_stats(st,10);
        snprintf(line,sizeof(line),"mirror %u frames %u bar fills, geometry refused %u; copy %u us last %u max; dbuf flips %u, "
                 "latch waits %u (%u us max), flip-latch %u us max, timeouts %u, busy %u, dropped %u; INTF_0 underruns %u; "
                 "SRC0 not read back %u; vsync ticks %u at %u mHz; fence waits %u (%u us) timeouts %u; stuck-flip recoveries %u, consecutive timeouts max %u",letterFrames,letterBars,geometryRefusals,dpoCopyUsLast,
                 dpf[kFkCopyUsMax],st[0],st[1],st[2],st[3],st[4],st[5],dpoDrops,st[6],st[7],dpoTicks,dpoMhz,dpf[kFkFenceWaits],dpf[kFkFenceWaitUs],dpf[kFkFenceTimeouts],st[8],st[9]);
        if(!strcmp(line,dpoLast))return;
        strlcpy(dpoLast,line,sizeof(dpoLast));
        icequiet_stat(IOLog,"dpout: %u s: %s\n",second,line);
    }
    // piano's thumbnail (NativeGopDisplay.cpp logThumbnail, BSD-2-Clause-Patent): kRows lines of kCols characters, each cell's mean
    // luma as one of " .:-=+*#%@" (dark to bright), from every fourth pixel of every fourth row.
    void fakeThumb(uint32_t second,const volatile uint32_t *px,uint32_t width,uint32_t height,uint64_t perMille) {
        static constexpr unsigned kCols=48,kRows=27;
        static const char kRamp[]=" .:-=+*#%@";
        const uint32_t cw=width/kCols,ch=height/kRows;
        uint32_t *cells=static_cast<uint32_t *>(IOMallocZero(2*kCols*kRows*sizeof(uint32_t)));
        if(!cells || !cw || !ch){if(cells)IOFree(cells,2*kCols*kRows*sizeof(uint32_t));return;}
        uint64_t r=0,g=0,b=0,n=0;
        for(uint32_t y=0;y<kRows*ch;y+=4)for(uint32_t x=0;x<kCols*cw;x+=4) {
            const uint32_t p=px[uint64_t(y)*width+x],pr=(p>>16)&0xff,pg=(p>>8)&0xff,pb=p&0xff;
            r+=pr;g+=pg;b+=pb;n++;
            const unsigned cell=(y/ch)*kCols+x/cw;
            cells[cell]+=(pr*77+pg*150+pb*29)>>8;cells[kCols*kRows+cell]++;
        }
        if(!n)n=1;
        IOLog("dpfake: thumb at %u s: %ux%u, %llu.%llu%% lit, mean #%02llx%02llx%02llx, %ux%u cells of %ux%u px, ramp \" .:-=+*#%%@\"\n",
              second,width,height,perMille/10,perMille%10,r/n,g/n,b/n,kCols,kRows,cw,ch);
        char text[kCols+1];
        for(unsigned row=0;row<kRows;row++) {
            for(unsigned column=0;column<kCols;column++) {
                const unsigned cell=row*kCols+column,count=cells[kCols*kRows+cell];
                const uint32_t luma=count?cells[cell]/count:0;
                text[column]=kRamp[luma*10/256];
            }
            text[kCols]=0;
            IOLog("dpfake: thumb %02u |%s|\n",row,text);
        }
        IOFree(cells,2*kCols*kRows*sizeof(uint32_t));
    }
    // ---- iceland DP3 (icedpfake only): Core Animation's 'b3a8' frames on the fake display (DpFakeB3a8.h) ----------------------
    // The surface's two planes as the collection's per-plane accessors give them, checked against memBytes of memory for the
    // display's width x height (DpFakeB3a8.h dpf_b3a8_check: format, two planes, sizes, equal offset words, rows, every row inside
    // the memory). out (optional) receives the planes. A refusal is counted, its code kept, the first four said.
    // ---- iceland DP5: the format Core Animation gave this display, said once per connection (the plug count + 1: connection 0 is
    // the time before the first plug), from validateSwap's surface (a blank swap has none). 'BGRA' after DP5's IOMFBSupportsICC =
    // false; 'b3a8' or '&b38' would mean the ICC branch is still taken. Fake only.
    void fakeFormatSeen(uint32_t format,uint32_t planes,OSObject *surface) {
        const uint32_t key=dpf[kFkPlugs]+1;
        if(dpf[kFkFormatSaid]==key)return;
        dpf[kFkFormatSaid]=key;
        char cc[5];
        for(unsigned i=0;i<4;++i){const char c=char((format>>(24-8*i))&0xff);cc[i]=(c>=0x20 && c<0x7f)?c:'.';}
        cc[4]=0;
        IOLog("dpfake: connection %u (plugged %u): Core Animation's first surface for this display is '%s' (%08x), %u planes, "
              "%llux%llu\n",key-1,fakePlugged?1u:0u,cc,format,planes,native_legacy_surface_width(surface),native_legacy_surface_height(surface));
    }
    bool fakeXrLayout(OSObject *surface,uint64_t memBytes,uint32_t width,uint32_t height,dpf_plane *out) {
        dpf_plane p[2];
        for(uint32_t i=0;i<2;++i) {
            p[i].width=native_legacy_surface_plane_width(surface,i);p[i].height=native_legacy_surface_plane_height(surface,i);
            p[i].offset=native_legacy_surface_plane_offset(surface,i);p[i].offset2=native_legacy_surface_plane_offset2(surface,i);
            p[i].stride=native_legacy_surface_plane_stride(surface,i);p[i].size=native_legacy_surface_plane_size(surface,i);
            p[i].element=native_legacy_surface_plane_element(surface,i);
        }
        const uint32_t planes=native_legacy_surface_planes(surface);
        const int bad=dpf_b3a8_check(native_legacy_surface_format(surface),planes,p,width,height,memBytes);
        if(out){out[0]=p[0];out[1]=p[1];}
        if(!bad)return true;
        dpf[kFkXrBad]=uint32_t(bad);
        if(dpf[kFkXrRefused]++<4)
            IOLog("dpfake: b3a8 surface refused (%d) for %ux%u: %u planes; plane 0 %llux%llu at %llu/%llu, %llu B a row, size %llu, %u B "
                  "a pixel; plane 1 %llux%llu at %llu/%llu, %llu B a row, size %llu, %u B a pixel; memory %llu\n",bad,width,height,planes,
                  p[0].width,p[0].height,p[0].offset,p[0].offset2,p[0].stride,p[0].size,p[0].element,
                  p[1].width,p[1].height,p[1].offset,p[1].offset2,p[1].stride,p[1].size,p[1].element,memBytes);
        return false;
    }
    // A validated 'b3a8' swap on the fake display, from kickOnce (the family's gate or the work loop; never an interrupt). At most one
    // conversion each 1/60 s: a swap sooner than that after the last converted one is retired unconverted (the RAM keeps the last
    // frame). The planes are read again against the mapping actually made, every row is bounded by it, the alpha plane is not read.
    // Any failure retires the swap too (a fake display must never hold the compositor), counted and said four times.
    uint64_t fakeXrAt;   // no initializer (see validatedAt)
    void fakeXrFrame(const OriginalLegacySwapRequest *request,OSObject *surface) {
        cpuRetired=false;
        const uint64_t now=mach_absolute_time();
        uint64_t sinceNs=0;absolutetime_to_nanoseconds(now-fakeXrAt,&sinceNs);
        if(fakeXrAt && sinceNs<kFakeXrMinNs){dpf[kFkXrSkips]++;transferred=true;endCopy(request);return;}
        IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);
        uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
        PE_Video video={};
        dpf_plane planes[2]={};
        IOMemoryMap *source=nullptr;
        const char *why=nullptr;
        if(!memory || !memory->metaCast("IOMemoryDescriptor") || !fakeXrLayout(surface,memory->getLength(),width,height,planes))why="layout";
        else if(scanVideo(&video) || video.v_baseAddr!=bootMapping->getPhysicalAddress() || video.v_width!=width || video.v_height!=height ||
                video.v_depth!=32 || !native_legacy_surface_bounds(width,height,video.v_rowBytes,bootMapping->getLength(),bootMapping->getLength()))
            why="RAM surface";
        else if(!dpoBegin())why="the last flip not latched: dropped";   // DISP3 kit 3: the buffer not on the screen
        else {
            SourceView *view=sourceView(surface,memory);   // fb-view=1|2: the surface's kept view (one reference released below)
            source=view?view->map:memory->map(kIOMapAnywhere|kIOMapReadOnly|viewCache());
            if(view && source)source->retain();
            const uint64_t end0=source?dpf_plane_end(&planes[0],width,height,4):0;
            if(!source || !source->getVirtualAddress() || dpf_b3a8_check(DPF_B3A8,2,planes,width,height,source->getLength())!=DPF_OK ||
               !end0 || end0-planes[0].offset>UINT32_MAX)why="mapping";
            else {
                // the GPU wrote plane 0 behind the processor's cache: clean and invalidate the rows read, then convert
                flush_dcache64((addr64_t)(source->getVirtualAddress()+planes[0].offset),unsigned(end0-planes[0].offset),false);
                const uint64_t start=mach_absolute_time();
                if(!dpf_b3a8_convert(reinterpret_cast<uint32_t *>(outMap()->getVirtualAddress()),outMap()->getLength(),video.v_rowBytes,
                    reinterpret_cast<const void *>(source->getVirtualAddress()),source->getLength(),2,planes,width,height,0,height))why="convert";
                else {
                    __asm__ volatile("dsb sy" ::: "memory");
                    setDrawn(0,0,width,height);   // DISP3 kit 1: no bars left in this buffer
                    uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time()-start,&ns);
                    const uint32_t us=uint32_t(ns/1000);if(us>dpf[kFkXrUsMax])dpf[kFkXrUsMax]=us;
                    fakeXrAt=now;
                    dpoClean();   // DP10
                    if(!dpf[kFkXr]++)
                        IOLog("dpfake: first b3a8 frame converted into the RAM surface in %u us: plane 0 at %llu, %llu B a row (size %llu, %u B "
                              "a pixel), plane 1 at %llu, %llu B a row (size %llu, %u B a pixel), memory %llu\n",us,planes[0].offset,
                              planes[0].stride,planes[0].size,planes[0].element,planes[1].offset,planes[1].stride,planes[1].size,
                              planes[1].element,source->getLength());
                }
            }
        }
        OSSafeReleaseNULL(source);
        if(why && dpf[kFkXrFails]++<4)IOLog("dpfake: b3a8 frame not converted (%s): the swap retires unconverted\n",why);
        transferred=true;
        endCopy(request);
    }
    // Family slots whose IOMobileFramebufferLegacy code answers kIOReturnUnsupported and that macOS's display clients call to bring
    // the display up, implemented as the virtual-machine display does. The mode is the one color and timing element published
    // above; the active size stays the GOP mode the backend scans out.
    // icedisp_remap (default 0, as Apple Silicon; icedisp_remap=6 restores the old answer): a non-zero remap mode makes QuartzCore's
    // copy_surface turn Metal cloning off and require AppleM2Scaler, which freezes a display while mirroring. Method: UniXNU
    // GopFramebuffer 961555df (NativeLegacyDisplay.cpp, BSD-2-Clause-Patent, sheng's org); the setter below is kept. Both the panel and
    // the DP-out instance answer it.
    static uint32_t remapDefault() {static int v=-1;if(v<0){unsigned w=0;PE_parse_boot_argn("icedisp_remap",&w,sizeof w);v=int(w);}return uint32_t(v);}
    uint32_t colorRemapMode=remapDefault();   // what the family's get_color_remap_mode answers before any change
    // iceland w6-disp2, icedisp_rates=1: applies rateDiv (declared with the tick) from setDigitalOutMode on the family's thread.
    // The change is made on the work loop, where the tick and its interval live.
    void setRateDivider(unsigned div) {
        struct Args {NativeLegacyDisplay *display;unsigned div;} args={this,div};
        IOWorkLoop *loop=getWorkLoop();
        auto action=[](OSObject *,void *a0,void *,void *,void *)->IOReturn {
            Args *a=static_cast<Args *>(a0);a->display->applyRateDivider(a->div);return kIOReturnSuccess;
        };
        if(loop)loop->runAction(action,this,&args);else applyRateDivider(div);
    }
    void applyRateDivider(unsigned div) {   // the work loop
        if(!div || div>4)div=1;
        if(div==rateDiv)return;
        rateDiv=div;
        const unsigned hz=native_legacy_refresh_hz();
        if(!hz || hz>240 || !vsyncTimer)return;
        uint64_t interval=0;nanoseconds_to_absolutetime(1000000000ull*div/hz,&interval);
        vsyncInterval=interval;
        // The lock's nominal interval is what its k follows: twice the panel's period is a tick on every second refresh.
        if(lockMode)lockNominal=interval;
        // The next tick at the new period, from now: the lock reads the panel's phase again and places the one after it.
        vsyncNext=mach_absolute_time()+interval;wakeTick(vsyncNext);
        IOLog("disp: rate: timing %u:the refresh tick every %u panel refresh%s (%u Hz)\n",
              unsigned(kDisplayTimingID)+(div==2?1u:0u),div,div==1?"":"es",hz/div);
    }
    IOReturn setDigitalOutMode(uint32_t colorID,uint32_t timingID) override {
        if(fake && fakeMode==4) {   // iceland DP10: the DP-out display: any published mode of the link
            const uint32_t k=timingID-uint32_t(kDpoTimingID);
            if(colorID!=kDisplayColorID || timingID<kDpoTimingID || k>=dpoModes)return kIOReturnBadArgument;
            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
            setProperty("DisplayWidth",width,32);setProperty("DisplayHeight",height,32);setProperty("DPTimingModeId",timingID,32);
            if(dpf[kFkModes]++<16)IOLog("dpout: mode set: timing %u = link mode %u%s\n",timingID,dpoIndex[k],
                                        k==dpoCurrent?" (the link's own)":": asked of the link; unplug, resize, plug follow");
            if(k!=dpoCurrent)(void)hakios_iceland_dpout_set_mode(dpoIndex[k]);
            return kIOReturnSuccess;
        }
        if(fake) {   // iceland DP2: WindowServer sets the fake display's one mode (the first eight said)
            const bool ours=colorID==kDisplayColorID && timingID==kDisplayTimingID;
            if(dpf[kFkModes]++<8)IOLog("dpfake: mode set: color %u timing %u: %s\n",colorID,timingID,ours?"taken":"refused");
            if(!ours)return kIOReturnBadArgument;
            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
            setProperty("DisplayWidth",width,32);setProperty("DisplayHeight",height,32);setProperty("DPTimingModeId",timingID,32);
            return kIOReturnSuccess;
        }
        // iceland w6-disp2, icedisp_rates=1: both published timings name the same panel size, so accepting the second one only moves
        // the compositor's tick (the swap info's period, and the refresh attributes getRefreshAttributes reports) to every second
        // refresh; the panel keeps scanning at its own rate. Without the boot-arg the function is what it was.
        if(ratesOn() && colorID==kDisplayColorID && (timingID==kDisplayTimingID || timingID==kDisplayTimingID+1)) {
            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
            setProperty("DisplayWidth",width,32);setProperty("DisplayHeight",height,32);setProperty("DPTimingModeId",timingID,32);
            setRateDivider(timingID==kDisplayTimingID?1:2);
            return kIOReturnSuccess;
        }
        if(colorID!=kDisplayColorID || timingID!=kDisplayTimingID)return kIOReturnBadArgument;
        uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
        setProperty("DisplayWidth",width,32);setProperty("DisplayHeight",height,32);setProperty("DPTimingModeId",timingID,32);
        return kIOReturnSuccess;
    }
    IOReturn setDisplayDevice(uint32_t) override {return kIOReturnSuccess;}
    // No gamma hardware: the scanout is the surface as given. The family's get_gamma_table keeps answering unsupported.
    IOReturn setGammaTable(void *) override {return kIOReturnSuccess;}
    IOReturn setColorRemapMode(uint32_t mode) override {colorRemapMode=mode;return kIOReturnSuccess;}
    bool remapSaid;   // no initializer (see validatedAt)
    IOReturn getColorRemapMode(uint32_t *mode) override {
        if(!mode)return kIOReturnBadArgument;
        *mode=colorRemapMode;
        if(!remapSaid){remapSaid=true;IOLog("disp: colour remap %u (icedisp_remap) on the %s display\n",colorRemapMode,fake?"DP-out":"panel");}
        return kIOReturnSuccess;
    }
    // No color matrix hardware either; the compositor's matrix is accepted, as the virtual-machine display accepts it.
    IOReturn swapSetColorMatrix(void *,uint32_t,uint32_t) override {return kIOReturnSuccess;}
#endif
#define LEAF(n) __attribute__((noreturn,noinline)) void opaque##n() override { native_legacy_backend_guard(n,this,__builtin_return_address(0)); }
    NATIVE_LEGACY_LEAVES(LEAF)
#undef LEAF
};
OSDefineMetaClassAndStructors(NativeLegacyDisplay,IOMobileFramebufferLegacy)
// K2 E-7: under gSnapshotLock, so stop() / free() cannot clear and drop the display while the copy runs.
extern "C" void native_legacy_direct_snapshot(void) {
    IOLock *lock=__atomic_load_n(&gSnapshotLock,__ATOMIC_ACQUIRE);
    if(!lock)return;
    IOLockLock(lock);
    if(NativeLegacyDisplay *d=__atomic_load_n(&gDirectDisplay,__ATOMIC_ACQUIRE))d->snapshot();
    IOLockUnlock(lock);
}
IOService *native_legacy_display_allocate(void) {return new NativeLegacyDisplay;}
// iceland w2-vsync: the notification types that have a client now, one bit a type. The family keeps one client queue a type (0 to 11),
// 16 bytes apart; the vsync queue (type 5) is kLegacyVsyncClients. Read without the gate, for the report only.
extern "C" uint32_t native_legacy_notify_types(const void *display) {
    uint32_t mask=0;
    for(unsigned type=0;display && type<12;++type) {
        const void *head=nullptr;memcpy(&head,static_cast<const unsigned char *>(display)+kLegacyVsyncClients-80+16*type,sizeof(head));
        if(head)mask|=1u<<type;
    }
    return mask;
}
extern "C" void native_legacy_gpu_complete(void *display,int status) {if(display)static_cast<NativeLegacyDisplay *>(display)->gpuComplete(status);}
