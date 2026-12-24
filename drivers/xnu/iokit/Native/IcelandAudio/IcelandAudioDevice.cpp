// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Copyright (c) 2026, UniXNU-piano contributors. All rights reserved.
//
// Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
// following conditions are met:
// 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
//    disclaimer.
// 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following
//    disclaimer in the documentation and/or other materials provided with the distribution.
// Subject to the terms and conditions of this license, each copyright holder and contributor hereby grants to those
// receiving rights under this license a perpetual, worldwide, non-exclusive, no-charge, royalty-free, irrevocable
// (except for failure to satisfy the conditions of this license) patent license to make, have made, use, offer to sell,
// sell, import, and otherwise transfer this software, where such license applies only to those patent claims, already
// acquired or hereafter acquired, licensable by such copyright holder or contributor that are necessarily infringed by:
// (a) their Contribution(s) (the licensed copyrights of copyright holders and non-copyrightable additions of
//     contributors, in source or binary form) alone; or
// (b) combination of their Contribution(s) with the work of authorship to which such Contribution(s) was added by such
//     copyright holder or contributor, if, at the time the Contribution is added, such addition causes such combination
//     to be necessarily infringed. The patent license shall not apply to any other combinations which include the
//     Contribution.
// Except as expressly stated above, no rights or licenses from any copyright holder or contributor is granted under this
// license, whether expressly, by implication, estoppel or otherwise.
// DISCLAIMER: THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED
// WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDERS OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
// LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
// SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
// iceland audio stage 1: the Pad 4's speakers as the built-in output device macOS's audio server takes, an IOAudio2Device
// with the UID "Speaker", on a null transport. Boot-arg icesnddev=1; without it nothing here runs.
//
// Provenance: lenzhang/UniXNU-xiaomipad8pro main dcfbe72, package/PianoAudio/PianoAudioDevice.cpp (sha256 d2eff0ec...,
// BSD-2-Clause-Patent; the copyright line and licence above are package/PianoAudio/LICENSE's, sha256 4631e4bc...), the
// IOAudio2Device top half of piano's audio driver, itself after UniXNU-droidvm e29d087 package/DroidVMAudio.cpp
// (BSD-2-Clause-Patent; piano's package/PianoAudio/UPSTREAM). Taken over: the
// device and user-client classes, the registry description, the engine and the run-time link under the family's classes.
// Changed for iceland: one device (the speaker; no microphone yet), the names, the boot argument and its worker, the
// log lines, the user client's locking properties, and the transport: each period goes to redwood_audio_play()
// (bsd/dev/redwood_audio.c), /dev/redwood-audio's own path -- no sink on the tablet today (silence: nothing reaches the
// hardware), QEMU's virtio sound device with virtio_sound=1, later the DSP's sound service (hakios_iceland_adsp.c).
//
// How the audio server sees it (piano's notes, kept): its IOAudio2 manager matches IOServiceMatching("IOAudio2Device") and
// tests IOObjectConformsTo, then opens an IOAudio2DeviceUserClient. The family kext is in the collection (IOAVFamily needs
// it), so its two class names are taken and its subclass contract is closed: these classes have their own names, implement
// the whole user-client interface themselves, and at attach their metaclasses are linked under the family's, which is what
// matching and IOObjectConformsTo test. No family code runs on these objects.
//   registry   the description as dictionary keys with spaces ("device UID", "output streams", ...); sample rates are
//              32.32 fixed-point 64-bit numbers
//   open       IOServiceOpen type 0; a notification port of type 0
//   memory     type 0: the engine status (at least 0x28 bytes: +0 zero sample time, +8 its host time, +0x10 seed, +0x20 the
//              server's write end); type 0x10000000 + stream id: the stream's ring
//   selectors  0 StartIO, 1 StopIO, 2 SetControlValue, 3 PerformConfigChange, 4 SetNominalSampleRate, 5
//              SetStreamCurrentFormat, 6 SetStreamActive, 10 / 11 start / stop with flags, 12 SetClientDescription; the
//              server also writes "exclusive access owner" (hog mode) through setProperties
//   I/O        no trap: the server writes the ring at the zero time stamp's position; the engine takes one period at a time
// Lines start with "icesnddev: ".
//
// w4-audio (audio stage 2 / 3): icesnddev=2 publishes a second device beside the speaker, the microphone: UID "Mic", one
// input stream (48 kHz, 1 x 16 bit, terminal 'micr'), piano's second device. Its engine fills the period the position just
// passed from redwood_audio_capture() (bsd/dev/redwood_audio.c: the source a driver registered -- on the tablet the DSP's
// capture path, which hakios_iceland_adsp.c opens while this device's IO runs (P123-96, icemic_od=1: iceland_mic_io) -- or
// silence). Who may hear it is macOS's to decide, as on any Mac: its audio server asks for the permission and shows the
// recording dot, so with icemic_od=1 nothing but the audio server can open "Mic" (newUserClient).
// Volume and mute stay the audio server's: its
// VirtualAudio layer makes the "Speaker" UID a speaker port with its own software volume, so what reaches the ring is
// already at the user's level, and the kernel's cap (icesnd_cap) bounds it below that; a SetControlValue call is logged.
// icesnddev_beep=T: at T s of uptime, if the audio server holds the speaker, six presses 3 s apart, the letter q and
// Command-J in turn, through the HID keyboard (iceland_hid_line): with the Finder in front and nothing to select the
// letter is the alert sound -- a sound from macOS with nobody at the tablet. Off by default.
//
// AUD2 (30 Nov 2026, survey final-2026-11-30 A-1; UniXNU/UniXNU-sheng PR #162 head 39e883d2, BSD-2-Clause-Patent; the pure
// parts in IcelandAudioVolume.h, which names their sources):
// A-1a, a pure fix: per-connection stream ownership. Each connection that StartIO'd holds one reference (its startedIO);
// the first reference starts the engine and only the last one's StopIO or close stops it, so a second connection that opens
// and closes (a probe, a restarted client) no longer stops what another plays. Before, one device-wide `running` meant any
// connection's StopIO, and the close of any connection that had ever started, stopped everyone (sheng #162
// ShengAudioClient.h; Apple's IOAudioEngine counts its active user clients the same way). The self-test is an owner too.
// A-1b, icesnd_volctl=1 (INST17R8: on by its code default; icesnd_volctl=0: nothing here changes): the speaker publishes a volume control
// (levl/vlme, raw 0..64, four raw steps per macOS key step) and a mute control (togl/mute) the system slider and keys drive
// through SetControlValue (selector 2), in piano's IOAudio2 form (lenzhang/UniXNU-xiaomipad8pro e76e8079,
// package/PianoAudio/PianoAudioDevice.cpp makeControl, AudioLevelDictionary.h, AudioControlNotification.h; BSD-2-Clause-Patent,
// Copyright (c) 2026 Leo Zhang; there the volume keys and osascript follow on the tablet, docs/results-2026-11-17.md): the
// control dictionaries, the 32.32 range map and the counted 'cval' notification on the connection's type-0 port. The range
// map is sheng #162's curve (16 ranges); the engine applies its gain to each period before the transport, with sheng's
// 480-frame slew and TPDF dither (exact zero at raw 0 and mute; untouched at 0 dB). The sound service's cap (-8 dBFS with
// icesnd_loud=1, else -20 dBFS) stays on top, in the sink. icesnddev_own=1 / 2: a test of A-1a (see ownCheck); off.
//
// DPA3 (kit2-dpa3, 02 Dec 2026; runs/dpa3): icedpa bit 0x40 (off by default; without it nothing below runs) adds a third
// device, the TV / monitor behind the USB-C DisplayPort link: UID "DisplayPort-0", the name the DP driver gives (the EDID's
// monitor name if it looks real, else "DisplayPort"), one output stream (48 kHz, 2 x 16 bit), transport 'dprt' and terminal
// 'dprt' (icedpa_tt=1: 'hdmi' / 'hdmi'; =2: 'thun' / 'dprt', sheng's Thunderbolt route), its own clock domain (2), its own
// volume (levl/vlme 0..64, sheng #162's curve, start 48 = -16 dB) and mute (togl/mute) always published, applied by its engine
// as the speaker's (ramp + TPDF dither). Its engine hands each period to hakios_iceland_dpa_sink() (bsd/dev/
// hakios_iceland_adsp.c: a 2 s ring the ADSP's DISPLAY_PORT_RX_0 stream takes from while macOS plays); the speaker's sink,
// counters, running bit and amplifier gate are not touched. A worker (dpWorker, every 100 ms) publishes it when
// bsd/dev/hakios_iceland_dp.c asks (hakios_iceland_dpa_dev_want = the plug: the link up, the DP audio engine on, the sink's
// CTA offers LPCM) and, when the ask goes (HPD low, a mode change; the DP stream already stopped), stops its IO and
// terminates it: the audio server drops it and falls back to the speakers. Each plug is a new IOKit object with the same UID
// (the HAL keeps its settings). Each connection holds the device (retain) so a terminated device outlives its last client.
// Why an IOAudio2Device and not a HAL plug-in: piano's DeviceFactory note (VirtualAudio classifies devices by the UID; built-in
// ports only through Apple's port descriptions) and sheng's plug-in note (cd89265 hal/ShengAudioPlugIn.c:347-350, BSD: a
// device whose transport is not built-in and not USB becomes a driver device with ports of its own) both say a non-built-in
// transport is a device of its own, outside the built-in port classes -- the same path a Mac's HDMI / DP output takes. That
// the audio server accepts this one on our stack is the first thing run dpa3s checks (system_profiler SPAudioDataType, the
// clients / maps lines below). Lines start with "icesnddev: DP". icedpa_qtest=1 (QEMU's virt only): a self-test that
// publishes, plays 2 s, unplugs and re-plugs the device with no DP hardware (see dpQemuTest).
//
// PERF11A rank6 (10 Dec), audio split reporting (UniXNU-sheng PR #182, BSD-2-Clause-Patent; the HAL half of
// it, written here for our IOAudio2 engine -- periods are 5 ms by default, see A2-lat below): input and
// output latency and safety offset are reported separately (publish()), and the engine drops late writes
// past its out_consumed (run()'s ghost-echo guard) instead of replaying them a ring later.
//
// A2-lat (draft): iceaud_lat=240|96|48 (default 240 frames = 5 ms, anything else 240) picks the engine
// period once at the probe (gPeriodFrames; the ring stays 7680 frames). The safety offsets keep sheng
// #182's floors at 48 kHz (output 288 frames / 6 ms, input 240 frames / 5 ms) as minima, the latencies
// stay one period each, and the *5 ms stop arithmetic uses the real period (periodUs()).
//
// KERNWA #7 (12 Dec): fixed IOAudio2 data sources (yzddmr6/onepluspad-2pro-macos PR202 c96b2b992,
// BSD-2-Clause-Patent; method and schema citations in IcelandAudioDataSource.h, the pure publisher there):
// the built-in Mic and Speaker publish a read-only slct/dsrc control (ID 3) on the main element, 'imic' /
// 'ispk', so stock DictationServices sees an internal microphone (source 0 with no ssrc/ssc# scored it
// unusable, PR202's #199 on their tablet). PR202 was host-verified only (stock ASDT factory round-trip,
// score 101) and explicitly unbooted; the device proof here is owed (kernwa STATUS).
//
// INST17R8 N-13 (17 Dec 2026). icemic_level (built in by its code default 1; icemic_level=0 on a line: no input control, as
// before): the "Mic" device publishes an input-scope level control (ID 1, levl/vlme, scope 'inpt', the main element, raw
// 0..64 on sheng #162's curve, the speaker's map) that Sound > Input's slider and AppleScript's input volume drive through
// SetControlValue. It moves the gain of the one TX path the capture service runs, Fedora's UCM default (OnePlus-Pad4
// HiFi.conf "Mic"): AMIC1, the bottom microphone -> WCD9395 ADC1 -> swr2 -> TX macro DEC0; the gain is TX_DEC0 Volume
// (TX0_VOL_CTL, 1 dB steps): raw 64 = the UCM level (+0 dB, never above it), lower = that many dB down on the curve, raw 0
// = the register's floor (-84 dB). bsd/dev/hakios_iceland_adsp.c writes it from its capture loop (iceland_mic_level_set);
// ADC1 Volume 14 and MIC BIAS1 stay. The second microphone (AMIC5 / ADC2 / DEC1) is not used. A value the HAL sends as a
// Float32 / Float64 scalar (0..1) is taken as opp's decoder does. Method: opp drivers/soc/audio Sm8750Audio/AudioControl.h
// (yzddmr6/onepluspad-2pro-macos a7d97d915a, BSD-2-Clause-Patent: the input scope, the scalar decoding), piano's
// makeControl (above); values from our codec and UCM.
// The same commit makes icesnd_volctl's code default 1 (icesnd_volctl=0 on a line: no speaker volume, as before): proven on
// the RAM lines since AUD2, and the install line has no room for the word.
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOKitKeys.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/OSKextLib.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/ipc_mig.h>
#include <mach/message.h>
#include <pexpert/pexpert.h>
#include <sys/kauth.h>
#include <sys/proc.h>

