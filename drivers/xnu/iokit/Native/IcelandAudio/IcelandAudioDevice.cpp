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
// capture service, hakios_iceland_adsp.c icemic_svc=1 -- or silence). Volume and mute stay the audio server's: its
// VirtualAudio layer makes the "Speaker" UID a speaker port with its own software volume, so what reaches the ring is
// already at the user's level, and the kernel's cap (icesnd_cap) bounds it below that; a SetControlValue call is logged.
// icesnddev_beep=T: at T s of uptime, if the audio server holds the speaker, six presses 3 s apart, the letter q and
// Command-J in turn, through the HID keyboard (iceland_hid_line): with the Finder in front and nothing to select the
// letter is the alert sound -- a sound from macOS with nobody at the tablet. Off by default.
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
#include <pexpert/pexpert.h>

#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX

extern "C" {
void native_iceland_audio_probe(void);
void native_wait_for_launchd(const char *who);                          // NativeGopDisplayProbe.cpp
void redwood_audio_play(const int16_t *frames, uint32_t count);         // bsd/dev/redwood_audio.c
uint32_t redwood_audio_capture(int16_t *mono, uint32_t count);          // bsd/dev/redwood_audio.c
void iceland_hid_line(const char *line);                                // iokit/Native/IcelandHid/IcelandHidProbe.cpp
uint32_t iceland_snd_cap(void);                                         // bsd/dev/hakios_iceland_adsp.c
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
}

namespace {
enum : uint32_t {
	// The ring a whole number of periods (32, 160 ms): the engine moves a period at a time and never splits one at the wrap.
	kRate = 48000, kRingFrames = 32 * 240, kPeriodFrames = 240,     // 5 ms
	kChannels = 2, kInputChannels = 1, kStreamID = 1,
	kSafetyOffset = 2 * kPeriodFrames, kLatency = kPeriodFrames,
	kTransportBuiltIn = 0x626c746e,                                 // 'bltn'
	kFormatLinearPCM = 0x6c70636d,                                  // 'lpcm'
	kFlagsS16 = 0x4 | 0x8,                                          // signed integer, packed (little endian)
	kTerminalSpeaker = 0x73706b72,                                  // 'spkr'
	kTerminalMicrophone = 0x6d696372,                               // 'micr'
	kStatusType = 0, kStreamMemory = 0x10000000,
	kSilence = 8,                                                   // samples no larger than this are silence
};
struct EngineStatus { volatile uint64_t sampleTime, hostTime, seed, reserved, writeEnd; };
static_assert(sizeof(EngineStatus) >= 0x28, "the audio server refuses a smaller engine status");
static_assert(kRingFrames % kPeriodFrames == 0, "the ring holds whole periods");
constexpr int64_t
fixed64(uint32_t hz)
{
	return int64_t(hz) << 32;
}
// Wired kernel memory a client maps: the engine status and the ring.
const IOOptionBits kShared = IOOptionBits(kIODirectionInOut) | IOOptionBits(kIOMemoryKernelUserShared);
uint32_t gUnknownLogged;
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

	uint32_t
	channels() const
	{
		return isInput ? uint32_t(kInputChannels) : uint32_t(kChannels);
	}
	bool initDevice(bool input);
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
	void publish(IORegistryEntry *entry);
	IOReturn setProperties(OSObject *properties) override;
	IOReturn apply(OSObject *properties, IORegistryEntry *client);
	static void engineMain(void *, wait_result_t);
	void run();
};

class IcelandAudioUserClient : public IOUserClient {
	OSDeclareDefaultStructors(IcelandAudioUserClient)
	typedef IOUserClient super;
	IcelandAudioDevice *device;
	bool startedIO;
public:
	bool start(IOService *provider) override;
	IOReturn clientClose() override;
	void stop(IOService *provider) override;
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments, IOExternalMethodDispatch *dispatch,
	    OSObject *target, void *reference) override;
	IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override;
	IOReturn registerNotificationPort(mach_port_t port, UInt32 type, io_user_reference_t refCon) override;
	IOReturn setProperties(OSObject *properties) override;
};

