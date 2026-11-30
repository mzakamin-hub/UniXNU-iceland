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
// GAINS-LD D1 (bsd/dev/hakios_iceland_dpu.c): icedpu_ssip=1|2, kaanapali's MDP SS IP clock read / set at the display's start
extern "C" void hakios_iceland_dpu_ssip(void);
extern "C" bool hakios_iceland_dpu_flip(uint32_t iova);
extern "C" bool hakios_iceland_dpu_flushed(void);
extern "C" bool hakios_iceland_dpu_faulted(void);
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
// iceland w6-perf, vsync-lock=1: the panel's frame counter and the time since its refresh began (read only, bsd/dev/hakios_iceland_dpu.c)
extern "C" bool hakios_iceland_dpu_refresh_probe(void);
extern "C" bool hakios_iceland_dpu_refresh(uint32_t *frame,uint64_t *since_ns,uint32_t *since_q16);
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
#endif
static volatile uint32_t native_legacy_dpu_probe;   // 1 once dpu-scanout-probe=1 has run (macOS, probeDpu)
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
    for(IOByteCount offset=0,length=0;offset<memory->getLength() && segments<100000;offset+=length,++segments) {
        const addr64_t pa=memory->getPhysicalSegment(offset,&length,kIOMemoryMapperNone);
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
    unsigned mode=1;PE_parse_boot_argn("fb-half",&mode,sizeof(mode));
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
class NativeLegacyDisplay : public IOMobileFramebufferLegacy {
    OSDeclareDefaultStructors(NativeLegacyDisplay)
    IOMemoryMap *bootMapping=nullptr;
    void *shadow=nullptr;uint64_t shadowBytes=0;bool shadowValid=false;
    bool primary=false;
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
    void removeValidated(const OriginalLegacySwapRequest *request) {for(unsigned i=0;i<8;++i)if(validated[i]==request){validated[i]=nullptr;validatedAt[i]=0;traceRequestIds[i]=0;scaledWidth[i]=0;scaledHeight[i]=0;}}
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
    // iceland w6-disp2, icedisp_scaler=1: how many swaps were refused for their geometry alone have been said (the first 8).
    unsigned geometryRefusals=0;
    static uint64_t nowUs() {uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time(),&ns);return ns/1000;}
    unsigned validatedCount() const {unsigned n=0;for(auto entry: validated)if(entry)++n;return n;}
    void stat(unsigned index) {native_legacy_swapstat[index]=native_legacy_swapstat[index]+1;}
    void note(unsigned event,int slot,const OriginalLegacySwapRequest *request) {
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
        static int64_t half=-1;const unsigned mode=argOnce(half,"fb-half",1);       // CHK D5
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
    uint32_t lockSwaps=0,lockF0=0;
    uint64_t lockT0=0,lockPeriodQ16=0,lockLastStart=0,lockErrUs=0,lockErrN=0;
    unsigned lockK=1;
    static constexpr uint64_t kLockLeadUs=250;    // after the refresh began, so the tick reads a small, fresh time since it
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
        if(!hakios_iceland_dpu_flip(iova))directFailed();
    }
    bool directLatched() {return hakios_iceland_dpu_latch2_on()?hakios_iceland_dpu_latched2():hakios_iceland_dpu_flushed();}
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
    // A fault in the bank (hakios_iceland_dpu_faulted put the pipes back on the panel memory and turned translation off): the
    // copy from now on. The slots let go of their surfaces.
    void directFailed() {
        if(!directOn)return;
        directOn=false;directBoot=true;shownSlot=-1;retiringSlot=-1;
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
        for(IOByteCount offset=0;offset<memory->getLength() && ok;) {
            IOByteCount length=0;
            const addr64_t pa=memory->getPhysicalSegment(offset,&length,kIOMemoryMapperNone);
            if(!pa || (pa&0xfff) || !length){ok=false;break;}
            for(IOByteCount at=0;at<length && offset+at<memory->getLength();at+=4096)directPages[count++]=pa+at;
            offset+=length;
        }
        const uint32_t iova=ok?native_ufs_dpu_map(unsigned(pick),directPages,count):0;
        if(!iova){memory->complete();native_legacy_direct[2]=native_legacy_direct[2]+1;return -1;}
        surface->retain();memory->retain();
        slot={surface,memory,iova,directClock,directPages[0],{},0};
        // perf1 (icedtr_scanw=1): one word in each of kScanwSamples evenly spaced pages, at a different column in each page
        for(unsigned i=0;i<kScanwSamples && count;++i)
            slot.sample[slot.samples++]=directPages[(uint64_t(2*i+1)*count)/(2*kScanwSamples)]+((0x100+i*0xf0)&0xff8);
        native_legacy_direct[1]=native_legacy_direct[1]+1;
        return pick;
    }
    // A provider's failed query is not completion. Poll without blocking the display work loop;
    // a slow GPU leaves the previous frame on screen until completion or family cancellation.
    bool traceGpuComplete=false;
    bool gpuWrote(const OriginalLegacySwapRequest *request) {
        traceGpuComplete=false;
        if(fenceFor!=request) {
            fenceFor=request;fenceTarget=0;fenceSince=0;fenceCaptured=false;fenceSlow=false;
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
            // CHK D2, icegop_fencewait=1 (default 0: 50 ms, as before): a late fence is not taken for done at 50 ms (the frame
            // would be scanned while the GPU still draws it; UniXNU-caihong 9977d5de CH-D2); the wait goes on to 1 s, then gives up
            // as before (a stuck GPU slows the display, never stops it)
            if(late>=(fenceWait()?1000000000ull:50000000ull)) {
                native_legacy_direct[12]=native_legacy_direct[12]+1;fenceFor=nullptr;
                if(fenceWait())IOLog("icegop: icegop_fencewait=1: a fence 1 s late: the frame goes (%u so far)\n",native_legacy_direct[12]);
                return true;
            }
        }
#endif
        if(known && !fenceCaptured) {
            fenceTarget=submitted;fenceCaptured=true;
        }
        if(known && int32_t(retired-fenceTarget)>=0) {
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
            fenceFor=nullptr;return true;
        }
        if(!fenceSince) {fenceSince=mach_absolute_time();native_legacy_direct[9]=native_legacy_direct[9]+1;stat(6);note(2,-1,request);}
        uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time()-fenceSince,&ns);
        if(ns>=250000000ull && !fenceSlow) {
            gpuTraceEvent(GpuTraceDisplayFence,0,traceId(request),2,fenceTarget,submitted,retired,ns,detail[0],detail[1],detail[2]);
            native_legacy_direct[12]=native_legacy_direct[12]+1;
            fenceSlow=true;
        }
        gpuTraceEvent(GpuTraceDisplayFence,0,traceId(request),known?3:4,fenceTarget,submitted,retired,ns,detail[0],detail[1],detail[2]);
        fenceTimer->setTimeoutUS(fastPoll()?100:200);
        return false;
    }
    // kit2 g-gpu D7: GopFramebuffer PR #10 (open, not in sheng's tree; BSD-2-Clause-Patent): the direct-scanout fence poll
    // 100 us (was 200) and the latch poll 200 us (was 500), less wake latency after the GPU's completion at 120 Hz.
    // icegop_poll=1 takes PR #10's values; default 0 = sheng's (the PR is not merged).
    static bool fastPoll() {static int on=-1;if(on<0){unsigned v=0;PE_parse_boot_argn("icegop_poll",&v,sizeof v);on=v==1;}return on==1;}
    // CHK D2: icegop_fencewait=1 (above); CHK D1: icefb_wcview=1, the CPU views of a surface leave its page attribute alone
    // (kIOMapDefaultCache, caihong's preserveCache) while the direct path is on, instead of mapping it copyback (default 0: as before)
    static bool fenceWait() {static int on=-1;if(on<0)on=hakios_chk_word("icegop_fencewait",0x10);return on==1;}
    static bool wcView() {static int on=-1;if(on<0)on=hakios_chk_word("icefb_wcview",0x4);return on==1;}
    IOOptionBits viewCache() const {return wcView() && directOn?kIOMapDefaultCache:kIOMapCopybackCache;}
    bool latchLate;               // CHK D2: this latch's 50 ms mark counted (no initializer: IOKit objects are allocated zeroed)
    static void fenceFired(OSObject *owner,IOTimerEventSource *) {static_cast<NativeLegacyDisplay *>(owner)->fenceTick();}
    void fenceTick() {transferred=false;kickSwapQueue();}
    static void latchFired(OSObject *owner,IOTimerEventSource *) {static_cast<NativeLegacyDisplay *>(owner)->latchTick();}
    void latchTick() {
        if(!latchRequest)return;
        uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time()-latchStart,&ns);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        // iceland w2-direct: the bank's FSR at every latch; a fault ends the direct path (the frame is let go, the copy follows)
        if(hakios_iceland_dpu_faulted()) {
            directFailed();pendingSlot=-1;
            const OriginalLegacySwapRequest *request=latchRequest;latchRequest=nullptr;
            finishTransfer(request,true);return;
        }