#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
#include "IcelandAudioVolume.h"
#include "IcelandAudioDataSource.h"   // KERNWA #7: the fixed slct/dsrc publisher (host-tested there)

extern "C" {
void native_iceland_audio_probe(void);
void native_wait_for_launchd(const char *who);                          // NativeGopDisplayProbe.cpp
void redwood_audio_play(const int16_t *frames, uint32_t count);         // bsd/dev/redwood_audio.c
uint32_t redwood_audio_capture(int16_t *mono, uint32_t count);          // bsd/dev/redwood_audio.c
void iceland_hid_line(const char *line);                                // iokit/Native/IcelandHid/IcelandHidProbe.cpp
uint32_t iceland_snd_cap(void);                                         // bsd/dev/hakios_iceland_adsp.c
bool iceland_snd_volume(uint32_t q24);                                  // ... P123-97: true: the sound service applies it
uint32_t iceland_snd_latency(void);                                     // ... frames from this device to the speakers
void iceland_mic_level_set(int32_t db);                                 // ... INST17R8 N-13: the TX_DEC0 offset (0 .. -84 dB)
void iceland_mic_io(bool on);                                           // ... P123-96: macOS records from "Mic" (or stopped)
uint32_t iceland_mic_latency(void);                                     // ... frames from the microphone to this device
void iceland_mic_stats(uint32_t *opens, uint32_t *fails, int *rms);     // ... for the self-test
bool iceland_snd_is_live(void);
uint32_t hakios_icequiet(uint32_t family);                              // osfmk/arm64/loader_return.c: 0x02 = the statistics family
// For a post-mortem: the stage (4 published; negative: the step that failed) and the engines' counters.
extern volatile int iceland_audio_dev_stage;
extern volatile uint32_t iceland_audio_dev_clients, iceland_audio_dev_running, iceland_audio_dev_in_running;
extern volatile uint64_t iceland_audio_dev_periods, iceland_audio_dev_late, iceland_audio_dev_sound;
extern volatile uint64_t iceland_audio_dev_selectors, iceland_audio_dev_bad_selectors, iceland_audio_dev_maps;
extern volatile uint64_t iceland_audio_dev_in_periods, iceland_audio_dev_captured, iceland_audio_dev_starts;
extern volatile uint64_t iceland_audio_dev_in_padded;
// The microphone's source, for its stop line (bsd/dev/hakios_iceland_adsp.c, msv_take's clamp).
extern volatile uint64_t ice_icemic_skipped, ice_icemic_backlog;
volatile int iceland_audio_dev_stage;
volatile uint32_t iceland_audio_dev_clients, iceland_audio_dev_running, iceland_audio_dev_in_running;
volatile uint64_t iceland_audio_dev_periods, iceland_audio_dev_late, iceland_audio_dev_sound;
volatile uint64_t iceland_audio_dev_selectors, iceland_audio_dev_bad_selectors, iceland_audio_dev_maps;
volatile uint64_t iceland_audio_dev_in_periods, iceland_audio_dev_captured, iceland_audio_dev_starts;
volatile uint64_t iceland_audio_dev_in_padded;  // frames of the input periods the source could not give (zero-padded)
// DPA3: the DisplayPort device (icedpa 0x40). The sink and the DP driver's words; its own counters (the speaker's untouched).
uint32_t hakios_iceland_dpa_sink(const int16_t *frames, uint32_t count);                // bsd/dev/hakios_iceland_adsp.c
extern volatile uint32_t hakios_iceland_dpa_dev_want, hakios_iceland_dpa_dev_has;       // bsd/dev/hakios_iceland_dp.c
extern char hakios_iceland_dpa_dev_name[16];
extern uint32_t psci_smp_hvc;                                                           // 1: QEMU's virt
extern volatile uint32_t iceland_audio_dev_dp_running;          // read by hakios_iceland_adsp.c (the DP stream's open / close)
extern volatile uint64_t iceland_audio_dev_dp_starts;
volatile uint32_t iceland_audio_dev_dp_running;
volatile uint64_t iceland_audio_dev_dp_starts, iceland_audio_dev_dp_periods, iceland_audio_dev_dp_sound, iceland_audio_dev_dp_late;
volatile uint64_t iceland_audio_dev_dp_taken, iceland_audio_dev_dp_lost, iceland_audio_dev_dp_selectors, iceland_audio_dev_dp_maps;
volatile uint32_t iceland_audio_dev_dp_clients;
}

namespace {
enum : uint32_t {
	// The ring a whole number of periods (160 ms at any period; 32 periods at the default): the engine moves a period at a
	// time and never splits one at the wrap. The ring stays 7680 frames when the period changes (A2-lat).
	kRate = 48000, kRingFrames = 32 * 240, kDefaultPeriodFrames = 240,     // 5 ms at the default
	kChannels = 2, kInputChannels = 1, kStreamID = 1,
	// PERF11A rank6 (sheng #182, BSD-2-Clause-Patent; split reporting only): input and output latency and
	// safety offset are no longer one pair of numbers. Output keeps the proven two-period write-ahead
	// (the period being played plus one ahead); input reads one filled period behind the engine's fill.
	// Each latency is its path's one period of transport/capture-block delay. A2-lat makes the period a
	// runtime word (gPeriodFrames below, outSafetyOffset() and friends): the formulas are unchanged, with
	// sheng #182's floors at 48 kHz as minima (output safety 288 frames / 6 ms, input safety 240 / 5 ms),
	// so a 48-frame (1 ms) period reports 288 / 240, not 96 / 48. Tablet A/B still owes a listen check at
	// the input safety (unverified here).
	kTransportBuiltIn = 0x626c746e,                                 // 'bltn'
	kFormatLinearPCM = 0x6c70636d,                                  // 'lpcm'
	kFlagsS16 = 0x4 | 0x8,                                          // signed integer, packed (little endian)
	kTerminalSpeaker = 0x73706b72,                                  // 'spkr'
	kTerminalMicrophone = 0x6d696372,                               // 'micr'
	kStatusType = 0, kStreamMemory = 0x10000000,
	kSilence = 8,                                                   // samples no larger than this are silence
	// DPA3: the DisplayPort device's transports / terminals (CoreAudio's public kAudioDeviceTransportType* and
	// kAudioStreamTerminalType* values; IOAudioFamily 6fdf5140 IOAudioTypes.h:477-478 for 'dprt' / 'hdmi')
	kTransportDisplayPort = 0x64707274,                             // 'dprt'
	kTransportHdmi = 0x68646d69,                                    // 'hdmi'
	kTransportThunderbolt = 0x7468756e,                             // 'thun'
	kDpVolStart = 48,                                               // -16 dB on sheng #162's curve
	kDpLatency = 9600,      // 200 ms: up to 6 x 21.3 ms pieces at the DSP + the DP ring's start fill (A/V sync's figure)
};
// DPA3: icedpa_tt (0 'dprt', 1 'hdmi', 2 'thun') and the stream's terminal type to go with it
uint32_t gDpTransport = kTransportDisplayPort, gDpTerminal = kTransportDisplayPort;
struct EngineStatus { volatile uint64_t sampleTime, hostTime, seed, reserved, writeEnd; };
static_assert(sizeof(EngineStatus) >= 0x28, "the audio server refuses a smaller engine status");
static_assert(kRingFrames % kDefaultPeriodFrames == 0, "the ring holds whole periods at the default period");
constexpr int64_t
fixed64(uint32_t hz)
{
	return int64_t(hz) << 32;
}
// A2-lat: the engine period in frames, set once at the probe (initPeriodFrames, below); zero-init until
// then, so periodFrames() reads the default for anything asked before the probe runs. The allowed values
// (240, 96, 48) each divide the ring; initPeriodFrames re-checks that at run time before publishing it.
uint32_t gPeriodFrames;
uint32_t
periodFrames()
{
	return gPeriodFrames ? gPeriodFrames : kDefaultPeriodFrames;
}
uint32_t
outSafetyOffset()
{
	const uint32_t frames = 2 * periodFrames();

	return frames < 288u ? 288u : frames;          // sheng #182's 6 ms floor at 48 kHz
}
uint32_t
inSafetyOffset()
{
	const uint32_t frames = periodFrames();

	return frames < 240u ? 240u : frames;          // sheng #182's 5 ms floor at 48 kHz
}
uint32_t
outLatency()
{
	return periodFrames() + iceland_snd_latency();  // P123-97: and the pieces at the DSP (0 with icesnd_tone=0)
}
uint32_t
inLatency()
{
	return periodFrames() + iceland_mic_latency();  // P123-96: the DSP's 80 ms buffers (0 without the microphone)
}
// The period in us, so a stop line multiplies periods by it and divides once (no integer-ms truncation
// at the 1 ms period).
uint64_t
periodUs()
{
	return uint64_t(periodFrames()) * 1000000ULL / kRate;
}
void
initPeriodFrames()
{
	uint32_t n = kDefaultPeriodFrames;

	(void)PE_parse_boot_argn("iceaud_lat", &n, sizeof(n));
	if (n != 240 && n != 96 && n != 48) {
		n = kDefaultPeriodFrames;
	}
	if (kRingFrames % n != 0) {
		n = kDefaultPeriodFrames;
	}
	gPeriodFrames = n;
	IOLog("icesnddev: iceaud_lat %u frames (%llu ms)\n", gPeriodFrames, periodUs() / 1000);
}
// Wired kernel memory a client maps: the engine status and the ring.
const IOOptionBits kShared = IOOptionBits(kIODirectionInOut) | IOOptionBits(kIOMemoryKernelUserShared);
uint32_t gUnknownLogged;
const uid_t kAudioServer = 202;         // P123-96: _coreaudiod, the user macOS's audio server runs as
uint32_t gRefusedLogged;                // ... the lines about others that tried to open "Mic", bounded
uint64_t gClientsAt;                    // P123-W16: when the last connection opened or closed (uptime, for the worker's line)
uint32_t gOwnLogged, gVolLogged;        // AUD2: the ownership and volume lines, bounded
uint32_t gDpVolLogged;                  // DPA3: the TV's volume / mute lines, bounded (400)
bool gVolCtl;                           // AUD2: icesnd_volctl=1 (INST17R8: the code default)
bool gMicLevel;                         // INST17R8 N-13: icemic_level=1 (the code default)
// INST17R8 N-13: a raw value as the HAL sends it to the input: 0..64 as is; else a Float64 / Float32 scalar 0..1 (opp
// AudioControl.h sm8750_audio_input_percent's decoding), scaled to 0..64; anything else is refused (UINT32_MAX). Integer
// only (no FP in the kernel): the value is mantissa x 2^exp, times 64, rounded.
uint32_t
inputRaw(uint64_t raw)
{
	constexpr uint64_t kMax = uint64_t(iceaud::kVolRawMax);

	if (raw <= kMax) {
		return uint32_t(raw);
	}
	uint64_t m;
	int32_t e;
	if (raw >> 32) {                                        // Float64: no sign, a normal number
		const uint32_t ex = uint32_t(raw >> 52) & 0x7ffu;
		if ((raw >> 63) || ex == 0 || ex == 0x7ffu) {
			return UINT32_MAX;
		}
		m = (raw & ((1ULL << 52) - 1)) | 1ULL << 52;
		e = int32_t(ex) - 1075 + 6;                     // x 64
	} else {                                                // Float32: no sign, a normal number (not integer garbage)
		const uint32_t ex = uint32_t(raw >> 23) & 0xffu;
		if ((raw >> 31) || ex == 0 || ex == 0xffu) {
			return UINT32_MAX;
		}
		m = (raw & 0x7fffffu) | 1u << 23;
		e = int32_t(ex) - 150 + 6;
	}
	if (e >= 0) {
		return e > 6 || (m << e) > kMax ? UINT32_MAX : uint32_t(m << e);
	}
	if (e <= -63) {
		return 0;
	}
	const uint64_t v = (m + (1ULL << (-e - 1))) >> -e;
	return v > kMax ? UINT32_MAX : uint32_t(v);
}
}  // namespace

