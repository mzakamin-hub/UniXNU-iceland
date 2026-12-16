/*
 * The OnePlus Pad 4's (iceland, SM8850P "kaanapali") video decoder VPU (the "iris", VPU 4.0): the kaanapali half of
 * sheng's device-verified QcomIris (UniXNU-sheng drivers/QcomIris, BSD-2 + GPL-2 Linux C, the iris stateful decoder
 * that plays the Aerials wallpaper from the HEVC decoder instead of VTDecoderXPCService's 4-GB software path).
 * Only with boot-arg icevideo=N; without it nothing here is touched and VideoToolbox keeps its own codecs.
 *
 * The driver itself is the qcomiris object (base/tools/mk-qcomiris.sh in the hakios tree builds it from pinned
 * sources outside every repository: sheng's QcomIris C core + the VideoToolbox paravirtualization host + this
 * board's platform, compiled as arm64e kernel code and linked as REDWOOD_OBJECTS' video object, XNU_VIDEO_OBJECT):
 * it answers AppleVideoToolboxParavirtualizationDriver's user-client messages on macOS 27's own wire format
 * (VtWire.h, pinned by sheng against the 27.3 dyld cache) and decodes on the iris device (IrisMedia.cpp, the
 * stateful V4L2 decoder layer, SoC-agnostic as sheng built it). Its platform half (KaanapaliVideo.cpp) carries
 * every kaanapali value this board's DT and mainline's own driver give (the sm8550->kaanapali delta):
 *   the VPU          kaanapali.dtsi iris: video-codec@2000000 "qcom,kaanapali-iris", reg 0x02000000 + 0xf0000,
 *                    GIC_SPI 174, iommus apps_smmu 0x1940 0x1943 0x1944 0x1a20, dma-coherent, memory-region
 *                    video_mem@9a600000 (0x800000), firmware-name qcom/kaanapali/iceland/vpu40_2v.mbn
 *   the firmware     our device's own image (the stock vendor_a partition's /firmware/vpu40_2v.mbn, sha256
 *                    69d4e215..9a411abc, in the iceland-firmware package), linked here as the video pack below;
 *                    loaded through PAS 9 (iris_firmware.c IRIS_PAS_ID, every platform's) and the kaanapali
 *                    content-protection pair (iris_platform_kaanapali.h: VM0 secure np [0x01000000, 0x25800000)
 *                    and non-secure np [0x25800000, 0xffc00000), so the VPU's DMA window is [0x25800000, 0xe0000000)
 *                    as the driver's IOVA allocator has it)
 *   the clocks       videocc@20f0000: the four Taycan EKO T PLLs, the MVS0C/MVS0/VPP0/VPP1/MVS0A GDSCs, the fixed
 *                    operating point the iris OPP table's nominal row gives (MVS0 533 MHz, MVS0C 800 MHz), the GCC
 *                    video AHB/AXI0/AXI1 branches; KaanapaliVideoCc.c, from videocc-kaanapali.c and gdsc.c
 *   the capability   kaanapali_data (iris_platform_vpu3x.c): the SM8550 instance caps (8192x4352 max), num_vpp_pipe 2,
 *                    HFI gen2 (the same command set sheng's driver speaks), and UBWC 6.0 (ubwc_config.c
 *                    "qcom,kaanapali" = ubwc_6_0_hbb16): the HFI init values it is told are the same numbers
 *                    ubwc_4_0_hbb16 gives the SM8550 (macrotile 8, MAL 32, HBB 16, swizzle 0/1/1, bank spread 1)
 *   the rails        MMCX and MXC voted to nominal through the apps RSC (rsc@18900000, drv-0) and the AOP command
 *                    database (aop-cmd-db@81c60000), never lowered
 *
 * The video pack (built by runs/qcomiris/scripts/mk-video-pack.sh, linked as XNU_VIDEO_OBJECT, strong over the
 * weak empty defaults here): "ICEVID1", u32 0, char name[48], u64 size, u8 sha256[32], then the vpu40_2v.mbn image,
 * in __BOOTDATA (writable, and the kernel gives it back at lockdown). With icevideo= it is copied out first
 * (video_pack_keep, the adsp pack's pattern); the firmware loads at the first VideoToolbox session.
 *
 * Lines go to the kernel log, prefixed "icevideo:". The driver's own rows keep the [video] prefix sheng's log
 * readers know.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <kern/startup.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <vm/memory_types.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>

__attribute__((weak, visibility("hidden"))) const uint8_t native_video_pack[8] = { 0 };
__attribute__((weak, visibility("hidden"))) const uint64_t native_video_pack_size = 0;

static const uint8_t *video_pack;
static uint64_t video_pack_size;

/* the driver object's entry points: weak no-op definitions without the object (a weak kernel has no VPU); the
 * qcomiris object's strong definitions override them at the link, as the Wi-Fi pack's do */