#endif
        const bool latched=directLatched();
        gpuTraceEvent(GpuTraceDisplayLatch,0,traceId(latchRequest),latched?0:1,ns,shownSlot,pendingSlot);
        if(!latched && ns<50000000ull){latchTimer->setTimeoutUS(fastPoll()?200:500);return;}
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
        const uint32_t us=uint32_t(ns/1000);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        hakios_iceland_dpu_trace_latch(traceId(latchRequest),latched,us);     // gains2: icedtr
#endif
        if(us>native_legacy_direct[4])native_legacy_direct[4]=us;
        native_legacy_direct[5]=native_legacy_direct[5]+us;
        shownSlot=pendingSlot;pendingSlot=-1;
        stat(10);note(5,shownSlot,latchRequest);
        const OriginalLegacySwapRequest *request=latchRequest;latchRequest=nullptr;
        finishTransfer(request,true);
    }
    // Back to the boot loader's memory (the blank frame and the copy are drawn there).
    void directToBoot() {
        if(!directOn || directBoot)return;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        hakios_iceland_dpu_trace_next(0,0);                                  // gains2: icedtr (the panel memory)
        if(hakios_iceland_dpu_fix())retiringSlot=shownSlot;                  // gains2: icedtr_fix=1
        flip(hakios_iceland_dpu_panel_iova(),directPanelStride);
        directBoot=true;shownSlot=-1;
#else
        flip(kBootIova,kBootStride);directBoot=true;shownSlot=-1;
#endif
        native_legacy_direct[8]=native_legacy_direct[8]+1;
    }
    bool vsyncWanted() const {
        const void *head=nullptr;memcpy(&head,reinterpret_cast<const unsigned char *>(this)+kLegacyVsyncClients,sizeof(head));return head;
    }
    // Selector 72's registration of a vsync client ends in kickSwapQueue (slot 290), which arms the tick; the tick stops by itself once
    // the last client is removed.
    void armVsync() {
        if(!vsyncTimer || vsyncArmed || !(kVsyncFree || vsyncWanted()))return;
        vsyncArmed=true;vsyncNext=mach_absolute_time()+vsyncInterval;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(lockMode) {
            // vsync-lock: a tick at once, so the first swap after an idle spell reports this refresh, not one from before it
            vsyncNext=mach_absolute_time();lockBusyAt=vsyncNext;lockSwaps=native_legacy_swapstat[0];
            if(lockStopped){lockStopped=false;lockCount(4);}
        }
#endif
        vsyncTimer->wakeAtTime(vsyncNext);native_legacy_vsync_observed(0,vsyncHz);
    }
    static void vsyncFired(OSObject *owner,IOTimerEventSource *) {static_cast<NativeLegacyDisplay *>(owner)->vsyncTick();}
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    static void lockCount(unsigned index,uint64_t by=1) {native_legacy_lock[index]=native_legacy_lock[index]+by;}
    static uint64_t absToUs(uint64_t t) {uint64_t ns=0;absolutetime_to_nanoseconds(t,&ns);return ns/1000;}
    // vsync-lock=1's tick (the work loop): stop when idle, else the panel's refresh as the swap info's time and the next tick's place.
    void lockTick(uint64_t now) {
        const uint32_t swaps=native_legacy_swapstat[0];
        if(swaps!=lockSwaps){lockSwaps=swaps;lockBusyAt=now;}
        else if(now-lockBusyAt>lockSecond){lockStopped=true;lockCount(3);native_legacy_vsync_observed(2,vsyncHz);return;}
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
        if(vsyncWanted())native_legacy_vsync_notify(this,start?start:now,vsyncStamp,interval);
        native_legacy_vsync_observed(1,vsyncHz);
        vsyncArmed=true;vsyncTimer->wakeAtTime(vsyncNext);
    }