class IcelandAudioDevice : public IOService {
	OSDeclareDefaultStructors(IcelandAudioDevice)
	typedef IOService super;
public:
	IOBufferMemoryDescriptor *statusMemory, *ring;
	IOLock *lock;
	thread_t engine;
	bool running, stopping;
	bool isInput;                   // the microphone device: one input stream, filled from the capture source
	uint64_t startTime;
	uint64_t micStartPeriods, micStartCaptured;     // the counters at the microphone's StartIO (its stop line)
	uint64_t micStartPadded, micStartSkipped, micStartLate; // the same for the source's counters and the late periods
	uint32_t seed;
	int32_t hogOwner;
	IOLock *ownLock;                // AUD2 A-1a: serializes the owners' count with the engine's start and stop
	iceaud::Owners owners;
	iceaud::Slew slew;              // AUD2 A-1b: the engine's gain (the engine thread's)
	volatile uint32_t volWant;      // the controls' gain, Q24
	uint32_t volRaw;                // the volume control, 0..64
	bool volMute;
	// DPA3: the DisplayPort device
	bool isDp;                      // the TV / monitor behind the DP link: output, its own sink and counters
	volatile bool gone;             // unplugged: IO stopped, no new StartIO (set under ownLock)
	uint32_t dpPlug;                // the DP driver's plug number it was published for
	char dpName[24];
	uint64_t dpStartPeriods, dpStartSound, dpStartLate, dpStartTaken, dpStartLost; // the counters at its StartIO
	uint64_t outConsumed;             // PERF11A rank6: timeline frames consumed and cleared (the engine's out_consumed)
	uint64_t lateDropped;             // PERF11A rank6: frames the late-write guard dropped (object state, not __DATA)

	uint32_t
	channels() const
	{
		return isInput ? uint32_t(kInputChannels) : uint32_t(kChannels);
	}
	const char *
	label() const
	{
		return isDp ? "DisplayPort" : isInput ? "Mic" : "Speaker";
	}
	bool initDevice(bool input, bool dp = false);
	void forceStop();
	void free() override;
	bool start(IOService *provider) override;
	EngineStatus *
	status()
	{
		return static_cast<EngineStatus *>(statusMemory->getBytesNoCopy());
	}
	IOMemoryDescriptor *memory(uint32_t type);
	IOReturn startIO();
	IOReturn stopIO();
	IOReturn own(bool &mine, bool start);
	OSArray *controls();
	IOReturn setControl(uint32_t id, uint64_t raw);
	void publish(IORegistryEntry *entry);
	IOReturn setProperties(OSObject *properties) override;
	IOReturn apply(OSObject *properties, IORegistryEntry *client);
	using IOService::newUserClient;
	IOReturn newUserClient(task_t task, void *security, UInt32 type, OSDictionary *properties, IOUserClient **client) override;
	static void engineMain(void *, wait_result_t);
	void run();
};

class IcelandAudioUserClient : public IOUserClient {
	OSDeclareDefaultStructors(IcelandAudioUserClient)
	typedef IOUserClient super;
	IcelandAudioDevice *device;
	bool startedIO;                 // AUD2 A-1a: this connection's reference on the device's stream
	mach_port_t port;               // AUD2 A-1b: the type-0 notification port (icesnd_volctl=1 only)
public:
	bool start(IOService *provider) override;
	void free() override;
	IOReturn clientClose() override;
	void stop(IOService *provider) override;
	mach_msg_return_t notify(uint32_t id, uint32_t value);
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments, IOExternalMethodDispatch *dispatch,
	    OSObject *target, void *reference) override;
	IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override;
	IOReturn registerNotificationPort(mach_port_t port, UInt32 type, io_user_reference_t refCon) override;
	IOReturn setProperties(OSObject *properties) override;
};

OSDefineMetaClassAndStructors(IcelandAudioDevice, IOService)
OSDefineMetaClassAndStructors(IcelandAudioUserClient, IOUserClient)

namespace {
bool
setNumber(OSDictionary *d, const char *key, uint64_t value, unsigned bits = 32)
{
	OSNumber *n = OSNumber::withNumber(value, bits);
	if (!n) {
		return false;
	}
	const bool ok = d->setObject(key, n);

	n->release();
	return ok;
}
void
setNumber(IORegistryEntry *e, const char *key, uint64_t value, unsigned bits = 32)
{
	if (OSNumber *n = OSNumber::withNumber(value, bits)) {
		e->setProperty(key, n);
		n->release();
	}
}
OSDictionary *
format(uint32_t channels)
{
	OSDictionary *f = OSDictionary::withCapacity(8);
	if (!f) {
		return nullptr;
	}
	setNumber(f, "sample rate", uint64_t(fixed64(kRate)), 64);
	setNumber(f, "format ID", kFormatLinearPCM);
	setNumber(f, "format flags", kFlagsS16);
	setNumber(f, "bytes per packet", 2 * channels);
	setNumber(f, "frames per packet", 1);
	setNumber(f, "bytes per frame", 2 * channels);
	setNumber(f, "channels per frame", channels);
	setNumber(f, "bits per channel", 16);
	return f;
}
OSArray *
streams(uint32_t channels, uint32_t terminal)
{
	OSDictionary *stream = OSDictionary::withCapacity(8), *current = format(channels), *range = format(channels);
	OSArray *available = OSArray::withCapacity(1), *list = OSArray::withCapacity(1);
	if (stream && current && range && available && list) {
		setNumber(range, "min sample rate", uint64_t(fixed64(kRate)), 64);
		setNumber(range, "max sample rate", uint64_t(fixed64(kRate)), 64);
		available->setObject(range);
		setNumber(stream, "stream ID", kStreamID);
		setNumber(stream, "starting channel", 1);
		setNumber(stream, "latency", 0);
		setNumber(stream, "terminal type", terminal);
		stream->setObject("current format", current);
		stream->setObject("available formats", available);
		list->setObject(stream);
	}
	OSSafeReleaseNULL(stream);
	OSSafeReleaseNULL(current);
	OSSafeReleaseNULL(range);
	OSSafeReleaseNULL(available);
	return list;
}
uint64_t
absolute(uint64_t frames)
{
	uint64_t t;
	nanoseconds_to_absolutetime(frames * 1000000000ULL / kRate, &t);
	return t;
}
// AUD2 A-1b: one IOAudio2 control's description, the keys of piano's makeControl (PianoAudioDevice.cpp e76e8079): the volume
// (ID 1, levl/vlme, 0..64, a range map) or the mute (ID 2, togl/mute, 0..1), output scope, the main element, both channels.
// INST17R8 N-13: input = the microphone's level (scope 'inpt', its one channel; opp AudioControl.h's input scope)
OSDictionary *
makeControl(bool mute, uint32_t value, bool input = false)
{
	static const char *const keys[] = {
		"control ID", "UsageCase", "base class", "class", "scope", "element", "value", "minimum value", "maximum value",
		"left value", "center value", "right value", "left channel", "right channel", "IOAudioEngineDescription", "selectors",
		"mapping options", "descriptor", "integer steps",
	};
	const uint32_t values[] = {
		mute ? 2u : 1u, mute ? 2u : 1u, mute ? 0x746f676cu : 0x6c65766cu, mute ? 0x6d757465u : 0x766c6d65u,
		input ? 0x696e7074u : 0x6f757470u, 0,
		value, 0, mute ? 1u : uint32_t(iceaud::kVolRawMax), value, value, value, 1, input ? 1u : 2u, 0, 0, 0, 0, 1,
	};
	static_assert(sizeof(keys) / sizeof(keys[0]) == sizeof(values) / sizeof(values[0]), "one value a key");
	OSDictionary *d = OSDictionary::withCapacity(24);
	OSArray *selectors = OSArray::withCapacity(2), *map = mute ? nullptr : OSArray::withCapacity(16);
	if (!d || !selectors || (!mute && !map)) {
		OSSafeReleaseNULL(d);
		OSSafeReleaseNULL(selectors);
		OSSafeReleaseNULL(map);
		return nullptr;
	}
	for (uint32_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
		setNumber(d, i == 18 && !mute ? "transfer function" : keys[i], i == 18 && !mute ? 0 : values[i]);
	}
	setNumber(d, "SampleRate", uint64_t(fixed64(kRate)), 64);
	d->setObject("read only", kOSBooleanFalse);
	static const uint32_t propertySelectors[2] = { 0x6376616cu, 0x63726e67u };      // 'cval', 'crng'
	for (uint32_t s : propertySelectors) {
		if (OSNumber *n = OSNumber::withNumber(s, 32)) {
			selectors->setObject(n);
			n->release();
		}
	}
	d->setObject("property selectors", selectors);
	selectors->release();
	// sheng #162's curve: 16 ranges of four raw steps; dB as signed 32.32 (eighths x 2^29; a quarter step = span x 2^27)
	for (uint32_t s = 0; map && s < 16; s++) {
		if (OSDictionary *r = OSDictionary::withCapacity(4)) {
			setNumber(r, "start int value", 4 * s);
			setNumber(r, "start db value", uint64_t(int64_t(iceaud::kStepDb8[s]) * (int64_t(1) << 29)), 64);
			setNumber(r, "integer steps", 4);
			setNumber(r, "db per step", uint64_t(int64_t(iceaud::kStepDb8[s + 1] - iceaud::kStepDb8[s]) * (int64_t(1) << 27)), 64);
			map->setObject(r);
			r->release();
		}
	}
	if (map) {
		d->setObject("range map", map);
		map->release();
	}
	return d;
}
}  // namespace

bool
IcelandAudioDevice::initDevice(bool input, bool dp)
{
	if (!super::init(nullptr)) {
		return false;
	}
	isInput = input;
	isDp = dp && !input;
	hogOwner = -1;
	volRaw = isDp ? uint32_t(kDpVolStart) : uint32_t(iceaud::kVolRawMax);  // 0 dB: the level of a line without the word
	volWant = iceaud::gainQ24(volRaw, false);                               // (DPA3: the TV starts at -16 dB)
	iceaud::slewReset(slew, volWant);
	lock = IOLockAlloc();
	ownLock = IOLockAlloc();
	statusMemory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kShared, page_size, page_size);
	ring = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kShared, kRingFrames * 2 * channels(), page_size);
	if (!lock || !ownLock || !statusMemory || !ring) {
		return false;
	}
	bzero(statusMemory->getBytesNoCopy(), page_size);
	bzero(ring->getBytesNoCopy(), ring->getLength());
	return true;
}

void
IcelandAudioDevice::free()
{
	OSSafeReleaseNULL(statusMemory);
	OSSafeReleaseNULL(ring);
	if (lock) {
		IOLockFree(lock);
	}
	lock = nullptr;
	if (ownLock) {
		IOLockFree(ownLock);
	}
	ownLock = nullptr;
	super::free();
}

// The description the audio server caches and classifies the device by. Published on the device and copied onto each user
// client, since the server reads some keys through the service and some through the connection.
void
IcelandAudioDevice::publish(IORegistryEntry *e)
{
	// The audio server's VirtualAudio layer picks the physical-device class by the UID (piano's note): "Speaker", "Mic".
	const char *uid = isDp ? "DisplayPort-0" : isInput ? "Mic" : "Speaker";
	e->setProperty("device UID", uid);
	e->setProperty("device name", isDp ? dpName : uid);
	e->setProperty("device manufacturer", isDp ? "iceland" : "Apple Inc.");
	e->setProperty("model UID", isDp ? "iceland-DisplayPort" : uid);
	// DPA3: the TV is not built in: DisplayPort's own transport and its own clock domain
	setNumber(e, "transport type", isDp ? gDpTransport : uint32_t(kTransportBuiltIn));
	setNumber(e, "clock domain", isDp ? 2 : 1);     // the server warns that a built-in device in clock domain 0 is unusual
	setNumber(e, "output latency", isDp ? uint32_t(kDpLatency) : outLatency());
	setNumber(e, "input latency", inLatency());
	setNumber(e, "output safety offset", outSafetyOffset());
	setNumber(e, "input safety offset", inSafetyOffset());
	setNumber(e, "io buffer frame size", kRingFrames);
	setNumber(e, "sample rate", uint64_t(fixed64(kRate)), 64);
	setNumber(e, "exclusive access owner", uint32_t(hogOwner));
	e->setProperty("is running", running ? kOSBooleanTrue : kOSBooleanFalse);
	e->setProperty("is private", kOSBooleanFalse);
	e->setProperty("supports prewarming", kOSBooleanFalse);
	e->setProperty("supports client description", kOSBooleanFalse);
	e->setProperty("wants output trap", kOSBooleanFalse);
	e->setProperty("wants input trap", kOSBooleanFalse);
	// One direction each: the speaker device has an output stream, the microphone device an input stream.
	if (OSArray *a = streams(channels(), isDp ? gDpTerminal : isInput ? uint32_t(kTerminalMicrophone) :
	    uint32_t(kTerminalSpeaker))) {
		e->setProperty(isInput ? "input streams" : "output streams", a);
		a->release();
	}
	if (OSArray *a = controls()) {          // empty (as before) unless icesnd_volctl=1 on the speaker; always on the TV
		e->setProperty("controls", a);
		a->release();
	}
	e->setProperty("iceland-audio-transport", isDp ? "adsp-displayport" : "redwood-audio");
	if (isDp) {
		setNumber(e, "iceland-dp-plug", dpPlug);
	}
}