OSDefineMetaClassAndStructors(IcelandAudioDevice, IOService)
OSDefineMetaClassAndStructors(IcelandAudioUserClient, IOUserClient)

namespace {
void
setNumber(OSDictionary *d, const char *key, uint64_t value, unsigned bits = 32)
{
	if (OSNumber *n = OSNumber::withNumber(value, bits)) {
		d->setObject(key, n);
		n->release();
	}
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
}  // namespace

bool
IcelandAudioDevice::initDevice(bool input)
{
	if (!super::init(nullptr)) {
		return false;
	}
	isInput = input;
	hogOwner = -1;
	lock = IOLockAlloc();
	statusMemory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kShared, page_size, page_size);
	ring = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kShared, kRingFrames * 2 * channels(), page_size);
	if (!lock || !statusMemory || !ring) {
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
	super::free();
}

// The description the audio server caches and classifies the device by. Published on the device and copied onto each user
// client, since the server reads some keys through the service and some through the connection.
void
IcelandAudioDevice::publish(IORegistryEntry *e)
{
	// The audio server's VirtualAudio layer picks the physical-device class by the UID (piano's note): "Speaker", "Mic".
	const char *uid = isInput ? "Mic" : "Speaker";
	e->setProperty("device UID", uid);
	e->setProperty("device name", uid);
	e->setProperty("device manufacturer", "Apple Inc.");
	e->setProperty("model UID", uid);
	setNumber(e, "transport type", kTransportBuiltIn);
	setNumber(e, "clock domain", 1);        // the server warns that a built-in device in clock domain 0 is unusual
	setNumber(e, "output latency", kLatency);
	setNumber(e, "input latency", kLatency);
	setNumber(e, "output safety offset", kSafetyOffset);
	setNumber(e, "input safety offset", kSafetyOffset);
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
	if (OSArray *a = streams(channels(), isInput ? uint32_t(kTerminalMicrophone) : uint32_t(kTerminalSpeaker))) {
		e->setProperty(isInput ? "input streams" : "output streams", a);
		a->release();
	}
	if (OSArray *a = OSArray::withCapacity(1)) {
		e->setProperty("controls", a);
		a->release();
	}
	e->setProperty("iceland-audio-transport", "redwood-audio");
}