#endif
    void vsyncTick() {
        vsyncArmed=false;
        if(!vsyncTimer)return;
        if(!kVsyncFree && !vsyncWanted()){native_legacy_vsync_observed(2,vsyncHz);return;}
        const uint64_t now=mach_absolute_time();
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        if(lockMode){lockTick(now);return;}
        vsyncStamp=mach_continuous_time();
        if(vsyncWanted())
#endif
        native_legacy_vsync_notify(this,now,mach_continuous_time(),vsyncInterval);
        native_legacy_vsync_observed(1,vsyncHz);
        vsyncNext+=vsyncInterval;
        if(vsyncNext<=now){vsyncNext=now+vsyncInterval;native_legacy_vsync_observed(3,vsyncHz);}
        vsyncArmed=true;vsyncTimer->wakeAtTime(vsyncNext);
    }
    void startVsync() {
        unsigned hz=native_legacy_refresh_hz();
        if(!hz || hz>240 || !primary || !bootMapping || vsyncTimer)return;
        IOWorkLoop *loop=getWorkLoop();
        if(!loop)return;
        IOTimerEventSource *timer=IOTimerEventSource::timerEventSource(this,&NativeLegacyDisplay::vsyncFired);
        if(!timer)return;
        if(loop->addEventSource(timer)!=kIOReturnSuccess){timer->release();return;}
        // iceland w6-disp2, icedisp_rates=1: a mode WindowServer chose before the tick existed (setDigitalOutMode then) is what
        // rateDiv already says; it is 1 without that boot-arg.
        // perf1, icedisp_pace=N: the divider from the start (no mode choice comes without icedisp_rates=1)
        if(!ratesOn() && rateDiv==1 && paceDiv()>1) {
            rateDiv=paceDiv();
            IOLog("disp: pace: icedisp_pace=%u: the refresh tick and the refresh attributes at %u Hz, every %u panel refreshes\n",
                  rateDiv,hz/rateDiv,rateDiv);
        }
        nanoseconds_to_absolutetime(1000000000ull*rateDiv/hz,&vsyncInterval);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        unsigned lock=0;PE_parse_boot_argn("vsync-lock",&lock,sizeof(lock));
        if(lock==1) {
            lockMode=lock;nanoseconds_to_absolutetime(NSEC_PER_SEC,&lockSecond);lockNominal=vsyncInterval;
            lockHw=hakios_iceland_dpu_refresh_probe();lockPhase=lockHw;
            IOLog("disp: refresh lock: vsync=%u, the tick stops after 1 s without a swap; %s\n",hz,
                  lockHw?"its time and place from the panel's counters":"its own clock (no panel counters)");
        }
#endif
        vsyncHz=hz;vsyncTimer=timer;native_legacy_vsync_observed(4,hz);
        // A client may already have registered: arm under the gate, like the registration does.
        loop->runAction([](OSObject *owner,void *,void *,void *,void *)->IOReturn {
            static_cast<NativeLegacyDisplay *>(owner)->armVsync();return kIOReturnSuccess;
        },this);
    }
    void stopVsync() {
        if(!vsyncTimer)return;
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
    void free() override {clearDirectDisplay(this);stopVsync();if(logicalPM){PMstop();logicalPM=false;}primary=false;OSSafeReleaseNULL(bootMapping);IOMobileFramebufferLegacy::free();}
    void stop(IOService *provider) override {
        clearDirectDisplay(this);   // K2 E-7: no snapshot of a stopping display (taken before the slots are let go)
        stopVsync();
        transferred=false;for(unsigned i=0;i<8;++i){validated[i]=nullptr;scaledWidth[i]=0;scaledHeight[i]=0;}gpuRequest=nullptr;gpuRetired=false;
        directToBoot();latchRequest=nullptr;pendingSlot=-1;
        for(auto &view:views)dropView(&view);
        forgetCopyFence();
        if(copyFenceTimer){if(IOWorkLoop *loop=getWorkLoop())loop->removeEventSource(copyFenceTimer);OSSafeReleaseNULL(copyFenceTimer);}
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
        if(sleepEnabled())request.skipPowered=1;
#else
        OriginalLegacyStateRequest request={1,0,0,1,1,{}};
#endif
        applyStateRequest(&request,false);
    }
    bool start(IOService *provider) override {
        if(!startDisplay(provider))return false;
        publishOneLayer();
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        startSleepTest();
        hakios_iceland_dpu_ssip();   // GAINS-LD D1: icedpu_ssip (default 0: returns at once)
#endif
        startVsync();startDirect();startCopyFence();
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
        probeDpu();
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
    bool displayOn,backlightDark;     // no initializers (see validatedAt): off until the first on, the backlight as the firmware left it
    uint32_t powerOns,powerOffs,powerCalls;
    thread_call_t backlightCall;
    // disp-sleep=2 (w3-power): the panel itself too, by 25hot1's DCS commands (bsd/dev/hakios_iceland_dsi.c; 25d2 passed on the
    // tablet, 1 Nov): off = the backlight off, then display-off 0x28 and sleep-in 0x10 on both links; on = sleep-out 0x11 and
    // display-on 0x29, then the backlight. As Linux's panel-novatek-nt36536 orders it (the backlight before the panel's off,
    // after its on).
    static void backlightAction(thread_call_param_t,thread_call_param_t on) {
        const bool panel=sleepMode()==2;
        if(on && panel)IOLog("disp-sleep: panel on: %d\n",hakios_iceland_dsi_panel(1));
        const int error=hakios_iceland_backlight_power(on?1:0);
        IOLog("disp-sleep: backlight %s: %d%s\n",on?"on":"off",error,error==ENODEV?" (no icebl>=2: the backlight stays as it is)":"");
        if(!on && panel)IOLog("disp-sleep: panel off: %d\n",hakios_iceland_dsi_panel(0));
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
        if(on==displayOn)return kIOReturnSuccess;
        displayOn=on;
        gLegacyDark=!on;    // gains1 (P1)
        const uint32_t powered=on;memcpy(self+kLegacyHardwarePowered,&powered,4);
        if(on)++powerOns;else ++powerOffs;
        IOLog("disp-sleep: display %s (system %u, render server %u; %u on, %u off; %u swaps so far)\n",on?"on":"off",system,api,
              powerOns,powerOffs,(unsigned)native_legacy_swapstat[0]);
        // The backlight's I2C is driven by hand (milliseconds, a mutex): on a thread call, not under the display's gate.
        if(!backlightCall)backlightCall=thread_call_allocate(backlightAction,nullptr);
        if(backlightCall && (!on || backlightDark)) {
            backlightDark=!on;thread_call_enter1(backlightCall,(thread_call_param_t)(uintptr_t)(on?1:0));
        }
        native_legacy_powerstate_notify(this,true,on);
        if(on)kickSwapQueue();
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
        if(primary && bootMapping)announcePoweredByFirmware();
        unsigned enabled=0;PE_parse_boot_argn("offline-legacy-pm",&enabled,sizeof(enabled));
        if(!enabled)return true;
        unsigned phase=0;PE_parse_boot_argn("offline-legacy-phase",&phase,sizeof(phase));
        if(enabled!=1 || phase!=4 || !provider || !bootMapping || !primary) {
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
        if(enabled!=1 || !logicalPM || !bootMapping || !primary){stat(3);return;}
        if(transferred){stat(2);return;}
        const OriginalLegacySwapRequest *request=pendingSwapRequest();
        if(!request || !isValidated(request)){stat(4);return;}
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
            if(PE_current_console(&blank) || blank.v_baseAddr!=bootMapping->getPhysicalAddress() ||
               blank.v_width!=bw || blank.v_height!=bh || blank.v_depth!=32 || blank.v_rotate ||
               !native_legacy_surface_bounds(bw,bh,blank.v_rowBytes,bootMapping->getLength(),bootMapping->getLength())) {
                native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;
            }
            if(!native_legacy_prepare_scanout()) {native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;}
            directToBoot();
            if(!native_legacy_fill_pixels(reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),
                bootMapping->getLength(),blank.v_rowBytes,bw,bh,0xff000000U)) {
                native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
            }
            __asm__ volatile("dsb sy" ::: "memory");
            shadowValid=false;
            transferred=true;
            native_legacy_frame_observed(1,0,0,0,0,0);
            stat(8);note(8,-1,request);
            {const uint32_t colors[4]={0xff000000U,0,0,0};const uint64_t counts[4]={(uint64_t)bw*bh,0,0,0};native_legacy_frame_colors_observed(colors,counts,0);}
            native_legacy_transfer_observed(kIOReturnSuccess,request,blankLength);
            finishTransfer(request);
            return;
        }
        if(!surface->metaCast("IOSurface"))return;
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
        const uint32_t copyWidth=recorded?scaledW:width,copyHeight=recorded?scaledH:height;
        if(!memory || !memory->metaCast("IOMemoryDescriptor") || !native_legacy_surface_bounds(copyWidth,copyHeight,sourceStride,allocation,memory->getLength()) ||
           native_legacy_surface_width(surface)<copyWidth || native_legacy_surface_height(surface)<copyHeight ||
           !nativeScanoutFormat(native_legacy_surface_format(surface),native_legacy_surface_planes(surface)) ||
           PE_current_console(&video) || video.v_baseAddr!=bootMapping->getPhysicalAddress() ||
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
        // iceland w6-disp2, icedisp_scaler=1: a scaled frame never goes through the pipes or the GPU client (this backend's pipes
        // fetch the panel's own geometry, and there is no board scaler here), so it takes the scaled copy at the end of this function.
        const bool scaled=!half && recorded;
        if(directOn && !half && !gpuBypass && !latchRequest && !scaled && directStrideFits(sourceStride)) {
            if(!gpuWrote(request)) {transferred=true;return;}
            const int slot=directSlot(surface,memory);
            if(slot>=0) {
                native_legacy_swap_stage(1);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
                hakios_iceland_dpu_trace_samples(directSlots[slot].physical,directSlots[slot].sample,directSlots[slot].samples);   // perf1
                hakios_iceland_dpu_trace_next(traceId(request),directSlots[slot].physical);   // gains2: icedtr
                probeWimg(directSlots[slot].physical);     // CHK D1 (read only)
#endif
                flip(directSlots[slot].iova,uint32_t(sourceStride));
            }
            if(slot>=0 && directOn) {
                directBoot=false;
                native_legacy_direct[0]=native_legacy_direct[0]+1;countFormat(5);
                stat(9);note(4,slot,request);noteFlipDelay(request);
                shadowValid=false;pendingSlot=slot;latchRequest=request;transferred=true;
                latchStart=mach_absolute_time();latchTimer->setTimeoutUS(fastPoll()?200:500);
                return;
            }
            native_legacy_direct[7]=native_legacy_direct[7]+1;
        }
        directToBoot();
        stat(7);note(7,-1,request);
        if(!gpuBypass && !scaled && native_legacy_gpu_offer(this,memory,sourceStride,width,height,half?halfOfferFormat():NGP_BGRX8888)) {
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
        if(!gpuFinished(request)){transferred=true;return;}
        // fb-early=1: the frame is complete in memory now; the swap retires before the clean and the copy (copyEarly)
        cpuRetired=false;
        if(earlyOn() && retireSwap(request,true)){cpuRetired=true;native_legacy_early_retires=native_legacy_early_retires+1;}
        // Surfaces may be write-combined (iPadOS 27 display surfaces are): reading them uncached costs seconds per frame. Read through
        // a cacheable view, after cleaning and invalidating it so lines from the previous frame are not reused.
        // iceland w2-vsync: where a swap's time goes before and after its copy (native_legacy_phase, the report's "phases").
        const uint64_t phase0=mach_absolute_time();
        native_legacy_phase[0]=native_legacy_phase[0]+1;native_legacy_phase[1]=native_legacy_phase[1]+sinceValidated(request);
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
        native_legacy_phase[2]=native_legacy_phase[2]+(phase1-phase0);native_legacy_phase[3]=native_legacy_phase[3]+(phase2-phase1);
        if(half) {
            if(!native_legacy_prepare_scanout()) {OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;}
            const uint64_t copyStart=mach_absolute_time();
            if(!convertHalfRows(reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),bootMapping->getLength(),video.v_rowBytes,
                reinterpret_cast<const void *>(source->getVirtualAddress()),source->getLength(),sourceStride,width,height)) {
                OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
            }
            __asm__ volatile("dsb sy" ::: "memory");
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
            if(!native_legacy_surface_bounds(scaledW,scaledH,sourceStride,native_legacy_surface_allocation(surface),source->getLength()) ||
               !native_legacy_prepare_scanout()) {
                OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
            }
            if(scaledFrames++==0 || scaledW!=lastScaledW || scaledH!=lastScaledH) {
                lastScaledW=scaledW;lastScaledH=scaledH;
                IOLog("disp: geometry: scaling %ux%u -> %ux%u in the copy (filter %s)\n",scaledW,scaledH,width,height,
                      scaleFilter()?"bilinear":"nearest");
            }
            uint64_t copyStart;__asm__ volatile("isb\n\tmrs %0, cntpct_el0":"=r"(copyStart));
            if(!scaleRows(reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),video.v_rowBytes,width,height,
                reinterpret_cast<const void *>(source->getVirtualAddress()),sourceStride,scaledW,scaledH,0,height)) {
                OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
            }
            __asm__ volatile("dsb sy" ::: "memory");
            {uint64_t copyEnd;__asm__ volatile("isb\n\tmrs %0, cntpct_el0":"=r"(copyEnd));native_legacy_copy_timing_observed(copyEnd-copyStart,length);}
            shadowValid=false;OSSafeReleaseNULL(source);transferred=true;countFormat(8);
            native_legacy_transfer_observed(kIOReturnSuccess,request,length);
            endCopy(request);
            return;
        }
        if(!native_legacy_copy_layout(reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),
            bootMapping->getLength(),video.v_rowBytes,reinterpret_cast<const void *>(source->getVirtualAddress()),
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
            if(!diffOff && shadow && shadowBytes>=need)
                stored=native_legacy_copy_diff(reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),
                    bootMapping->getLength(),video.v_rowBytes,reinterpret_cast<const void *>(source->getVirtualAddress()),
                    source->getLength(),sourceStride,width,height,shadow,shadowValid);
            if(stored!=UINT64_MAX)shadowValid=true;
        }
        if(stored==UINT64_MAX && banded) {
            // fb-view=2: band by band, each band's source rows cleaned and invalidated right before they are copied, so the cleaning
            // runs inside the copy's own memory stream instead of a 32 MB pass before it (the order stays clean, then read)
            shadowValid=false;
            const uintptr_t out=uintptr_t(bootMapping->getVirtualAddress()),in=uintptr_t(source->getVirtualAddress());
            for(uint32_t row=0;row<height;row+=kBandRows) {
                const uint32_t rows=height-row<kBandRows?height-row:kBandRows;
                const uint64_t inAt=uint64_t(row)*sourceStride,outAt=uint64_t(row)*video.v_rowBytes;
                flush_dcache64((addr64_t)(in+inAt),(unsigned)(uint64_t(rows-1)*sourceStride+uint64_t(width)*4),false);
                if(!native_legacy_copy_pixels(reinterpret_cast<volatile void *>(out+outAt),bootMapping->getLength()-outAt,video.v_rowBytes,
                    reinterpret_cast<const void *>(in+inAt),source->getLength()-inAt,sourceStride,width,rows)) {
                    OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
                }
            }
            stored=length;
        }
        if(stored==UINT64_MAX) {
            shadowValid=false;
            if(!native_legacy_copy_pixels(reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),
                bootMapping->getLength(),video.v_rowBytes,reinterpret_cast<const void *>(source->getVirtualAddress()),
                source->getLength(),sourceStride,width,height)) {
                OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnBadArgument,request,0);return;
            }
            stored=length;
        }
        __asm__ volatile("dsb sy" ::: "memory");
        {const uint64_t copyEnd=mach_absolute_time();native_legacy_copy_timing_observed(copyEnd-copyStart,stored);}
        const uint64_t phase3=mach_absolute_time();
        OSSafeReleaseNULL(source);transferred=true;countFormat(8);
        native_legacy_phase[4]=native_legacy_phase[4]+(mach_absolute_time()-phase3);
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
    bool earlyOn() {
        static int on=-1;
        if(on<0){unsigned v=0;PE_parse_boot_argn("fb-early",&v,sizeof v);on=v==1;}
        return on==1 && viewsOn();
    }
    void endCopy(const OriginalLegacySwapRequest *request) {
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
            if(view.surface && view.surface->getRetainCount()<=1)dropView(&view,1);
            if(view.surface && viewClock-view.used>kViewIdle)dropView(&view,2);
            if(!pick || (pick->surface && (!view.surface || view.used<pick->used)))pick=&view;
        }
        if(found)return found;
        dropView(pick);
        IOMemoryMap *map=memory->map(kIOMapAnywhere|kIOMapReadOnly|viewCache());   // CHK D1: icefb_wcview
        if(!map)return nullptr;
        surface->retain();memory->retain();
        pick->surface=surface;pick->memory=memory;pick->map=map;pick->used=viewClock;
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
    bool copyFenceWaited=false;
    void startCopyFence() {
        if(!viewsOn() || copyFenceTimer || !primary)return;
        IOWorkLoop *loop=getWorkLoop();
        IOTimerEventSource *timer=loop?IOTimerEventSource::timerEventSource(this,&NativeLegacyDisplay::copyFenceFired):nullptr;
        if(!timer)return;
        if(loop->addEventSource(timer)!=kIOReturnSuccess){timer->release();return;}
        copyFenceTimer=timer;
    }
    static void copyFenceFired(OSObject *owner,IOTimerEventSource *) {static_cast<NativeLegacyDisplay *>(owner)->copyFenceTick();}
    void copyFenceTick() {transferred=false;kickSwapQueue();}
    void forgetCopyFence() {if(copyFenceTimer)copyFenceTimer->cancelTimeout();copyFenceFor=nullptr;copyFenceWaited=false;}
    bool gpuFinished(const OriginalLegacySwapRequest *request) {
        uint32_t submitted=0,retired=0;
        if(!copyFenceTimer || !&native_adreno_fences || !native_adreno_fences(&submitted,&retired)){copyFenceFor=nullptr;return true;}
        const uint64_t now=mach_absolute_time();
        if(copyFenceFor!=request){copyFenceFor=request;copyFenceTarget=submitted;copyFenceSince=now;copyFenceWaited=false;}
        uint64_t ns=0;absolutetime_to_nanoseconds(now-copyFenceSince,&ns);
        const bool back=int32_t(retired-copyFenceTarget)>=0;
        if(!back && ns<kCopyFenceLimitUs*1000){copyFenceWaited=true;copyFenceTimer->setTimeoutUS(200);return false;}
        if(copyFenceWaited){native_legacy_gpuwait[0]=native_legacy_gpuwait[0]+1;native_legacy_gpuwait[1]=native_legacy_gpuwait[1]+ns/1000;}
        if(!back)native_legacy_gpuwait[2]=native_legacy_gpuwait[2]+1;
        copyFenceFor=nullptr;copyFenceWaited=false;
        return true;
    }
    // The GPU client reported its copy (status 0) or lost it. Success retires the swap like a finished copy; anything else uses the CPU copy.
    void finishGpuSwap(int status) {
        const OriginalLegacySwapRequest *request=gpuRequest;
        if(!request)return;
        gpuRequest=nullptr;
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
    // Hands the pending head to the unchanged family's completion. Leaves transferred alone: the callers decide when the next frame may go.
    bool retireSwap(const OriginalLegacySwapRequest *request,bool force) {
        static int64_t retireArg=-1,presentArg=-1;   // CHK D5
        const unsigned retire=argOnce(retireArg,"offline-legacy-retire",0),cpuPresent=argOnce(presentArg,"offline-legacy-cpu-present",0);
        if(!(retire==1 || cpuPresent==1 || force))return false;
        if(!activateOnlyPendingSwap(request))return false;
        stat(11);note(6,-1,request);
        removeValidated(request);
        IOMobileFramebufferLegacy::completeCurrentSwap();
        native_legacy_retirement_observed(this);
        return true;
    }
    // Separately gated retirement after a real scanout store, shared by copied and blank frames.
    void finishTransfer(const OriginalLegacySwapRequest *request,bool force=false) {
        // Only after the real copy and store barrier: select the actual pending head and let the unchanged family release it and wake
        // waiters. This reports memory scanout completion, not a panel vblank or hardware fence.
        if(!retireSwap(request,force))return;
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
        fenceFor=nullptr;fenceTarget=0;fenceSince=0;fenceCaptured=false;fenceSlow=false;traceGpuComplete=false;
        forgetCopyFence();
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
        SwapInfo &info=swapInfo[swapInfoWrite];
        info={};info.swapID=swapID;
        memcpy(&info.words[0],self+kLegacySwapInfoTime,8);
        // The family's swap time is the time of its last vblank, which only a platform's vblank handler writes: it stays 0 here. With
        // the refresh tick running (vsync=), the last tick is that time.
        if(vsyncStamp)info.words[0]=vsyncStamp;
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
        memcpy(r+kNotifyLastTime,&info->words[0],8);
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
    static bool geometryWanted() {return scalerOn();}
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
        static int64_t validateArg=-1;const unsigned enabled=argOnce(validateArg,"offline-legacy-validate",0);   // CHK D5
        if(enabled==1 && logicalPM && primary && bootMapping && request) {
            reason=2;OSObject *surfaces[4]={};memcpy(surfaces,bytes+kRequestSurfaces,sizeof(surfaces));surface=surfaces[0];
            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);
            if(surface && surface->metaCast("IOSurface") && !surfaces[1] && !surfaces[2] && !surfaces[3] &&
               native_legacy_single_layer_state(word(kRequestMasks),word(kRequestMasks+4),word(kRequestMasks+8))) {
                reason=3;
                uint32_t source[4]={},target[4]={};
                memcpy(source,bytes+kRequestRect0,sizeof(source));memcpy(target,bytes+kRequestRect1,sizeof(target));
                const bool plain=source[0]==0 && source[1]==0 && source[2]==width && source[3]==height &&
                                 target[0]==0 && target[1]==0 && target[2]==width && target[3]==height;
                const bool dims=word(kRequestDims)==width && word(kRequestDims+4)==height;
                bool options=true;for(unsigned offset=kRequestOptions;offset<=kRequestOptions+8;offset+=4)options=options && word(offset)==0;
                // iceland w6-disp2, icedisp_scaler=1: a scaled swap (scaledGeometry above) is taken as well; the copy scales it.
                const bool scaled=!plain && scalerOn() && width && height && options &&
                    scaledGeometry(source,target,word(kRequestDims),word(kRequestDims+4),width,height,&scaledSourceWidth,&scaledSourceHeight);
                const bool geometryOk=(plain && dims) || scaled;
                // iceland w6-disp2: a swap the compositor asks for at another size, refused here only for that, is said (the first
                // eight); the line exists only for a run that asked for this feature's switch.
                if(!geometryOk && options && geometryWanted() && geometryRefusals++<8)
                    IOLog("disp: geometry: refused src %u,%u %ux%u dst %u,%u %ux%u dims %ux%u surface %ux%u (panel %ux%u, scaler %u)\n",
                          source[0],source[1],source[2],source[3],target[0],target[1],target[2],target[3],
                          word(kRequestDims),word(kRequestDims+4),(unsigned)native_legacy_surface_width(surface),
                          (unsigned)native_legacy_surface_height(surface),width,height,scalerOn()?1u:0u);
                if(width && height && options && geometryOk) {
                    reason=4;
                    IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);
                    // A surface larger than the display (rows or lines padded to the GPU's alignment) is accepted: only the visible rectangle,
                    // which the request's rectangles already name as the whole display, is copied.
                    const uint32_t format=native_legacy_surface_format(surface),planes=native_legacy_surface_planes(surface);
                    const uint32_t copyWidth=scaled?scaledSourceWidth:width,copyHeight=scaled?scaledSourceHeight:height;
                    // iceland w6-disp2: the half-float conversion is a table of the panel's own rows, so a scaled half-float swap is
                    // refused with a reason of its own (6) instead of being scaled.
                    if(scaled && nativeHalf(format,planes)) reason=6;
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
        if(accepted){
            // The OS's compositor now owns the panel: the kernel console stops drawing into the framebuffer and stays on the serial
            // console, as IOFramebuffer does when the window server takes a Mac's display over. With vc-text=1 (text console on the
            // boot framebuffer), console lines kept landing over the compositor's frames (macOS run35).
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            if(!consoleReleased){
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
            // iceland w6-disp2: always, with 0 when the swap is not scaled, so a slot given to this request (or reused for it) never
            // keeps an earlier request's source size.
            recordScaled(request,scaledSourceWidth,scaledSourceHeight);
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
            hakios_ui_swap_at=mach_absolute_time();   // the governors' "the window server is drawing" hint (MiniDriversMacOS.cpp)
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
                if(valid && !publishDisplayAttributes(width,height))IOLog("NativeLegacyDisplay: display attributes not published\n");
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
    bool publishDisplayAttributes(uint32_t width,uint32_t height) {
        unsigned hz=60;PE_parse_boot_argn("vsync",&hz,sizeof(hz));if(!hz || hz>240)hz=60;
        if(!ratesOn() && paceDiv()>1 && hz/paceDiv()>=24)hz/=paceDiv();   // perf1: icedisp_pace=N, the timing element at the pace
        const unsigned rates=rateCount(hz);
        OSObject *color=native_legacy_ioav_color(2,8,0,0,0,16,false,nullptr,nullptr,nullptr,nullptr);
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
            for(unsigned index=0;index<rates && timingsDone;++index) {
                const unsigned rate=rateHz(hz,index);
                uint8_t timingData[80]={};
                uint32_t hTotal=width+160,vTotal=height+23;
                auto word=[&](unsigned offset,uint32_t value){memcpy(timingData+offset,&value,4);};
                word(4,hTotal);word(8,width);word(12,32);word(16,80);word(20,48);word(28,1);
                word(36,vTotal);word(40,height);word(44,6);word(48,14);word(52,3);word(56,rate<<16);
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
            if(!putString(product,"ManufacturerID","UNX") || !putNumber(product,"ProductID",0) || !putNumber(product,"SerialNumber",0) ||
               !putString(product,"ProductName","UniXNU Display"))break;
            if(!putPoint(chromaticity,"Red",41943,21627) || !putPoint(chromaticity,"Green",19661,39322) ||
               !putPoint(chromaticity,"Blue",9830,3932) || !putNumber(white,"Gamma",144179))break;
            if(!attributes->setObject("SupportsPQEOTF",kOSBooleanFalse) || !attributes->setObject("ProductAttributes",product) ||
               !attributes->setObject("Chromaticity",chromaticity) || !attributes->setObject("DefaultColorSpaceIsSRGB",kOSBooleanFalse) ||
               !attributes->setObject("DefaultWhitePoint",white) || !attributes->setObject("SupportsStandby",kOSBooleanTrue) ||
               !putNumber(attributes,"ContinuousFrequencySupport",3) ||
               !putNumber(attributes,"NativeFormatHorizontalPixels",width) || !putNumber(attributes,"NativeFormatVerticalPixels",height) ||
               !putNumber(attributes,"PreciseAspectRatio",((uint64_t)width<<16)/height))break;
            uint32_t pitch=0;
            if(getDotPitch(&pitch)==kIOReturnSuccess && pitch) {
                // Dot pitch in dots per inch; image size in centimetres.
                if(!putNumber(attributes,"MaxHorizontalImageSize",(width*254ULL/pitch+50)/100) ||
                   !putNumber(attributes,"MaxVerticalImageSize",(height*254ULL/pitch+50)/100))break;
            }
            if(!putString(transport,"Upstream","Other") || !putString(transport,"Downstream","Other"))break;
            if(!putNumber(source,"MaxSrcBufferWidth",16384) || !putNumber(source,"MaxSrcBufferHeight",16384) ||
               !putNumber(source,"MaxSrcRectWidth",8192) || !putNumber(source,"MaxSrcRectTotal",0) ||
               !putNumber(source,"IOMFBMaxCompressedSizeInBytes",0))break;
            if(!putNumber(scaling,"RGBLayer_MinScaleFraction",4) || !putNumber(scaling,"RGBLayer_MaxScale",4))break;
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
    static void containerID(uint8_t uuid[16]) {
        // FNV-1a of /chosen/unique-chip-id, then of the label; name-based (version 5 bits), RFC 4122 variant. The touch device makes it the
        // same way (NativeHidInput.cpp); without a chip id both use the label alone.
        uint64_t seed=0;
        if(IORegistryEntry *chosen=IORegistryEntry::fromPath("/chosen",gIODTPlane)) {
            OSData *id=OSDynamicCast(OSData,chosen->getProperty("unique-chip-id"));
            if(id && id->getLength()>=sizeof(seed))memcpy(&seed,id->getBytesNoCopy(),sizeof(seed));
            chosen->release();
        }
        static const char label[]="builtin-display-container";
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
        unsigned hz=60;PE_parse_boot_argn("vsync",&hz,sizeof(hz));if(!hz || hz>240)hz=60;
        const uint32_t hBlank=160,vBlank=23,hFront=48,hSync=32,vFront=3,vSync=6;
        uint64_t clock=(uint64_t)(width+hBlank)*(height+vBlank)*hz/10000;if(clock>0xffff)clock=0xffff;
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
        unsigned sum=0;for(unsigned i=1;i<24;++i)sum+=x[i];x[24]=(uint8_t)(0x100-(sum&0xff));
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
        IOLog("NativeLegacyDisplay: display object %s (kext %d)\n",attached?"attached":"not attached",(int)loaded);
        OSSafeReleaseNULL(object);
        self->release();
        thread_terminate(current_thread());
    }
    // Family slots whose IOMobileFramebufferLegacy code answers kIOReturnUnsupported and that macOS's display clients call to bring
    // the display up, implemented as the virtual-machine display does. The mode is the one color and timing element published
    // above; the active size stays the GOP mode the backend scans out.
    uint32_t colorRemapMode=6;   // what the family's get_color_remap_mode answers before any change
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
        vsyncArmed=true;vsyncNext=mach_absolute_time()+interval;vsyncTimer->wakeAtTime(vsyncNext);
        IOLog("disp: rate: timing %u: the refresh tick every %u panel refresh%s (%u Hz)\n",
              unsigned(kDisplayTimingID)+(div==2?1u:0u),div,div==1?"":"es",hz/div);
    }
    IOReturn setDigitalOutMode(uint32_t colorID,uint32_t timingID) override {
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
    IOReturn getColorRemapMode(uint32_t *mode) override {if(!mode)return kIOReturnBadArgument;*mode=colorRemapMode;return kIOReturnSuccess;}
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