// AUD2 A-1b: the speaker's volume and mute with icesnd_volctl=1; else none. DPA3: the TV's always.
// KERNWA #7 (yzddmr6 PR202 c96b2b992, BSD-2-Clause-Patent; IcelandAudioDataSource.h): the built-in Mic and
// Speaker also publish one fixed read-only data-source control (ID 3, slct/dsrc 'imic'/'ispk' on the main
// element), published whether or not icesnd_volctl is on, so Siri/Dictation accepts the built-in mic as
// internal (stock source 0 / no ssrc scored it unusable). The TV is not built in and gets none. SetControlValue
// still refuses every ID but 1/2 (see setControl), so ID 3 has no write path.
OSArray *
IcelandAudioDevice::controls()
{
	OSArray *a = OSArray::withCapacity(3);
	for (uint32_t id = 1; a && (isDp || (gVolCtl && !isInput)) && id <= 2; id++) {
		if (OSDictionary *d = makeControl(id == 2, id == 2 ? uint32_t(volMute) : volRaw)) {
			a->setObject(d);
			d->release();
		}
	}
	if (a && isInput && gMicLevel) {        // INST17R8 N-13: the microphone's input level (ID 1 only: no input mute)
		if (OSDictionary *d = makeControl(false, volRaw, true)) {
			a->setObject(d);
			d->release();
		}
	}
	if (a && !isDp) {
		iceaud::addDataSource<OSDictionary, OSNumber, OSString>(a, 3, isInput, kOSBooleanTrue,
		    [](OSDictionary *d, const char *key, uint32_t v) { return setNumber(d, key, v); });
	}
	return a;
}

// AUD2 A-1b: SetControlValue's control ID and raw value (the HAL converts its scalar / dB to raw): the gain the engine moves to
IOReturn
IcelandAudioDevice::setControl(uint32_t id, uint64_t raw)
{
	if (isInput) {
		// INST17R8 N-13: the microphone's level: the curve's dB, rounded to TX_DEC0's 1 dB steps; raw 0 = its floor
		if (!gMicLevel || id != 1 || raw > uint64_t(iceaud::kVolRawMax)) {
			return kIOReturnBadArgument;
		}
		IOLockLock(lock);
		volRaw = uint32_t(raw);
		IOLockUnlock(lock);
		iceland_mic_level_set(raw == 0 ? -84 : -((4 - iceaud::rawDb8(uint32_t(raw))) / 8));
		publish(this);
		return kIOReturnSuccess;
	}
	if ((!gVolCtl && !isDp) || (id != 1 && id != 2) || raw > (id == 1 ? uint64_t(iceaud::kVolRawMax) : 1)) {
		return kIOReturnBadArgument;
	}
	IOLockLock(lock);
	if (id == 1) {
		volRaw = uint32_t(raw);
	} else {
		volMute = raw != 0;
	}
	volWant = iceaud::gainQ24(volRaw, volMute);
	IOLockUnlock(lock);
	publish(this);                  // the new value in the description the HAL reads back
	return kIOReturnSuccess;
}

// AUD2 A-1a: this owner's reference (mine) taken or given back; the first starts the engine, only the last stops it
IOReturn
IcelandAudioDevice::own(bool &mine, bool start)
{
	IOLockLock(ownLock);
	const int r = iceaud::own(owners, mine, start, [this] { return startIO() == kIOReturnSuccess ? 0 : 1; },
	    [this] { stopIO(); });
	const uint32_t users = owners.users;
	IOLockUnlock(ownLock);
	if (r > 0 && users != 0 && gOwnLogged < 16) {
		gOwnLogged++;
		IOLog("icesnddev: %s: a StopIO / close %s: the engine keeps running for %u owner(s)\n", label(),
		    r == 1 ? "by one of its owners" : "by a connection that owns no stream", users);
	}
	return r < 0 ? kIOReturnNoResources : kIOReturnSuccess;
}

bool
IcelandAudioDevice::start(IOService *provider)
{
	if (!super::start(provider)) {
		return false;
	}
	publish(this);
	if (!isDp) {
		IOLog("icesnddev: %s: fixed IOAudio2 data source '%s' published (read-only, main element)\n", label(),
		    isInput ? "Internal Microphone" : "Internal Speakers");
	}
	setProperty("IOUserClientClass", "IcelandAudioUserClient");
	registerService();
	return true;
}

// The one property the audio server writes (through the connection): "exclusive access owner", the pid holding hog mode,
// or -1. It takes hog mode on the device before it builds its ports and gives up if refused. Other keys are accepted and
// ignored.
IOReturn
IcelandAudioDevice::apply(OSObject *properties, IORegistryEntry *client)
{
	OSDictionary *d = OSDynamicCast(OSDictionary, properties);
	if (!d) {
		return kIOReturnBadArgument;
	}
	if (OSNumber *owner = OSDynamicCast(OSNumber, d->getObject("exclusive access owner"))) {
		IOLockLock(lock);
		hogOwner = int32_t(owner->unsigned32BitValue());
		IOLockUnlock(lock);
		setNumber(this, "exclusive access owner", uint32_t(hogOwner));
		if (client) {
			setNumber(client, "exclusive access owner", uint32_t(hogOwner));
		}
		IOLog("icesnddev: exclusive access owner %d\n", hogOwner);
	}
	return kIOReturnSuccess;
}

IOReturn
IcelandAudioDevice::setProperties(OSObject *properties)
{
	return apply(properties, nullptr);
}

// P123-96: "Mic" opens for macOS's audio server alone: a program that opened it by itself would hear the room with no question
// asked and no recording dot. launchd runs that server as a user of its own, _coreaudiod (com.apple.audio.coreaudiod.plist; uid
// 202 in macOS 27.3's list of users), which no program of a person's is.
IOReturn
IcelandAudioDevice::newUserClient(task_t task, void *security, UInt32 type, OSDictionary *properties, IOUserClient **client)
{
	if (isInput && iceland_mic_latency() != 0 && kauth_getuid() != kAudioServer) {
		if (gRefusedLogged < 16) {
			char name[33] = { 0 };

			gRefusedLogged++;
			proc_selfname(name, sizeof(name));
			IOLog("icesnddev: \"Mic\" is not opened for %s[%d] (uid %u): only the audio server may; programs record through it\n",
			    name, proc_selfpid(), kauth_getuid());
		}
		return kIOReturnNotPermitted;
	}
	return super::newUserClient(task, security, type, properties, client);
}

IOMemoryDescriptor *
IcelandAudioDevice::memory(uint32_t type)
{
	if (type == kStatusType) {
		return statusMemory;
	}
	if (type == kStreamMemory + kStreamID) {
		return ring;
	}
	return nullptr;
}

// DPA3: the TV unplugged (the DP driver's ask gone; its stream already stopped): every owner's reference dropped, the engine
// stopped, and no StartIO taken from now on. The connections' later StopIO / close find nothing to give back.
void
IcelandAudioDevice::forceStop()
{
	IOLockLock(ownLock);
	gone = true;
	owners.users = 0;
	stopIO();
	IOLockUnlock(ownLock);
}

IOReturn
IcelandAudioDevice::startIO()
{
	IOLockLock(lock);
	if (gone) {                     // DPA3: unplugged
		IOLockUnlock(lock);
		return kIOReturnNotAttached;
	}
	if (!running) {
		while (stopping) {
			IOLockSleep(lock, &stopping, THREAD_UNINT);
		}
		bzero(ring->getBytesNoCopy(), ring->getLength());
		EngineStatus *s = status();
		startTime = mach_absolute_time();
		s->sampleTime = 0;
		s->hostTime = startTime;
		s->seed = ++seed;
		s->writeEnd = 0;
		iceaud::slewReset(slew, volWant);       // AUD2: a new stream starts at the controls' gain, no ramp
		if (isInput) {
			iceland_mic_io(true);   // P123-96: the microphone opens now (about half a second, silence till then)
		}
		__asm__ volatile ("dmb ish" ::: "memory");
		running = true;
		setProperty("is running", kOSBooleanTrue);
		if (kernel_thread_start(engineMain, this, &engine) == KERN_SUCCESS) {
			thread_deallocate(engine);
		} else {
			running = false;
		}
		if (isDp) {
			// DPA3: the TV's own bit and counters (the speaker's amplifier gate and own check never see them)
			dpStartPeriods = iceland_audio_dev_dp_periods;
			dpStartSound = iceland_audio_dev_dp_sound;
			dpStartLate = iceland_audio_dev_dp_late;
			dpStartTaken = iceland_audio_dev_dp_taken;
			dpStartLost = iceland_audio_dev_dp_lost;
			iceland_audio_dev_dp_starts = iceland_audio_dev_dp_starts + 1;
			__asm__ volatile ("dmb ish" ::: "memory");
			iceland_audio_dev_dp_running = running ? 1 : 0;
			IOLog("icesnddev: DP IO STARTED (start %llu, plug %u): the audio server plays to \"%s\" (volume %u/64%s)\n",
			    iceland_audio_dev_dp_starts, dpPlug, dpName, volRaw, volMute ? ", MUTED" : "");
		} else if (isInput) {
			iceland_audio_dev_in_running = running ? 1 : 0;
			if (!running) {
				iceland_mic_io(false);
			}
		} else {
			iceland_audio_dev_running = running ? 1 : 0;
		}
		if (!isDp) {
			iceland_audio_dev_starts = iceland_audio_dev_starts + 1;
		}
		if (isInput) {
			// w4-audio round 6: a line at once (the worker's comes up to 5 s later): a recorder has the microphone, and
			// the PC that plays for it starts on this line.
			micStartPeriods = iceland_audio_dev_in_periods;
			micStartCaptured = iceland_audio_dev_captured;
			micStartPadded = iceland_audio_dev_in_padded;
			micStartSkipped = ice_icemic_skipped;
			micStartLate = iceland_audio_dev_late;
			IOLog("icesnddev: MIC IO STARTED (start %llu): the audio server records from \"Mic\"\n",
			    iceland_audio_dev_starts);
		}
	}
	const bool ok = running;
	IOLockUnlock(lock);
	return ok ? kIOReturnSuccess : kIOReturnNoResources;
}

IOReturn
IcelandAudioDevice::stopIO()
{
	IOLockLock(lock);
	if (running) {
		running = false;
		stopping = true;
		while (stopping) {
			IOLockSleep(lock, &stopping, THREAD_UNINT);     // the engine thread clears it as it leaves
		}
		setProperty("is running", kOSBooleanFalse);
		if (isDp) {
			iceland_audio_dev_dp_running = 0;
			const uint64_t p = iceland_audio_dev_dp_periods - dpStartPeriods;
			IOLog("icesnddev: DP IO STOPPED%s (plug %u): %llu periods (%llu ms), %llu with sound, %llu late; %llu frames taken by "
			    "the DP stream's ring, %llu lost (no sound service / ring full)\n", gone ? " (unplugged)" : "", dpPlug, p,
			    p * periodUs() / 1000,
			    iceland_audio_dev_dp_sound - dpStartSound, iceland_audio_dev_dp_late - dpStartLate,
			    iceland_audio_dev_dp_taken - dpStartTaken, iceland_audio_dev_dp_lost - dpStartLost);
		} else if (isInput) {
			iceland_audio_dev_in_running = 0;
			iceland_mic_io(false);          // P123-96: put back 2 s from now, unless it is wanted again
			// w4-audio round 7: one line per recording with what became of its periods: the engine's, how much of the
			// source's was missing (zero-padded), what the source's clamp dropped while this reader was reading, the
			// periods its engine was late for, and the backlog the source found at the recording's first read.
			IOLog("icesnddev: MIC IO STOPPED: %llu periods (%llu ms), %llu frames delivered to the engine, %llu zero-padded, "
			    "%llu skipped by the source, %llu late periods (backlog dropped at start %llu)\n",
			    iceland_audio_dev_in_periods - micStartPeriods,
			    (iceland_audio_dev_in_periods - micStartPeriods) * periodUs() / 1000,
			    iceland_audio_dev_captured - micStartCaptured, iceland_audio_dev_in_padded - micStartPadded,
			    ice_icemic_skipped - micStartSkipped, iceland_audio_dev_late - micStartLate, ice_icemic_backlog);
		} else {
			iceland_audio_dev_running = 0;
		}
	}
	IOLockUnlock(lock);
	return kIOReturnSuccess;
}