#define VIDEO_WEAK __attribute__((weak))
int native_video_start(const uint8_t *pack, uint64_t size) VIDEO_WEAK;
int native_video_stat(unsigned index) VIDEO_WEAK;
const char *native_video_version(void) VIDEO_WEAK;
int native_video_fw_text(char *to, unsigned capacity, unsigned row) VIDEO_WEAK;

int
native_video_start(const uint8_t *pack, uint64_t size)
{
#pragma unused(pack, size)
	return -1;
}

int
native_video_stat(unsigned index)
{
#pragma unused(index)
	return 0;
}

const char *
native_video_version(void)
{
	return NULL;
}

int
native_video_fw_text(char *to, unsigned capacity, unsigned row)
{
#pragma unused(to, capacity, row)
	return 0;
}

/*
 * laneD (23 Nov): icevideo=N on the line, or else the lane's umbrella iceld=<ids> holding '3' (= icevideo=1), so the A/B
 * test line needs 8 bytes; icevideo=0 on the line still wins. Without either: nothing here is touched, as before.
 */
extern int PE_iceland_laned(char id);

static uint32_t
video_level(void)
{
	uint32_t v = 0;

	if (!PE_parse_boot_argn("icevideo", &v, sizeof(v))) {
		v = PE_iceland_laned('3') ? 1 : 0;
	}
	return v;
}

/* the pack out of __BOOTDATA before lockdown (adsp_pack_keep's pattern), only when the driver will use it */
static void
video_pack_keep(void)
{
	uint32_t v = 0;
	uint64_t n = native_video_pack_size;

	if (n == 0) {
		return;
	}
	if ((v = video_level()) == 0) {
		printf("icevideo: pack: %llu B linked, not kept (no icevideo=)\n", n);
		return;
	}
	if (n < 104 || memcmp(native_video_pack, "ICEVID1", 7) != 0) {
		printf("icevideo: pack: %llu B linked, not one this knows: not kept\n", n);
		return;
	}
	vm_offset_t va = 0;
	if (kmem_alloc(kernel_map, &va, round_page(n), KMA_KOBJECT | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		printf("icevideo: pack: no memory for %llu B\n", n);
		return;
	}
	memcpy((void *)va, native_video_pack, (size_t)n);
	video_pack = (const uint8_t *)va;
	video_pack_size = n;
	printf("icevideo: pack kept: %llu B (out of __BOOTDATA before lockdown)\n", n);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, video_pack_keep);

/* the pack's one entry: the vpu40_2v.mbn image after the header (16 magic + version, 48 name, 8 size, 32 sha256) */
static bool
video_pack_image(const uint8_t **image, uint64_t *bytes)
{
	if (video_pack_size < 104) {
		return false;
	}
	uint64_t size = 0;
	memcpy(&size, video_pack + 64, sizeof(size));
	if (size == 0 || video_pack_size < 104 + size) {
		return false;
	}
	*image = video_pack + 104;
	*bytes = size;
	return true;
}

void
hakios_iceland_video_init(void)
{
	uint32_t level = 0;
	const uint8_t *image = NULL;
	uint64_t bytes = 0;

	if ((level = video_level()) == 0) {
		return;
	}
	{
		uint32_t enc = 0;

		(void)PE_parse_boot_argn("iceiris_enc", &enc, sizeof(enc));   /* KERN-P2 item 3: default off */
		printf("icevideo: iceiris_enc=%u: %s\n", enc != 0,
		    enc != 0 ? "the encoder device is offered (H.264 / HEVC HW encode; VtHost reads the word too)" :
		    "decode only, as before");
	}
	if (native_video_pack_size == 0) {
		printf("icevideo: no video pack in this kernel (the qcomiris object's firmware): the VPU stays off\n");
		return;
	}
	if (native_video_pack_size && !video_pack_image(&image, &bytes)) {
		printf("icevideo: the pack is malformed: the VPU stays off\n");
		return;
	}
	const int stage = native_video_start(image, bytes);
	if (stage == -1) {
		printf("icevideo: no driver object in this kernel: the VPU stays off\n");
		return;
	}
	printf("icevideo: stage %d (%s)\n", stage,
	    stage == 6 ? "ready" : stage == -2 ? "no SMMU domain" : stage == -3 ? "no queues" : stage == -4 ? "no interrupt" :
	    stage == -5 ? "no threads" : "failed");
	if (stage == 6) {
		const char *const version = native_video_version ? native_video_version() : NULL;
		if (version) {
			printf("icevideo: firmware %s\n", version);
		}
		for (unsigned row = 0; row < 4; ++row) {
			char text[100];
			if (native_video_fw_text && native_video_fw_text(text, sizeof(text), row) && text[0]) {
				printf("[video fw] %s\n", text);
			}
		}
	}
}