bool
IcelandAudioDevice::start(IOService *provider)
{
	if (!super::start(provider)) {
		return false;
	}
	publish(this);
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

IOReturn
IcelandAudioDevice::startIO()
{
	IOLockLock(lock);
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
		__asm__ volatile ("dmb ish" ::: "memory");
		running = true;
		setProperty("is running", kOSBooleanTrue);
		if (kernel_thread_start(engineMain, this, &engine) == KERN_SUCCESS) {
			thread_deallocate(engine);
		} else {
			running = false;
		}
		if (isInput) {
			iceland_audio_dev_in_running = running ? 1 : 0;
		} else {
			iceland_audio_dev_running = running ? 1 : 0;
		}
		iceland_audio_dev_starts = iceland_audio_dev_starts + 1;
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
		if (isInput) {
			iceland_audio_dev_in_running = 0;
			// w4-audio round 7: one line per recording with what became of its periods: the engine's, how much of the
			// source's was missing (zero-padded), what the source's clamp dropped while this reader was reading, the
			// periods its engine was late for, and the backlog the source found at the recording's first read.
			IOLog("icesnddev: MIC IO STOPPED: %llu periods (%llu ms), %llu frames delivered to the engine, %llu zero-padded, "
			    "%llu skipped by the source, %llu late periods (backlog dropped at start %llu)\n",
			    iceland_audio_dev_in_periods - micStartPeriods, (iceland_audio_dev_in_periods - micStartPeriods) * 5,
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
	for (;;) {
		IOLockLock(lock);
		const bool live = running;
		IOLockUnlock(lock);
		if (!live) {
			break;
		}
		const uint64_t deadline = startTime + absolute(done + kPeriodFrames);
		if (mach_absolute_time() > deadline + absolute(kPeriodFrames)) {
			iceland_audio_dev_late = iceland_audio_dev_late + 1;
		} else {
			clock_delay_until(deadline);
		}
		int16_t *at = buffer + uint32_t(done % kRingFrames) * channels();
		if (isInput) {
			// The microphone: the period the position just passed, from the capture source; what it cannot give is silence.
			// Round 7: the source is asked again for what is still missing (a 240-frame period against its 5760-frame
			// priming block), so a period that can be filled is; a call that gives nothing ends it.
			uint32_t captured = 0;

			while (captured < kPeriodFrames) {
				const uint32_t given = redwood_audio_capture(at + captured, kPeriodFrames - captured);
				if (!given) {
					break;
				}
				captured += given;
			}
			if (captured < kPeriodFrames) {
				bzero(at + captured, (kPeriodFrames - captured) * 2);
				iceland_audio_dev_in_padded = iceland_audio_dev_in_padded + (kPeriodFrames - captured);
			}
			iceland_audio_dev_captured = iceland_audio_dev_captured + captured;
			iceland_audio_dev_in_periods = iceland_audio_dev_in_periods + 1;
		} else {
			bool sound = false;
			for (uint32_t i = 0; i < kPeriodFrames * kChannels && !sound; i++) {
				sound = at[i] > int16_t(kSilence) || at[i] < -int16_t(kSilence);
			}
			redwood_audio_play(at, kPeriodFrames);
			bzero(at, kPeriodFrames * 2 * kChannels);
			if (sound) {
				iceland_audio_dev_sound = iceland_audio_dev_sound + 1;
			}
			iceland_audio_dev_periods = iceland_audio_dev_periods + 1;
		}
		done += kPeriodFrames;
		if (done % kRingFrames == 0) {
			EngineStatus *s = status();
			s->hostTime = startTime + absolute(done);
			__asm__ volatile ("dmb ish" ::: "memory");
			s->sampleTime = done;
			__asm__ volatile ("dmb ish" ::: "memory");
		}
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
		return false;
	}
	// iceland: the kernel's own locking of the methods and setProperties (IOUserClient.cpp asks every client to say so)
	setProperty(kIOUserClientDefaultLockingKey, kOSBooleanTrue);
	setProperty(kIOUserClientDefaultLockingSetPropertiesKey, kOSBooleanTrue);
	setProperty(kIOUserClientDefaultLockingSingleThreadExternalMethodKey, kOSBooleanTrue);
	device->publish(this);
	iceland_audio_dev_clients = iceland_audio_dev_clients + 1;
	return true;
}

IOReturn
IcelandAudioUserClient::clientClose()
{
	if (startedIO && device) {
		device->stopIO();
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
	iceland_audio_dev_clients = iceland_audio_dev_clients - 1;
	super::stop(provider);
}

IOReturn
IcelandAudioUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *a, IOExternalMethodDispatch *,
    OSObject *, void *)
{
	iceland_audio_dev_selectors = iceland_audio_dev_selectors + 1;
	switch (selector) {
	case 0: case 10: {                                      // StartIO, StartIOWithFlags
		IOReturn r = device->startIO();
		if (r == kIOReturnSuccess) {
			startedIO = true;
		}
		if (selector == 10 && a->scalarOutputCount >= 1) {
			a->scalarOutput[0] = 0;
			a->scalarOutputCount = 1;
		}
		return r;
	}
	case 1: case 11:                                        // StopIO, StopIOWithFlags
		startedIO = false;
		return device->stopIO();
	case 2:                                                 // SetControlValue: no controls are published
		if (gUnknownLogged < 16) {
			gUnknownLogged++;
			IOLog("icesnddev: SetControlValue on %s (%u scalars: %#llx %#llx, %u bytes): no control is published\n",
			    device->isInput ? "Mic" : "Speaker", a->scalarInputCount, a->scalarInputCount > 0 ? a->scalarInput[0] : 0,
			    a->scalarInputCount > 1 ? a->scalarInput[1] : 0, a->structureInputSize);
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
	iceland_audio_dev_maps = iceland_audio_dev_maps + 1;
	return kIOReturnSuccess;
}

IOReturn
IcelandAudioUserClient::setProperties(OSObject *properties)
{
	return device ? device->apply(properties, this) : kIOReturnNotReady;
}

// The audio server registers for config-change requests; this device never asks for one.
IOReturn
IcelandAudioUserClient::registerNotificationPort(mach_port_t, UInt32, io_user_reference_t)
{
	return kIOReturnSuccess;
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

	if (gDevices[0]) {
		out = gDevices[0]->startIO();
		if (out == kIOReturnSuccess) {
			int16_t *ring = static_cast<int16_t *>(gDevices[0]->ring->getBytesNoCopy());
			for (uint32_t f = 2 * kPeriodFrames; f < kRingFrames; f++) {    // 96 frames a cycle: 500 Hz, whole cycles
				ring[2 * f] = ring[2 * f + 1] = quarter[f / 12 % 8];
			}
		}
	}
	if (gDevices[1]) {
		in = gDevices[1]->startIO();
	}
	IOSleep(2000);
	if (gDevices[0] && out == kIOReturnSuccess) {
		gDevices[0]->stopIO();
	}
	if (gDevices[1] && in == kIOReturnSuccess) {
		gDevices[1]->stopIO();
	}
	IOLog("icesnddev: self-test: speaker engine %#x, 2 s: %llu periods (%llu with sound, %llu late); mic engine %#x: %llu "
	    "periods, %llu frames from the source\n", out, iceland_audio_dev_periods - periods, iceland_audio_dev_sound - sound,
	    iceland_audio_dev_late - late, in, iceland_audio_dev_in_periods - inPeriods, iceland_audio_dev_captured - captured);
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
		IOLog("icesnddev: \"Mic\" %s, 48 kHz, 1 x 16 bit, from redwood-audio's capture source (the DSP's capture service "
		    "with icemic_svc=1; none: silence)\n", micPublished ? "published as an IOAudio2Device" : "NOT published");
	}
	uint32_t test = 0;
	if (PE_parse_boot_argn("icesnddev_selftest", &test, sizeof(test)) && test == 1) {
		selfTest();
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
		    selectors == iceland_audio_dev_selectors && maps == iceland_audio_dev_maps && (!running || ++quiet < 12)) {
			continue;
		}
		quiet = 0;
		clients = iceland_audio_dev_clients;
		running = runningNow;
		selectors = iceland_audio_dev_selectors;
		maps = iceland_audio_dev_maps;
		IOLog("icesnddev: clients %u, maps %llu, selectors %llu (%llu unknown), %llu starts; speaker %s, periods %llu (%llu "
		    "with sound, %llu late); mic %s, periods %llu (%llu frames from the source)\n", clients, maps, selectors,
		    iceland_audio_dev_bad_selectors, iceland_audio_dev_starts, running & 1 ? "running" : "stopped",
		    iceland_audio_dev_periods, iceland_audio_dev_sound, iceland_audio_dev_late, running & 2 ? "running" :
		    "stopped", iceland_audio_dev_in_periods, iceland_audio_dev_captured);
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
	if (kernel_thread_start(worker, reinterpret_cast<void *>(uintptr_t(enabled)), &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		IOLog("icesnddev: no thread\n");
	}
}

#endif /* XNU_TARGET_OS_OSX */