void
IcelandAudioDevice::engineMain(void *self, wait_result_t)
{
	static_cast<IcelandAudioDevice *>(self)->run();
}

// One period per pass, on the device's own clock: period n ends at startTime + n periods. The period the hardware position
// just passed goes to the transport, then the ring is erased there so a client that stops writing plays silence. The zero
// time stamp moves at each wrap of the ring.
void
IcelandAudioDevice::run()
{
	retain();
	int16_t *buffer = static_cast<int16_t *>(ring->getBytesNoCopy());
	uint64_t done = 0;
	uint64_t wePrev = 0, droppedRun = 0;	// PERF11A rank6: the late-write guard's writeEnd evidence and this run's drops
	bool weSane = true;
	for (;;) {
		IOLockLock(lock);
		const bool live = running;
		IOLockUnlock(lock);
		if (!live) {
			break;
		}
		const uint64_t deadline = startTime + absolute(done + gPeriodFrames);
		if (mach_absolute_time() > deadline + absolute(gPeriodFrames)) {
			if (isDp) {
				iceland_audio_dev_dp_late = iceland_audio_dev_dp_late + 1;
			} else {
				iceland_audio_dev_late = iceland_audio_dev_late + 1;
			}
		} else {
			clock_delay_until(deadline);
		}
		int16_t *at = buffer + uint32_t(done % kRingFrames) * channels();
		if (!isInput) {
			/*
			 * PERF11A rank6 ghost-echo guard (sheng #182's late-WriteMix drop past out_consumed,
			 * adapted: Apple's audio server writes this ring directly, there is no HAL WriteMix
			 * here to skip samples in). The engine zeroes each period as it consumes it, so samples
			 * found in this slot while the server's writeEnd has not reached this period's timeline
			 * start cannot be this period's samples: they are a late write for the previous wrap of
			 * the slot, which would otherwise replay one ring (160 ms) later as an echo. Drop them
			 * to silence and count the frames. Fail-open: the guard scrubs only while writeEnd reads
			 * as a sane monotonic timeline (non-decreasing, at most a ring plus a period ahead of
			 * the play position); any other reading disables it for this run and playback is as before.
			 */
			const uint64_t we = status()->writeEnd;

			if (weSane) {
				if (we >= wePrev && we <= done + kRingFrames + gPeriodFrames) {
					wePrev = we;
					if (we <= done) {
						bool leftover = false;

						for (uint32_t i = 0; i < gPeriodFrames * channels() && !leftover; i++) {
							leftover = at[i] != 0;
						}
						if (leftover) {
							bzero(at, gPeriodFrames * 2 * channels());
							lateDropped = lateDropped + gPeriodFrames;
							droppedRun = droppedRun + gPeriodFrames;
						}
					}
				} else {
					weSane = false;
				}
			}
		}
		if (isDp) {
			// DPA3: the TV: the period at its own volume / mute (always: its controls are always published), then to the DP
			// stream's ring (the ADSP's DISPLAY_PORT_RX_0 path); erased behind, as the speaker's
			bool sound = false;
			iceaud::apply(at, gPeriodFrames, slew, volWant, done);
			for (uint32_t i = 0; i < gPeriodFrames * kChannels && !sound; i++) {
				sound = at[i] > int16_t(kSilence) || at[i] < -int16_t(kSilence);
			}
			const uint32_t taken = hakios_iceland_dpa_sink(at, gPeriodFrames);
			bzero(at, gPeriodFrames * 2 * kChannels);
			iceland_audio_dev_dp_taken = iceland_audio_dev_dp_taken + taken;
			iceland_audio_dev_dp_lost = iceland_audio_dev_dp_lost + (gPeriodFrames - taken);
			if (sound) {
				iceland_audio_dev_dp_sound = iceland_audio_dev_dp_sound + 1;
			}
			iceland_audio_dev_dp_periods = iceland_audio_dev_dp_periods + 1;
		} else if (isInput) {
			// The microphone: the period the position just passed, from the capture source; what it cannot give is silence.
			// Round 7: the source is asked again for what is still missing (one period, gPeriodFrames frames,
			// against its 5760-frame priming block), so a period that can be filled is; a call that gives nothing ends it.
			uint32_t captured = 0;

			while (captured < gPeriodFrames) {
				const uint32_t given = redwood_audio_capture(at + captured, gPeriodFrames - captured);
				if (!given) {
					break;
				}
				captured += given;
			}
			if (captured < gPeriodFrames) {
				bzero(at + captured, (gPeriodFrames - captured) * 2);
				iceland_audio_dev_in_padded = iceland_audio_dev_in_padded + (gPeriodFrames - captured);
			}
			iceland_audio_dev_captured = iceland_audio_dev_captured + captured;
			iceland_audio_dev_in_periods = iceland_audio_dev_in_periods + 1;
		} else {
			bool sound = false;
			if (gVolCtl && iceland_snd_volume(volWant)) {
				iceaud::slewReset(slew, volWant);       // P123-97: the sound service's, behind its compressor and limiter
			} else if (gVolCtl) {
				iceaud::apply(at, gPeriodFrames, slew, volWant, done);  // AUD2 A-1b: the control's gain (ramped, dithered)
			}
			for (uint32_t i = 0; i < gPeriodFrames * kChannels && !sound; i++) {
				sound = at[i] > int16_t(kSilence) || at[i] < -int16_t(kSilence);
			}
			redwood_audio_play(at, gPeriodFrames);
			bzero(at, gPeriodFrames * 2 * kChannels);
			if (sound) {
				iceland_audio_dev_sound = iceland_audio_dev_sound + 1;
			}
			iceland_audio_dev_periods = iceland_audio_dev_periods + 1;
		}
		done += gPeriodFrames;
		if (!isInput) {
			outConsumed = done;	// PERF11A rank6: this period is consumed and cleared (both output branches zero behind them)
		}
		if (done % kRingFrames == 0) {
			EngineStatus *s = status();
			s->hostTime = startTime + absolute(done);
			__asm__ volatile ("dmb ish" ::: "memory");
			s->sampleTime = done;
			__asm__ volatile ("dmb ish" ::: "memory");
		}
	}
	if (!isInput && droppedRun != 0) {
		IOLog("icesnddev: %s: late-write guard dropped %llu frames past out_consumed %llu this run (ghost echo; %llu total)\n",
		    label(), droppedRun, outConsumed, lateDropped);
	}
	IOLockLock(lock);
	stopping = false;
	IOLockWakeup(lock, &stopping, false);
	IOLockUnlock(lock);
	release();
}

bool
IcelandAudioUserClient::start(IOService *provider)
{
	device = OSDynamicCast(IcelandAudioDevice, provider);
	if (!device || !super::start(provider)) {
		device = nullptr;
		return false;
	}
	device->retain();               // DPA3: the device outlives this connection (a TV's is terminated at its unplug)
	// iceland: the kernel's own locking of the methods and setProperties (IOUserClient.cpp asks every client to say so)
	setProperty(kIOUserClientDefaultLockingKey, kOSBooleanTrue);
	setProperty(kIOUserClientDefaultLockingSetPropertiesKey, kOSBooleanTrue);
	setProperty(kIOUserClientDefaultLockingSingleThreadExternalMethodKey, kOSBooleanTrue);
	device->publish(this);
	if (device->isDp) {
		iceland_audio_dev_dp_clients = iceland_audio_dev_dp_clients + 1;
	} else {
		gClientsAt = mach_absolute_time();
		iceland_audio_dev_clients = iceland_audio_dev_clients + 1;
	}
	return true;
}

void
IcelandAudioUserClient::free()
{
	if (port != MACH_PORT_NULL) {
		releaseNotificationPort(port);
		port = MACH_PORT_NULL;
	}
	OSSafeReleaseNULL(device);      // DPA3: the start()'s retain
	super::free();
}

// AUD2 A-1a: a closing connection gives back only its own reference (the engine stops only if it was the last owner)
IOReturn
IcelandAudioUserClient::clientClose()
{
	if (device) {
		device->own(startedIO, false);
	}
	startedIO = false;
	if (!isInactive()) {
		terminate();
	}
	return kIOReturnSuccess;
}

void
IcelandAudioUserClient::stop(IOService *provider)
{
	if (device && device->isDp) {
		iceland_audio_dev_dp_clients = iceland_audio_dev_dp_clients - 1;
	} else {
		gClientsAt = mach_absolute_time();
		iceland_audio_dev_clients = iceland_audio_dev_clients - 1;
	}
	super::stop(provider);
}

IOReturn
IcelandAudioUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *a, IOExternalMethodDispatch *,
    OSObject *, void *)
{
	if (!device) {
		return kIOReturnNotAttached;
	}
	if (device->isDp) {
		iceland_audio_dev_dp_selectors = iceland_audio_dev_dp_selectors + 1;
	} else {
		iceland_audio_dev_selectors = iceland_audio_dev_selectors + 1;
	}
	switch (selector) {
	case 0: case 10: {                                      // StartIO, StartIOWithFlags: this connection's reference
		if (device->gone) {
			return kIOReturnNotAttached;            // DPA3: the TV is unplugged
		}
		IOReturn r = device->own(startedIO, true);
		if (selector == 10 && a->scalarOutputCount >= 1) {
			a->scalarOutput[0] = 0;
			a->scalarOutputCount = 1;
		}
		return r;
	}
	case 1: case 11:                                        // StopIO, StopIOWithFlags: given back (the last stops)
		return device->own(startedIO, false);
	case 2:                                                 // SetControlValue: control ID, raw (icesnd_volctl=1; icemic_level=1)
		if (a->scalarInputCount >= 2 && a->scalarInput[0] <= 2 &&
		    device->setControl(uint32_t(a->scalarInput[0]), device->isInput ? inputRaw(a->scalarInput[1]) :
		    a->scalarInput[1]) == kIOReturnSuccess) {
			const uint32_t id = uint32_t(a->scalarInput[0]);
			const uint32_t raw = device->isInput ? device->volRaw : uint32_t(a->scalarInput[1]);
			const int32_t e = -iceaud::rawDb8(device->volRaw);
			if (device->isInput) {                  // INST17R8 N-13 (setControl published the device)
				const mach_msg_return_t sent = notify(id, raw);
				if (a->scalarOutputCount >= 1) {
					a->scalarOutput[0] = raw;
					a->scalarOutputCount = 1;
				}
				if (gVolLogged < 64) {
					gVolLogged++;
					IOLog("icesnddev: Mic level %u/64 (sent %#llx) = TX_DEC0 %s%d dB from the UCM level (AMIC1 -> ADC1 -> "
					    "DEC0); cval %#x\n", raw, a->scalarInput[1], raw == 0 ? "floor -" : "-", raw == 0 ? 84 :
					    (4 + e) / 8, sent);
				}
				return kIOReturnSuccess;
			}
			device->publish(this);
			const mach_msg_return_t sent = notify(id, raw);
			if (a->scalarOutputCount >= 1) {
				a->scalarOutput[0] = raw;
				a->scalarOutputCount = 1;
			}
			if (device->isDp && gDpVolLogged < 400) {
				gDpVolLogged++;
				IOLog("icesnddev: DP volctl: %s %u: volume %u/64 = -%d.%03d dB%s, gain %u/16777216 (sheng #162 curve); cval %#x\n",
				    id == 1 ? "volume" : "mute", raw, device->volRaw, e / 8, e % 8 * 125, device->volMute ? ", MUTED" : "",
				    device->volWant, sent);
			} else if (!device->isDp && gVolLogged < 64) {
				gVolLogged++;
				IOLog("icesnddev: volctl: %s %u: volume %u/64 = -%d.%03d dB%s, gain %u/16777216 (sheng #162 curve); cval %#x\n",
				    id == 1 ? "volume" : "mute", raw, device->volRaw, e / 8, e % 8 * 125, device->volMute ? ", MUTED" : "",
				    device->volWant, sent);
			}
			return kIOReturnSuccess;
		}
		if (gUnknownLogged < 16) {
			gUnknownLogged++;
			IOLog("icesnddev: SetControlValue on %s (%u scalars: %#llx %#llx, %u bytes): %s\n",
			    device->label(), a->scalarInputCount, a->scalarInputCount > 0 ? a->scalarInput[0] : 0,
			    a->scalarInputCount > 1 ? a->scalarInput[1] : 0, a->structureInputSize, gVolCtl || device->isDp ? "refused" :
			    "no control is published");
		}
		return kIOReturnBadArgument;
	case 3:                                                 // PerformConfigChange: none is ever requested
		return kIOReturnSuccess;
	case 4: {                                               // SetNominalSampleRate: the one rate there is
		int64_t rate = 0;
		if (a->structureInputSize == sizeof(rate)) {
			memcpy(&rate, a->structureInput, sizeof(rate));
		}
		return rate == fixed64(kRate) ? kIOReturnSuccess : kIOReturnUnsupported;
	}
	case 5: {                                               // SetStreamCurrentFormat: only the published format
		struct {
			int64_t rate;
			uint32_t id, flags, bytesPerPacket, framesPerPacket, bytesPerFrame, channels, bits, reserved;
		} f;
		if (a->scalarInputCount < 1 || a->structureInputSize != sizeof(f)) {
			return kIOReturnBadArgument;
		}
		memcpy(&f, a->structureInput, sizeof(f));
		return f.rate == fixed64(kRate) && f.id == kFormatLinearPCM && f.channels == device->channels() && f.bits == 16
		       ? kIOReturnSuccess : kIOReturnUnsupported;
	}
	case 6: case 12:                                        // SetStreamActive, SetClientDescription
		return kIOReturnSuccess;
	default:
		iceland_audio_dev_bad_selectors = iceland_audio_dev_bad_selectors + 1;
		if (gUnknownLogged < 16) {
			gUnknownLogged++;
			IOLog("icesnddev: selector %u is not one this device knows (%u scalars, %u bytes)\n", selector,
			    a->scalarInputCount, a->structureInputSize);
		}
		return kIOReturnUnsupported;
	}
}

IOReturn
IcelandAudioUserClient::clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory)
{
	IOMemoryDescriptor *m = device ? device->memory(type) : nullptr;
	if (!m) {
		return kIOReturnBadArgument;
	}
	m->retain();
	*memory = m;
	*options = 0;
	if (device->isDp) {
		iceland_audio_dev_dp_maps = iceland_audio_dev_dp_maps + 1;
	} else {
		iceland_audio_dev_maps = iceland_audio_dev_maps + 1;
	}
	return kIOReturnSuccess;
}

IOReturn
IcelandAudioUserClient::setProperties(OSObject *properties)
{
	return device ? device->apply(properties, this) : kIOReturnNotReady;
}

// The audio server registers for config-change requests; this device never asks for one. AUD2: with icesnd_volctl=1 the
// type-0 port is kept for the control-value notifications (released when replaced and in free()); without, as before.
IOReturn
IcelandAudioUserClient::registerNotificationPort(mach_port_t p, UInt32 type, io_user_reference_t)
{
	if ((gVolCtl || (device && device->isDp)) && type == 0) {      // DPA3: the TV's controls are always published
		const mach_port_t old = port;
		port = p;
		if (old != MACH_PORT_NULL) {
			releaseNotificationPort(old);
		}
	}
	return kIOReturnSuccess;
}

// AUD2 A-1b: the applied value to the HAL, piano's AudioControlNotification.h form (e76e8079): one counted 32-byte record
// ('cval', the control ID, the raw value) after the header and two words; the kernel's 32-byte header is the user's 24 on
// copyout, so the HAL gets piano's 64-byte message. Never waits (a full queue loses the notice; the registry has the value).
mach_msg_return_t
IcelandAudioUserClient::notify(uint32_t id, uint32_t value)
{
	struct {
		mach_msg_header_t header;
		uint32_t reserved, count;
		uint32_t controlID, event;
		int32_t value;
		uint32_t pad[5];
	} m;
	static_assert(sizeof(m) == sizeof(mach_msg_header_t) + 40, "the IOAudio2 record message");
	if (port == MACH_PORT_NULL) {
		return MACH_SEND_INVALID_DEST;
	}
	bzero(&m, sizeof(m));
	m.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
	m.header.msgh_size = sizeof(m);
	m.header.msgh_remote_port = port;
	m.count = 1;
	m.controlID = id;
	m.event = 0x6376616c;           // 'cval'
	m.value = int32_t(value);
	return mach_msg_send_from_kernel_with_options(&m.header, sizeof(m), MACH64_SEND_TIMEOUT, MACH_MSG_TIMEOUT_NONE);
}

namespace {
// OSMetaClass keeps its superclass after the vtable pointer and the reserved expansion pointer (libkern/c++/OSMetaClass.h:
// reserved, superClassLink, className). Checked against the superclass the class was defined with before it is changed,
// and the new parent must itself derive from that class, so every cast the C++ class allows stays true.
bool
reparent(const OSMetaClass *meta, const OSMetaClass *defined, const char *family)
{
	const OSSymbol *name = OSSymbol::withCString(family);
	const OSMetaClass *parent = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
	OSSafeReleaseNULL(name);
	const OSMetaClass **link = reinterpret_cast<const OSMetaClass **>(const_cast<OSMetaClass *>(meta)) + 2;
	bool conforms = false;
	for (const OSMetaClass *c = parent; c && !conforms; c = c->getSuperClass()) {
		conforms = c == defined;
	}
	if (!parent || *link != defined || !conforms) {
		return false;
	}
	*link = parent;
	return true;
}

IcelandAudioDevice *gDevices[2];        // the speaker, the microphone (never released once published)

// icesnddev_selftest=1 (QEMU's check of both engines with no audio server: it comes minutes later there): each published
// device's engine started as StartIO does and stopped after 2 s. The speaker's ring is given 150 ms of a 500 Hz tone at a
// quarter of full scale behind the engine's first two periods, as the server would write it: it goes to the sink (QEMU:
// the virtio sound device's file). The microphone's engine takes its periods from the capture source (icemicdev_test=1:
// the test square). One line says what the counters did. Never on by default; no hardware is touched by it.
void
selfTest()
{
	static const int16_t quarter[8] = { 0, 5793, 8192, 5793, 0, -5793, -8192, -5793 };     // 8192 sin(2 pi k / 8)
	const uint64_t periods = iceland_audio_dev_periods, sound = iceland_audio_dev_sound, late = iceland_audio_dev_late;
	const uint64_t inPeriods = iceland_audio_dev_in_periods, captured = iceland_audio_dev_captured;
	IOReturn out = kIOReturnNotAttached, in = kIOReturnNotAttached;
	bool outOwned = false, inOwned = false;         // AUD2: the self-test is an owner like any connection

	if (gDevices[0]) {
		out = gDevices[0]->own(outOwned, true);
		if (out == kIOReturnSuccess) {
			int16_t *ring = static_cast<int16_t *>(gDevices[0]->ring->getBytesNoCopy());
			for (uint32_t f = 2 * gPeriodFrames; f < kRingFrames; f++) {    // 96 frames a cycle: 500 Hz, whole cycles
				ring[2 * f] = ring[2 * f + 1] = quarter[f / 12 % 8];
			}
		}
	}
	if (gDevices[1]) {
		in = gDevices[1]->own(inOwned, true);
	}
	IOSleep(2000);
	if (gDevices[0]) {
		gDevices[0]->own(outOwned, false);
	}
	if (gDevices[1]) {
		gDevices[1]->own(inOwned, false);
	}
	IOLog("icesnddev: self-test: speaker engine %#x, 2 s: %llu periods (%llu with sound, %llu late); mic engine %#x: %llu "
	    "periods, %llu frames from the source\n", out, iceland_audio_dev_periods - periods, iceland_audio_dev_sound - sound,
	    iceland_audio_dev_late - late, in, iceland_audio_dev_in_periods - inPeriods, iceland_audio_dev_captured - captured);
}

// The self-test's own tone, 500 Hz: 96 frames a cycle in eight steps, a quarter of full scale.
const int16_t kTestTone[8] = { 0, 5793, 8192, 5793, 0, -5793, -8192, -5793 };

// How strong that tone is in the last 160 ms "Mic" has recorded (its ring holds 80 cycles of it), whatever else is heard: in dB, in
// steps of 3, from the smallest sample up; 0: none of it.
int
heardTone()
{
	const int16_t *ring = static_cast<const int16_t *>(gDevices[1]->ring->getBytesNoCopy());
	int64_t a = 0, b = 0;

	for (uint32_t f = 0; f < kRingFrames; f++) {
		a += ring[f] * kTestTone[f / 12 % 8];
		b += ring[f] * kTestTone[(f / 12 + 2) % 8];             // a quarter of a cycle on: the tone's phase does not matter
	}
	a /= int64_t(kRingFrames) << 8;
	b /= int64_t(kRingFrames) << 8;
	return a != 0 || b != 0 ? 3 * (63 - __builtin_clzll(uint64_t(a * a + b * b))) : 0;
}

// icesnddev_selftest=2 (P123-96, the tablet with nobody there): the microphone beside the speakers, by this device's own IO, as
// the audio server starts it. Once the sound service is up: 9 s of the tone from the speaker with a recording of 5 s in the middle
// of it. That is the first recording of this boot, so what only the first one asks for (the codec's supplies, one of them the
// amplifiers' too, and the DSP's clocks) falls into sound that plays. Then a recording of 4 s with nothing playing, then 20 short
// ones. (The volume is 48 of 64 for the tone, then what it was.) PASS: every recording gave sound, none failed, the sound service
// is still up, and the tone is at least 21 dB stronger in the recording beside it: the microphone hears the speaker, so both paths
// run at once. The two levels are for whoever reads the line: a quiet tone may add little to a noisy room.
void
micSelfTest()
{
	bool out = false, in = false;
	uint32_t opens = 0, fails = 0, opens0 = 0, fails0 = 0, frames0 = 0, given = 0;
	int alone = -99, beside = -99, tone = 0, noise = 0;

	for (uint32_t s = 0; s < 120 && !iceland_snd_is_live(); s++) {
		IOSleep(1000);
	}
	if (!gDevices[0] || !gDevices[1] || !iceland_snd_is_live()) {
		IOLog("icesnddev: mic self-test: not done: %s\n", iceland_snd_is_live() ? "no device" :
		    "no sound service in 120 s");
		return;
	}
	IOSleep(2000);
	iceland_mic_stats(&opens0, &fails0, nullptr);

	IcelandAudioDevice *d = gDevices[0];
	const uint32_t vol = d->volRaw;
	const bool mute = d->volMute;
	(void)d->setControl(1, 48);
	(void)d->setControl(2, 0);
	if (d->own(out, true) == kIOReturnSuccess) {
		int16_t *ring = static_cast<int16_t *>(d->ring->getBytesNoCopy());
		for (uint32_t ms = 0; ms < 9000; ms += 20) {
			uint64_t ns = 0;
			absolutetime_to_nanoseconds(mach_absolute_time() - d->startTime, &ns);
			const uint64_t from = ns * 48 / 1000000 + 2 * gPeriodFrames, to = from + kRingFrames - 4 * gPeriodFrames;
			for (uint64_t f = from; f < to; f++) {                  // as the server writes: ahead of the engine
				const uint32_t at = uint32_t(f % kRingFrames);
				ring[2 * at] = ring[2 * at + 1] = kTestTone[f / 12 % 8];
			}
			d->status()->writeEnd = to;
			if (ms == 2000 || ms == 7000) {
				tone = ms == 7000 ? heardTone() : 0;
				gDevices[1]->own(in, ms == 2000);
			}
			IOSleep(20);
		}
		d->own(out, false);
	}
	(void)d->setControl(2, mute);
	(void)d->setControl(1, vol);
	IOSleep(4000);
	iceland_mic_stats(&opens, &fails, &beside);
	gDevices[1]->own(in, true);
	IOSleep(4000);
	noise = heardTone();
	gDevices[1]->own(in, false);
	IOSleep(4000);
	iceland_mic_stats(&opens, &fails, &alone);
	for (uint32_t i = 0; i < 20; i++) {
		frames0 = uint32_t(iceland_audio_dev_captured);
		gDevices[1]->own(in, true);
		IOSleep(2500);
		gDevices[1]->own(in, false);
		given += uint32_t(iceland_audio_dev_captured) != frames0;
		IOSleep(i % 2 ? 300 : 3500);                                    // within the 2 s it stays open, and after it
	}
	IOSleep(4000);
	iceland_mic_stats(&opens, &fails, nullptr);
	const bool live = iceland_snd_is_live();
	IOLog("icesnddev: mic self-test: beside the speaker's tone %d dBFS rms, alone %d dBFS rms; the tone itself %d dB, then %d dB; "
	    "20 short recordings, %u with sound; %u opened, %u failed; the sound service is %s: %s\n", beside, alone, tone, noise, given,
	    opens - opens0, fails - fails0, live ? "up" : "DOWN", beside > -99 && alone > -99 && tone >= noise + 21 && given == 20 &&
	    fails == fails0 && live ? "PASS" : "FAIL");
}

// AUD2 A-1a's test, icesnddev_own=1 (off by default): two kernel owners on the speaker, as two connections hold it: the
// first one's stop must leave the engine running, the last one's stops it (one line, PASS / FAIL). =2 also: once the audio
// server's own IO runs (a sound plays; icesnddev_beep makes some), a probe owner opens and closes beside it: the server's
// stream must go on with no restart (up to 3 tries if that IO ends inside the 300 ms; 30 min at most). No hardware beyond
// what any StartIO does (with icesnd=1 the amplifiers follow the speaker's IO).
void
ownCheck(void *parameter, wait_result_t)
{
	IcelandAudioDevice *d = gDevices[0];
	bool a = false, b = false;
	uint64_t s0 = iceland_audio_dev_starts, p0;

	d->own(a, true);
	d->own(b, true);
	IOSleep(100);
	p0 = iceland_audio_dev_periods;
	d->own(a, false);
	IOSleep(100);
	const bool kept = d->running && iceland_audio_dev_periods > p0;
	d->own(b, false);
	IOLog("icesnddev: own check: of 2 owners the first stopped: engine %s (%llu periods on), %llu start(s); then the last: "
	    "engine %s: %s\n", kept ? "kept running" : "STOPPED", iceland_audio_dev_periods - p0, iceland_audio_dev_starts - s0,
	    d->running ? "running (another owner)" : "stopped", kept && iceland_audio_dev_starts - s0 <= 1 ? "PASS" : "FAIL");
	for (uint32_t tries = 0, ms = 0; uintptr_t(parameter) == 2 && tries < 3 && ms < 1800000; ms += 20) {
		IOSleep(20);
		if (!d->running || d->owners.users == 0) {
			continue;
		}
		s0 = iceland_audio_dev_starts;
		p0 = iceland_audio_dev_periods;
		d->own(a, true);
		IOSleep(200);
		d->own(a, false);
		IOSleep(100);
		const uint32_t users = d->owners.users;
		const bool ok = d->running && iceland_audio_dev_starts == s0 &&
		    iceland_audio_dev_periods > p0 + 200000ULL / periodUs();       // 200 ms of periods (was 40 at 5 ms)
		tries++;
		IOLog("icesnddev: own check %u, during the audio server's IO: a probe owner opened and closed: engine %s, %llu "
		    "periods, %llu restart(s), owners %u: %s\n", tries, d->running ? "running" : "stopped", iceland_audio_dev_periods - p0,
		    iceland_audio_dev_starts - s0, users, ok ? "PASS" : users == 0 ? "the server stopped too (again)" : "FAIL");
		if (ok || users != 0) {
			return;
		}
		ms += 300;
	}
}

// One device on a built-in nub of IOResources: the speaker ("iceland-audio-out") or the microphone ("iceland-audio-in").
int
publishDevice(IOService *resources, bool input)
{
	IOService *nub = OSTypeAlloc(IOService);
	if (!nub || !nub->init()) {
		OSSafeReleaseNULL(nub);
		return -3;
	}
	nub->setName(input ? "iceland-audio-in" : "iceland-audio-out");
	nub->setProperty("built-in", kOSBooleanTrue);
	if (!nub->attach(resources)) {
		nub->release();
		return -3;
	}
	nub->registerService();
	IcelandAudioDevice *device = OSTypeAlloc(IcelandAudioDevice);
	const bool ok = device && device->initDevice(input) && device->attach(nub) && device->start(nub);
	if (!ok) {
		if (device) {
			if (device->getProvider()) {
				device->detach(nub);
			}
			device->release();
		}
		return -4;
	}
	gDevices[input ? 1 : 0] = device;
	return 4;
}

// ---- DPA3: the DisplayPort device (icedpa 0x40) ------------------------------------------------------------------------------
IcelandAudioDevice *gDp;                // the TV's device while published (our reference) and its nub
IOService *gDpNub;

const char *
fourcc(uint32_t v, char *s)
{
	for (uint32_t i = 0; i < 4; i++) {
		const char c = char((v >> (24 - 8 * i)) & 0xff);
		s[i] = c >= 0x20 && c < 0x7f ? c : '?';
	}
	s[4] = 0;
	return s;
}

// The TV's device on a nub of IOResources ("iceland-audio-dp", not built in): 4 published, < 0 not
int
publishDp(uint32_t plug, const char *name)
{
	IOService *resources = IOService::getResourceService();
	IOService *nub = resources ? OSTypeAlloc(IOService) : nullptr;
	if (!nub || !nub->init()) {
		OSSafeReleaseNULL(nub);
		return -3;
	}
	nub->setName("iceland-audio-dp");
	nub->setProperty("built-in", kOSBooleanFalse);
	if (!nub->attach(resources)) {
		nub->release();
		return -3;
	}
	nub->registerService();
	IcelandAudioDevice *device = OSTypeAlloc(IcelandAudioDevice);
	bool ok = device && device->initDevice(false, true);
	if (ok) {
		device->dpPlug = plug;
		strlcpy(device->dpName, name != nullptr && name[0] != 0 ? name : "DisplayPort", sizeof(device->dpName));
		ok = device->attach(nub) && device->start(nub);
	}
	if (!ok) {
		if (device) {
			if (device->getProvider()) {
				device->detach(nub);
			}
			device->release();
		}
		nub->terminate();
		nub->release();
		return -4;
	}
	gDp = device;
	gDpNub = nub;
	char t[5], m[5];
	const int32_t e = -iceaud::rawDb8(device->volRaw);
	IOLog("icesnddev: DP \"%s\" published as an IOAudio2Device (UID DisplayPort-0, plug %u): 48 kHz, 2 x 16 bit, transport '%s', "
	    "terminal '%s', clock domain 2; volume %u/64 = -%d.%03d dB and mute controls; its periods go to the ADSP's "
	    "DISPLAY_PORT_RX_0 stream (hakios_iceland_dpa_sink)\n", device->dpName, plug, fourcc(gDpTransport, t),
	    fourcc(gDpTerminal, m), device->volRaw, e / 8, e % 8 * 125);
	return 4;
}

// The TV gone (the DP driver's ask withdrawn after its stream stopped): its IO stopped (every owner's reference dropped), then
// the device terminated, so the audio server drops it and moves its default output elsewhere
void
unpublishDp(const char *why)
{
	IcelandAudioDevice *d = gDp;
	IOService *nub = gDpNub;
	if (d == nullptr) {
		return;
	}
	const bool wasRunning = d->running;
	const uint32_t users = d->owners.users;
	d->forceStop();
	gDp = nullptr;
	gDpNub = nullptr;
	nub->terminate();
	IOLog("icesnddev: DP \"%s\" unpublished (%s, plug %u): %s, then the device terminated (the audio server drops it and its "
	    "output falls back); %u connection(s) open then\n", d->dpName, why, d->dpPlug, wasRunning ?
	    (users != 0 ? "IT WAS PLAYING: its IO stopped first" : "its engine stopped first") : "it was not playing",
	    iceland_audio_dev_dp_clients);
	d->release();
	nub->release();
}

// a line when the audio server's use of the TV changed (connections, maps, IO), and one every 10 s while its IO runs (P123-95: that
// one is a statistics line, icequiet family 0x02, as the one a minute of the worker below)
struct DpSeen {
	uint32_t clients, running;
	uint64_t maps, periods, taken, lost, sound, late, at;
};
void
dpStatus(DpSeen &v, uint64_t nowMs)
{
	const uint32_t clients = iceland_audio_dev_dp_clients, running = iceland_audio_dev_dp_running;
	const uint64_t maps = iceland_audio_dev_dp_maps;
	const bool changed = clients != v.clients || maps != v.maps || running != v.running;
	if (!changed && !(running && nowMs - v.at >= 10000 && !hakios_icequiet(0x02))) {
		return;
	}
	const uint64_t dt = nowMs - v.at ? nowMs - v.at : 1;
	IOLog("icesnddev: DP %s: connections %u, maps %llu, selectors %llu; IO %s; %llu periods (+%llu), %llu with sound (+%llu), %llu "
	    "late (+%llu); %llu frames to the DP ring (%llu/s since the last line), %llu lost (+%llu)\n", changed ? "changed" : "10 s",
	    clients, maps, iceland_audio_dev_dp_selectors, running ? "RUNNING" : "stopped", iceland_audio_dev_dp_periods,
	    iceland_audio_dev_dp_periods - v.periods, iceland_audio_dev_dp_sound, iceland_audio_dev_dp_sound - v.sound,
	    iceland_audio_dev_dp_late, iceland_audio_dev_dp_late - v.late, iceland_audio_dev_dp_taken,
	    (iceland_audio_dev_dp_taken - v.taken) * 1000 / dt, iceland_audio_dev_dp_lost, iceland_audio_dev_dp_lost - v.lost);
	v.clients = clients;
	v.running = running;
	v.maps = maps;
	v.periods = iceland_audio_dev_dp_periods;
	v.taken = iceland_audio_dev_dp_taken;
	v.lost = iceland_audio_dev_dp_lost;
	v.sound = iceland_audio_dev_dp_sound;
	v.late = iceland_audio_dev_dp_late;
	v.at = nowMs;
}

uint64_t
uptimeMs()
{
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000000ULL;
}

// sleep ms in 100 ms steps, the status lines going on
void
dpWait(DpSeen &v, uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 100) {
		IOSleep(100);
		dpStatus(v, uptimeMs());
	}
}

// icedpa_qtest=1 on QEMU's virt (no DP, no DSP: the sink takes nothing, the frames count as lost): the device's life without
// hardware. Published (plug 1); 2 s of IO by a kernel owner with a tone in its ring; kept published icedpa_qtest_s s (default
// 240: on QEMU the audio server comes minutes after launchd; the "changed" lines say whether it opened and mapped the
// device); then unplugged WHILE a kernel owner plays (the forced stop); re-plugged (plug 2) 5 s later, 60 s, unplugged. One
// verdict line. Never on the tablet.
void
dpQemuTest(DpSeen &v)
{
	static const int16_t q[8] = { 0, 5793, 8192, 5793, 0, -5793, -8192, -5793 };
	uint32_t holdS = 240;
	bool mine = false, ok = true;

	PE_parse_boot_argn("icedpa_qtest_s", &holdS, sizeof(holdS));
	holdS = holdS < 10 ? 10 : holdS > 1200 ? 1200 : holdS;
	IOLog("icesnddev: DP qtest (QEMU): publish, 2 s of IO, %u s published, an unplug while playing, a re-plug, an unplug\n",
	    holdS);
	dpWait(v, 5000);
	ok = publishDp(1, "DisplayPort") == 4 && ok;
	const uint64_t p0 = iceland_audio_dev_dp_periods, s0 = iceland_audio_dev_dp_sound;
	IOReturn r = gDp ? gDp->own(mine, true) : kIOReturnNotAttached;
	if (r == kIOReturnSuccess) {
		int16_t *ring = static_cast<int16_t *>(gDp->ring->getBytesNoCopy());
		for (uint32_t f = 2 * gPeriodFrames; f < kRingFrames; f++) {    // 1 kHz at a quarter of full scale (before the volume)
			ring[2 * f] = ring[2 * f + 1] = q[f / 6 % 8];
		}
	}
	dpWait(v, 2000);
	if (gDp) {
		gDp->own(mine, false);
	}
	const uint64_t periods = iceland_audio_dev_dp_periods - p0, sound = iceland_audio_dev_dp_sound - s0;
	const uint64_t wantPeriods = 96000ULL / periodFrames();        // 2 s of periods (was 400, 360..440, at 5 ms)
	ok = ok && r == kIOReturnSuccess && periods >= wantPeriods * 9 / 10 && periods <= wantPeriods * 11 / 10 &&
	    sound > 0 && iceland_audio_dev_dp_running == 0;
	IOLog("icesnddev: DP qtest: 2 s of IO: start %#x, %llu periods (%llu with sound), engine %s\n", r, periods, sound,
	    iceland_audio_dev_dp_running ? "STILL RUNNING" : "stopped");
	dpWait(v, holdS * 1000);
	bool mine2 = false;
	r = gDp ? gDp->own(mine2, true) : kIOReturnNotAttached;
	dpWait(v, 500);
	const bool playing = iceland_audio_dev_dp_running != 0;
	unpublishDp("qtest: an unplug while playing");
	const bool stopped = iceland_audio_dev_dp_running == 0 && gDp == nullptr;
	bool mine3 = false;
	ok = ok && r == kIOReturnSuccess && playing && stopped;
	dpWait(v, 5000);
	ok = publishDp(2, "DisplayPort") == 4 && ok;
	const IOReturn again = gDp ? gDp->own(mine3, true) : kIOReturnNotAttached;
	dpWait(v, 1000);
	if (gDp) {
		gDp->own(mine3, false);
	}
	dpWait(v, 59000);
	unpublishDp("qtest: the last unplug");
	ok = ok && again == kIOReturnSuccess && gDp == nullptr && iceland_audio_dev_dp_running == 0;
	IOLog("icesnddev: DP qtest: unplug while playing: %s, engine %s; re-plug: start %#x; the audio server's connections now %u, "
	    "maps %llu in all: %s\n", playing ? "it was playing" : "it was NOT playing", stopped ? "stopped, device gone" : "NOT stopped",
	    again, iceland_audio_dev_dp_clients, iceland_audio_dev_dp_maps, ok ? "PASS" : "FAIL");
}

// The TV's worker (icedpa 0x40): every 100 ms, the DP driver's ask (hakios_iceland_dpa_dev_want: the plug, 0 none) against what is
// published; has = the plug published (0 none): hakios_iceland_dp.c waits for 0 before its engine goes off
void
dpWorker(void *, wait_result_t)
{
	DpSeen v = { ~0u, ~0u, ~0ull, 0, 0, 0, 0, 0, uptimeMs() };
	uint32_t failed = 0, qtest = 0;

	if (psci_smp_hvc != 0 && PE_parse_boot_argn("icedpa_qtest", &qtest, sizeof(qtest)) && qtest == 1) {
		dpQemuTest(v);
		return;
	}
	for (;;) {
		IOSleep(100);
		__asm__ volatile ("dmb ish" ::: "memory");
		const uint32_t want = hakios_iceland_dpa_dev_want;
		if (gDp != nullptr && want != gDp->dpPlug) {
			unpublishDp(want == 0 ? "the DP driver: HPD low or the link changes; the DP stream already stopped" :
			    "the DP driver: a new plug");
		}
		if (gDp == nullptr && want == 0) {
			failed = 0;
		}
		if (gDp == nullptr && want != 0 && want != failed) {
			char name[16];
			memcpy(name, hakios_iceland_dpa_dev_name, sizeof(name));
			name[sizeof(name) - 1] = 0;
			const int r = publishDp(want, name);
			if (r != 4) {
				failed = want;
				IOLog("icesnddev: DP device NOT published (plug %u, stage %d): the TV stays silent until the next plug\n", want, r);
			}
		}
		const uint32_t has = gDp != nullptr ? gDp->dpPlug : 0;
		if (hakios_iceland_dpa_dev_has != has) {
			__asm__ volatile ("dmb ish" ::: "memory");
			hakios_iceland_dpa_dev_has = has;
			__asm__ volatile ("dmb ish" ::: "memory");
		}
		dpStatus(v, uptimeMs());
	}
}

// Links the two classes under the family's and publishes the speaker device, and with icesnddev=2 the microphone device.
int
attach(bool mic, bool *micPublished)
{
	IOService *resources = IOService::getResourceService();
	if (!resources) {
		return -1;
	}
	iceland_audio_dev_stage = 1;
	// Normally loaded already, for IOAVFamily; a no-op then.
	const OSReturn family = OSKextLoadKextWithIdentifier("com.apple.iokit.IOAudio2Family");
	IOLog("icesnddev: IOAudio2Family load %#x\n", family);
	iceland_audio_dev_stage = 2;
	if (!reparent(IcelandAudioDevice::metaClass, IOService::metaClass, "IOAudio2Device") ||
	    !reparent(IcelandAudioUserClient::metaClass, IOUserClient::metaClass, "IOAudio2DeviceUserClient")) {
		return -2;
	}
	iceland_audio_dev_stage = 3;
	const int speaker = publishDevice(resources, false);
	if (speaker == 4 && mic) {
		*micPublished = publishDevice(resources, true) == 4;
	}
	return speaker;
}

// The worker: the device once launchd runs, then a line whenever the audio server's use of it changed (at most one in 5 s),
// and one a minute while the engine runs.
void
worker(void *parameter, wait_result_t)
{
	const bool mic = uintptr_t(parameter) == 2;
	bool micPublished = false;
	uint32_t beepAt = 0, beeps = 0;

	PE_parse_boot_argn("icesnddev_beep", &beepAt, sizeof(beepAt));
	native_wait_for_launchd("icesnddev");
	const int stage = attach(mic, &micPublished);
	iceland_audio_dev_stage = stage;
	if (stage != 4) {
		IOLog("icesnddev: none (stage %d: %s)\n", stage, stage == -2 ? "IOAudio2Family's classes were not found" :
		    stage == -1 ? "no IOResources" : "the device could not be made");
		return;
	}
	IOLog("icesnddev: \"Speaker\" published as an IOAudio2Device, 48 kHz, 2 x 16 bit, transport redwood-audio (its sink "
	    "plays it: the DSP's sound service with icesnd=1, QEMU's virtio sound; none: silence)\n");
	IOLog("icesnddev: the sound service's cap by this line: %u of 32767 (3277 = -20.0 dBFS, what a line without icesnd_cap "
	    "gets; more needs icesnd_loud=1)\n", iceland_snd_cap());
	if (mic) {
		IOLog("icesnddev: \"Mic\" %s, 48 kHz, 1 x 16 bit, from redwood-audio's capture source (%s); input level %s\n",
		    micPublished ? "published as an IOAudio2Device" :
		    "NOT published", iceland_mic_latency() ? "icemic_od=1: the bottom microphone, opened while macOS records" :
		    "silence", gMicLevel ? "on (icemic_level: AMIC1 -> ADC1 -> TX DEC0, TX_DEC0 Volume)" : "off");
	}
	if (gVolCtl) {
		IOLog("icesnddev: icesnd_volctl=1: \"Speaker\" publishes a volume (0-64 on sheng #162's curve: 0 mute, -51.0..0 dB in 16 "
		    "steps, 480-frame ramp, TPDF dither) and a mute control; the cap above stays\n");
	}
	uint32_t dpa = 0, tt = 0;
	thread_t dpThread;
	if (PE_parse_boot_argn("icedpa", &dpa, sizeof(dpa)) && (dpa & 0x40u) != 0) {        // DPA3: the TV's device
		char t[5], m[5];
		PE_parse_boot_argn("icedpa_tt", &tt, sizeof(tt));
		gDpTransport = tt == 1 ? uint32_t(kTransportHdmi) : tt == 2 ? uint32_t(kTransportThunderbolt) :
		    uint32_t(kTransportDisplayPort);
		gDpTerminal = tt == 1 ? uint32_t(kTransportHdmi) : uint32_t(kTransportDisplayPort);
		const bool started = kernel_thread_start(dpWorker, nullptr, &dpThread) == KERN_SUCCESS;
		if (started) {
			thread_deallocate(dpThread);
		}
		IOLog("icesnddev: icedpa 0x40 (DPA3): the DisplayPort device (UID DisplayPort-0, transport '%s', terminal '%s', volume "
		    "and mute) follows the DP driver's ask: published while the link is up and the sink offers LPCM, unpublished at "
		    "its unplug; worker %s\n", fourcc(gDpTransport, t), fourcc(gDpTerminal, m), started ? "started" : "NOT started");
	}
	uint32_t test = 0;
	if (PE_parse_boot_argn("icesnddev_selftest", &test, sizeof(test)) && test == 1) {
		selfTest();
	} else if (test == 2) {
		micSelfTest();
	}
	uint32_t ownTest = 0;
	thread_t checker;
	if (PE_parse_boot_argn("icesnddev_own", &ownTest, sizeof(ownTest)) && (ownTest == 1 || ownTest == 2) &&
	    kernel_thread_start(ownCheck, reinterpret_cast<void *>(uintptr_t(ownTest)), &checker) == KERN_SUCCESS) {
		thread_deallocate(checker);
	}
	uint32_t clients = 0, running = 0, quiet = 0;
	uint64_t selectors = 0, maps = 0;
	for (;;) {
		// w4-audio (16 Nov): six presses, the letter q and Command-J in turn. Run w4-audio-d2-2l-r3 had the audio server on
		// the device (clients 2) and 0 starts: nothing played. The login kit has no auto-login, so the Finder is not in
		// front there; Command-J is a key equivalent no window claims, which an AppKit application answers with its alert
		// sound (a GUESS for the login window: the line after each press says whether the engine ran).
		IOSleep(beepAt != 0 && beeps < 6 ? 1000 : 5000);
		if (beepAt != 0 && beeps < 6) {
			uint64_t ns = 0;
			absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
			if (ns / 1000000000ULL >= beepAt + 3ULL * beeps) {
				const bool command = (beeps & 1) != 0;
				beeps++;
				if (iceland_audio_dev_clients != 0) {
					iceland_hid_line(command ? "K 8 0d" : "K 0 14");   // Command-J / the letter q down ...
					IOSleep(60);
					iceland_hid_line("K 0");                        // ... and up
					IOLog("icesnddev: beep %u of 6 at %llu s: %s typed (the alert sound of whatever is in front, if it has "
					    "no use for the key); speaker engine %s, %llu periods with sound so far\n", beeps,
					    ns / 1000000000ULL, command ? "Command-J" : "the letter q",
					    iceland_audio_dev_running ? "running" : "stopped", iceland_audio_dev_sound);
				} else {
					IOLog("icesnddev: beep %u of 6 at %llu s: not typed, the audio server does not hold the speaker\n",
					    beeps, ns / 1000000000ULL);
				}
			}
		}
		const uint32_t runningNow = iceland_audio_dev_running | iceland_audio_dev_in_running << 1;
		if (clients == iceland_audio_dev_clients && running == runningNow &&
		    selectors == iceland_audio_dev_selectors && maps == iceland_audio_dev_maps && (!running || hakios_icequiet(0x02) ||
		    ++quiet < 12)) {
			continue;
		}
		quiet = 0;
		clients = iceland_audio_dev_clients;
		running = runningNow;
		selectors = iceland_audio_dev_selectors;
		maps = iceland_audio_dev_maps;
		// P123-W16: up to 5 s late, so it says by how much (at the restart of 22 Dec this line was read as the sound device
		// closing last; the audio server had left 4.75 s earlier)
		uint64_t ago = 0;
		absolutetime_to_nanoseconds(mach_absolute_time() - gClientsAt, &ago);
		IOLog("icesnddev: clients %u, maps %llu, selectors %llu (%llu unknown), %llu starts; speaker %s, periods %llu (%llu "
		    "with sound, %llu late); mic %s, periods %llu (%llu frames from the source); clients changed %llu ms ago\n", clients,
		    maps, selectors, iceland_audio_dev_bad_selectors, iceland_audio_dev_starts, running & 1 ? "running" : "stopped",
		    iceland_audio_dev_periods, iceland_audio_dev_sound, iceland_audio_dev_late, running & 2 ? "running" :
		    "stopped", iceland_audio_dev_in_periods, iceland_audio_dev_captured, ago / 1000000);
	}
}
}  // namespace

void
native_iceland_audio_probe(void)
{
	uint32_t enabled = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("icesnddev", &enabled, sizeof(enabled)) || (enabled != 1 && enabled != 2)) {
		return;
	}
	uint32_t volctl = 1, miclvl = 1;        // INST17R8 N-13: both built in by their code default; =0 on a line: off
	(void)PE_parse_boot_argn("icesnd_volctl", &volctl, sizeof(volctl));
	(void)PE_parse_boot_argn("icemic_level", &miclvl, sizeof(miclvl));
	gVolCtl = volctl == 1;
	gMicLevel = miclvl == 1;
	initPeriodFrames();           // A2-lat: set once, before the worker publishes any device
	if (kernel_thread_start(worker, reinterpret_cast<void *>(uintptr_t(enabled)), &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		IOLog("icesnddev: no thread\n");
	}
}

#endif /* XNU_TARGET_OS_OSX */
