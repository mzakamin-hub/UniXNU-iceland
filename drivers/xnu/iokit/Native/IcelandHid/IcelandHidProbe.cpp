// SPDX-License-Identifier: BSD-2-Clause-Patent
// iceland input step 1-2: the board side of NativeIcelandHid (iokit/Native/IcelandHid): the late registration of its class,
// the IOHIDEventDriver personality, the command lines that become its reports, and what the kernel log says about it.
// macOS only.
//
// The commands are UniXNU-piano 1c11b0d's (package/PianoDwc3/HidInput.h, BSD-2-Clause-Patent; its parser's rules, re-written
// here for the two reports of IcelandHidReports.h):
//   K <mods> [<usage> ...]   the keyboard report: modifier bits (hex, bit 0 left control .. bit 7 right GUI) and up to six key
//                            usages (hex, page 7); "K 0" releases every key
//   C <usage>                the consumer report's slot 0: one usage (hex, page 0x0C, <= 0x3ff); "C 0" releases it
//   R                        release everything the commands hold
//   ?                        one status line in the kernel log (counts only)
// piano's pointer ("P ...") is not built: it counts as a bad line. Whoever has such lines hands them to iceland_hid_line()
// (the USB console's monitor: bsd/dev/hakios_iceland_usbcon.c; the self-test below); a thread of this file turns them into
// reports, as piano's hidThread does (PianoDwc3.cpp:2164-2380), so what IOHIDFamily's handleReport costs never delays the
// caller. Nothing typed is ever logged: only counts are.
//
// Nothing stays pressed: iceland_hid_port_closed() (the console's DTR going off, a bus reset) and icehid_hold ms (default
// 3000, piano's piano-usb-hid-hold) without a command each release what the commands hold.
//
// The tablet's side keys (bsd/dev/hakios_iceland_buttons.c, icebuttons=5) come in through iceland_hid_button(): volume up and
// volume down are the consumer usages 0xE9 and 0xEA in slots 1 and 2. The power key is left out unless icehid_power=1 (then
// consumer Power, 0x30, in slot 3): macOS may start sleep or the shutdown dialog on it, and UniXNU-sheng 14a0e86's record has
// macOS reading a keyboard's power usage as the power key held down.
//
// How IOHIDEventDriver gets on it is piano's (tooling/k27/kext/PianoDwc3.json "PianoUsbHIDEventDriver"): a codeless
// personality of IOHIDFamily's own class on IOHIDInterface for our vendor and product pair, probe score 3000. piano writes it
// into its collection; here it is added to the catalogue once IOHIDFamily is loaded.
//
// When: IOKitBSDInit() calls native_iceland_hid_probe() after IOBSD is published; the worker waits for launchd as the
// display's does (NativeGopDisplayProbe.cpp: the class registration and the kext load wait on libkern's load lock).
//
// Switches: icehid=1 starts it; without it nothing here runs, and the entry points return at their first test.
//   icehid_hold=MS   the auto-release time (default 3000)
//   icehid_power=1   the power key as consumer Power (default: left out, counted)
//   icehid_test=N    a self-test for a machine with no USB console (QEMU): once a client has opened the event service (or
//                    120 s after the driver attached), N rounds 60 s apart of Caps Lock on, Caps Lock off, shift+a, volume
//                    up from a command, then each side key through iceland_hid_button(), then "?"
//
// Input step 3, the touch screen as an absolute pointer: a second device of the same class (IcelandHidReports.h's
// kPointerDescriptor: UniXNU-piano dcfbe72 package/PianoTouch/TouchHid.h's tablet shape), with its own product ID and
// personality, made after the keyboard when icehid_ptr=1 or icetouch=3 is given. One more command, ours (piano's "P" is
// relative):
//   A <buttons> <x> <y>      the pointer report: buttons (hex, bit 0 left, 1 right, 2 middle), X and Y (hex, 0..7fff over the
//                            whole display)
// bsd/dev/hakios_iceland_touch.c hands the first finger in through iceland_hid_pointer(), which queues such a line; the PC can
// type one ("!A 1 4000 4000"). A held button is released as the keys are (the port closing, icehid_hold: a finger that
// stays down keeps sending).
//   icehid_ptr=1        the pointer device without the touch screen (QEMU, the PC's "A" lines)
//   icehid_ptr_test=N   its self-test: once a client has opened its event service (or after 300 s), N rounds 60 s apart of
//                       a move along a diagonal, a click at its end and a drag back, parked at a place of the round's own
//
// w3-keys, the power key as a tablet's and the brightness keys. All default off.
//   icehid_power=2      the power key is never a usage of its own; this file turns it into Apple's documented keyboard
//                       shortcuts (support.apple.com "Mac keyboard shortcuts": sleep, log out and shut down), typed on
//                       the keyboard device:
//                         a short press (released before icehid_power_long ms)  Control-Command-Q, "lock your screen"
//                         released after icehid_power_long ms (default 1200)    Control + consumer Power (0x30), "Control-
//                                                                               Power button": the restart / sleep / shut
//                                                                               down dialog
//                       A press is judged at its release, and one during which a volume key was pressed as a brightness
//                       key (below) is neither (keys-1, 15 Nov: a timer at 1.2 s typed the long press while the owner was
//                       about to press volume). Power is never sent with Command: IOHIDSystem (IOHIDFamily-2238.100.59
//                       IOHIDSystem.cpp, the NX_POWER_KEY path) restarts at once on Control-Command-Power.
//   icehid_power=3      ... and the short press is Control-Shift-Eject, "put your displays to sleep", instead
//   icehid_power=4      a tablet's key: the short press is the lock (as =2) and then the backlight off (bsd/dev/
//                       hakios_iceland_backlight.c's power off: BACKLIGHT_ENABLE 0, the level kept; needs icebl=2); the next
//                       short press while the light is still off puts it back on and types nothing (the lock screen shows).
//                       macOS's own display sleep does not reach the backlight on this display stack, so this is the
//                       kernel's. Without icebl=2 it is =2.
//   icehid_power=5      INST17R8 N-11 (17 Dec 2026), the default since (built in, pexpert/arm/pe_builtin_args.c;
//                       icehid_power=2 on a line goes back): a MacBook's key. A tap (released before icehid_power_long)
//                       with the display lit locks (Control-Command-Q, as =2) and puts the display to sleep (the backlight
//                       off, as =4: macOS's own display sleep does not reach it here); the next tap wakes it: the backlight
//                       on and the root domain's user-active request (IOPMrootDomain::requestUserActive: powerd's display
//                       wake, a DarkWake made FullWake), nothing typed. A long press is only logged (the shutdown request):
//                       no dialog, nothing typed. The brightness chord is =2's. Method: UniXNU-sheng ButtonProbe.cpp:193-196
//                       and caihong PadPowerButton.cpp:141-143 (both BSD-2-Clause-Patent: the power key's root domain
//                       requestUserActive), opp ErhaiButtons PowerKey.h (BSD-2-Clause-Patent: the press judged at its
//                       release, short = sleep or display wake, long = its own); xnu-12377's receivePowerNotification
//                       (kIOPMPowerButton) only takes a stackshot (IOPMrootDomain.cpp:8866-8887), so it is not sent.
//                       Ours: our side key (bsd/dev/hakios_iceland_buttons.c), our KTZ8869 backlight (icebl=2).
//                       P123-105 (22 Dec 2026): a tap now only darkens the screen, built in (icehid_power_lock=0, pe_builtin_args.c):
//                       Control-Command-Q is not typed, because the lock screen cannot be left on this tablet (no screen keyboard)
//                       and our nolock helper ended the session about 30 s after the next touch. icehid_power_lock=1 types it again.
//   icehid_power_dialog=1   the long press is Control-Eject (consumer 0xB8, held 300 ms) instead: keys-1 typed it three
//                       times (80 ms) and no dialog came; =2 the keyboard page's Power key (page 7, 0x66) alone.
//   icebl_keys=1        the display brightness usages (consumer 0x6F up, 0x70 down: a "C 6f" command) step the backlight
//                       (bsd/dev/hakios_iceland_backlight.c's ladder; needs icebl=2), and the report still goes to macOS.
//                       UniXNU-piano 613a209's way (docs/drivers/backlight.md §5): on this display stack macOS's own
//                       keys reach no backlight. With icehid_power>=2 also: while the power key is held, volume up and
//                       volume down are brightness up and down (macOS sees neither key, and the power press does nothing
//                       else).
// The self-test (icehid_test) then also makes the brightness steps (power + volume twice: once quickly, once after power
// was held past icehid_power_long, which must stay a modifier) and, in round 1, a long power press (the dialog, left up
// icehid_test_hold ms, default 3000, then Escape) and a short one (=4: two, the light off and on again, the hold between).
// With any of these switches it waits up to 900 s (not 120) for a client of the event service: in QEMU WindowServer opens
// the keyboard about 300 s after the driver, and keys typed before that reach nobody.
//
// Input step 4 (w4-touch), the touch screen as a digitizer. macOS 27.3 has a touch screen interface after all (the touch
// screen Macs' release): WindowServer takes a digitizer event service whose "displayUUID" names a display, and
// IOHIDEventDriver makes digitizer events of a Touch Screen collection (UniXNU ShengHidInput 1140614 runs so on 27.3).
//   icetouch_dig=1      the touch screen is the digitizer device (IcelandHidReports.h's kTouchDescriptor, product 3) and ONLY
//                       that: no pointer device and no pointer personality are made, with or without icetouch=3 / icehid_ptr
//                       (the owner's rule: a touch screen driver on means the touch mouse off). Without it, as before.
// Its properties are sheng's (NativeHidInput.cpp:446-456): Built-In, DisplayIntegrated, DigitizerCollectionDispatch (one
// digitizer collection a report, a child a finger), and displayUUID / kUSBContainerID = the string the display publishes as
// IOMFBUUID, read from the NativeLegacyDisplay service itself (waited for up to 30 s), so the two cannot differ. The
// manufacturer stays "iceland" (NativeIcelandHid.cpp). bsd/dev/hakios_iceland_touch.c hands every report's finger set in
// through iceland_hid_touch(); the frames wait in a ring of their own for the report thread, which sends one report a frame:
// the fingers down, then once each finger that left, by its identifier, tip up at its last place. Fingers still down
// icehid_hold ms after the last frame are lifted.
//   icehid_touch_test=N its self-test (QEMU has no panel; on the tablet it shows the path without a finger): once a client
//                       has opened its event service (or after icehid_touch_wait s, default 300), N rounds icehid_touch_gap s
//                       apart (default 60) of a tap, a drag of one finger and a two-finger touch, through iceland_hid_touch();
//                       icehid_touch_delay=S (0..900) waits S s more before the first round
//
// HM-15 (icetouch_mtp=1, built in; icetouch_mtp=0 on a line turns it off): beside the digitizer, a second built-in
// device that looks like an Apple built-in multitouch trackpad (IcelandHidReports.h's kMtpDescriptor, MTCompactV7
// report 0x31, packed by IcelandMtp.h, a port of UniXNU-sheng f8e027fa (zus12873), BSD-2-Clause-Patent), fed from
// the same touch frames but only for gestures with 2+ fingers: a frame with 2+ fingers outside a session starts
// one (the digitizer is sent one all-up frame, so its held fingers lift), every frame of the session goes to the
// trackpad and none to the digitizer, and the session ends on the frame with no finger down. One-finger touches
// stay on the digitizer exactly as before. No personality of ours is added: Apple's own AppleTopCaseDriverV2
// personality ("Mac MTP MT - TopCase - MTP") must match it (Built-In, transport FIFO, vendor/product 0).
//
// w4-sensors (icehid_sns=1), a fourth device: the motion sensor as the Sensor page's own shape (IcelandHidReports.h's
// kSensorDescriptor, product 4), made beside the keyboard and independent of the touch screen's two. bsd/dev/
// hakios_iceland_sensors.c already streams the hub's accelerometer at 5 Hz (kern.iceaccel_*, kern.iceorient) and
// hands each sample on through iceland_hid_sensor(): mm/s2 on the three axes, and which edge of the Pad is up (-1 while the
// hub has not decided, else 0..3). The samples wait in a ring of their own for the report thread, which sends one 12-byte
// report a sample: the axes as milli-g (mm * 1000 / 9807, clamped to 16 bits), tiltX and tiltY 0, tiltZ the edge as 0..270
// degrees. Each report stands alone; nothing is held and nothing is released.
//   icehid_sns_test=N   its self-test: once a client has opened its event service (or after icehid_sns_wait s, default 300),
//                       N rounds 60 s apart of two made-up samples through iceland_hid_sensor()
// Lines start with "icehid: ".
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOCatalogue.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <IOKit/IOMessage.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>
#include "IcelandHidReports.h"
#include "IcelandMtp.h"
/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics */
extern "C" uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)

#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX

extern kmod_info_t g_kernel_kmod_info;
extern "C" void native_iceland_hid_static_init(void) __asm__("__GLOBAL__sub_I_NativeIcelandHid.cpp");
extern "C" IOService *native_iceland_hid_allocate(void);
extern "C" int PE_iceland_laned(char id);       /* laneD's umbrella word (pexpert/arm/pe_builtin_args.c) */
extern "C" IOService *native_iceland_hid_allocate_pointer(void);
extern "C" bool native_iceland_hid_is_pointer(IOService *device);
extern "C" IOService *native_iceland_hid_allocate_touch(void);
extern "C" bool native_iceland_hid_is_touch(IOService *device);
extern "C" IOService *native_iceland_hid_allocate_sensor(void);
extern "C" bool native_iceland_hid_is_sensor(IOService *device);
extern "C" IOService *native_iceland_hid_allocate_pen(void);
extern "C" bool native_iceland_hid_is_pen(IOService *device);
extern "C" IOService *native_iceland_hid_allocate_mtp(void);
extern "C" bool native_iceland_hid_is_mtp(IOService *device);
extern "C" IOReturn native_iceland_hid_send(IOService *device, const uint8_t *bytes, uint32_t length);
extern "C" void iceland_pogo_probe(void);
extern "C" void native_wait_for_launchd(const char *who);   // NativeGopDisplayProbe.cpp
extern "C" void proc_selfname(char *, int);
extern "C" {
void native_iceland_hid_probe(void);
void native_iceland_hid_led_observed(uint32_t leds, uint32_t bytes);
void iceland_hid_line(const char *line);
void iceland_hid_port_closed(void);
void iceland_hid_button(uint32_t button, int pressed);
void iceland_hid_pointer(uint32_t buttons, uint32_t x, uint32_t y);
void iceland_hid_touch(uint32_t mask, const uint16_t *xs, const uint16_t *ys);
void iceland_hid_sensor(int ax_mm, int ay_mm, int az_mm, int orient);
void iceland_hid_pen(uint32_t flags, uint32_t x, uint32_t y, uint32_t pressure, int32_t tilt_x, int32_t tilt_y);
int hakios_iceland_backlight_step(int steps);   // bsd/dev/hakios_iceland_backlight.c: the level set, or -errno
int hakios_iceland_backlight_power(int on);     // ... off (the level kept) / on again: 0, or ENODEV without icebl=2
uint32_t hakios_iceland_backlight_level(void);  // ... the level now (0: off, or no icebl=2)
}

namespace {
using namespace icelandhid;

enum { kLineBytes = 48, kRingLines = 128 };
// sys/redwood_input.h's REDWOOD_BUTTON_LOCK / _VOLUME_UP / _VOLUME_DOWN (that header is not seen from iokit/)
enum { kButtonPower = 1, kButtonVolumeUp = 2, kButtonVolumeDown = 3 };
constexpr uint16_t kUsagePower = 0x30, kUsageVolumeUp = 0xe9, kUsageVolumeDown = 0xea;
// w3-keys: the shortcuts' keys (HID Usage Tables: page 7 Q 0x14, Power 0x66, left Control / Shift / GUI modifier bits 0 / 1 / 3;
// page 0x0C Eject 0xB8, Display Brightness Increment 0x6F, Decrement 0x70)
constexpr uint16_t kUsageEject = 0xb8, kUsageBrightnessUp = 0x6f, kUsageBrightnessDown = 0x70;
constexpr uint8_t kKeyQ = 0x14, kKeyPower = 0x66, kModControl = 0x01, kModShift = 0x02, kModCommand = 0x08;
constexpr uint32_t kPowerBit = 1u << kButtonPower, kVolumeBits = 1u << kButtonVolumeUp | 1u << kButtonVolumeDown;

struct Counts {
	uint32_t commands, keyboard, consumer, releases, autoReleases, bad, dropped, sendErrors;
	uint32_t buttonEvents, buttonReports, powerMasked, leds, lastLeds;
	uint32_t pointer, pointerErrors, pointerCommands;
	uint32_t powerShort, powerLong, powerChordKeys, brightnessSteps, brightnessRefused, powerDark, powerLight;
	uint32_t touchFrames, touchReports, touchErrors, touchLifts, touchAutoLifts, touchOverrun;
	uint32_t sensorSamples, sensorReports, sensorErrors, sensorOverrun;
	uint32_t penFrames, penReports, penErrors, penOverrun, penLifts, penTips;
};

// One report's finger set, as hakios_iceland_touch.c hands it in: bit n of mask = slot n is down, at x[n], y[n] (0..0x7fff)
struct TouchFrame {
	uint16_t mask;
	uint16_t x[kTouchFingers], y[kTouchFingers];
};
enum { kTouchRing = 64 };

// One accelerometer sample, as hakios_iceland_sensors.c hands it in: mm/s2 on the three axes, and which edge of the Pad is
// up (kern.iceorient: -1 not known yet, 0..3)
struct SensorFrame {
	int32_t ax, ay, az;
	int32_t orient;
};
enum { kSensorRing = 8 };

// S18-PEN: one pen sample, as bsd/dev/hakios_iceland_touch.c hands it in (flags: kPenTip / kPenBarrel / kPenInRange / kPenBarrel2;
// x, y in 0..0x7fff over the display; pressure 0..16384; tilts in degrees). flags 0 = the pen left.
struct PenFrame {
	uint16_t x, y, pressure;
	uint8_t flags;
	int8_t tx, ty;
};
enum { kPenRing = 64 };

IOLock *gLock;                             // the ring, the wanted states and the sleep of the thread
char(*gRing)[kLineBytes];
uint32_t gHead, gTail;
bool gReleaseWanted;
uint32_t gButtons;                         // bit n: button n is down (as the button driver last said)
volatile bool gOpen;                       // set last: the entry points take lines from here on
volatile int gStage;                       // 0 not run ... 10 started; negative: the step that failed
IOService *gDevice;
Counts gC;
uint32_t gHoldMs = 3000, gPower, gTest;
uint32_t gPowerLongMs = 1200, gPowerDialog, gBlKeys, gTestHoldMs = 3000;   // w3-keys
uint32_t gPowerLock = 1;                   // P123-105, icehid_power=5: 1 = a tap also types Control-Command-Q, 0 = it only darkens
bool gDarkened;                            // icehid_power=4: the power key put the backlight out (the report thread's)
volatile bool gDriverSeen;
IONotifier *gPublished;
IOService *gPointer;                       // the pointer device, once started (read with __atomic_load_n)
uint32_t gPtr, gPtrTest;
volatile bool gPtrDriverSeen;
// input step 4: the digitizer device (icetouch_dig=1), its frames (under gLock) and its self-test
IOService *gTouch;                         // once started (read with __atomic_load_n)
TouchFrame *gTouchRing;
uint32_t gTouchHead, gTouchTail;
uint32_t gDig, gTouchTest, gTouchWait = 300;
// w4-perf: the self-test's own timing -- icehid_touch_delay=S waits S s (0..900) after the driver / client wait and before
// the first round, icehid_touch_gap=S spaces the rounds S s apart (5..600, default 60)
uint32_t gTouchDelay, gTouchGap = 60;
volatile bool gTouchDriverSeen;
char gTouchDisplay[40];                    // the display's UUID the device was given; empty: none found
// UP-touchpair, icetouch_pair=1 (default 0, not built in): the digitizer (and stylus) follow the display by a publish
// notification plus a property-change interest instead of the bounded 30 s wait + 50-try poll, so a late display still pairs
uint32_t gPair;
uint32_t gPairClaim, gPairReady;           // the first thread to read a UUID claims it; ready once gTouchDisplay is written
uint32_t gPairHow;                         // 1 display already there at probe, 2 publish notification, 3 property change
uint32_t gPairPublishes, gPairChanges, gPairEmpty;   // counters
uint64_t gPairProbeMs, gPairMs;
IONotifier *gPairPublish, *gPairInterest;
thread_call_t gPairWatchdog;
// w4-sensors: the motion sensor (icehid_sns=1), its samples (under gLock) and its self-test
IOService *gSensor;                        // once started (read with __atomic_load_n)
SensorFrame *gSensorRing;
uint32_t gSensorHead, gSensorTail;
uint32_t gSns, gSensorTest, gSensorWait = 300;
volatile bool gSensorDriverSeen;
// S18-PEN: the stylus device (icepen=1 with icetouch_dig=1), its samples (under gLock) and its self-test
IOService *gPen;                           // once started (read with __atomic_load_n)
PenFrame *gPenRing;
uint32_t gPenHead, gPenTail;
uint32_t gPenOn, gPenTest, gPenWait = 300;
volatile bool gPenDriverSeen;
// HM-15: the trackpad device (icetouch_mtp=1), beside the digitizer; its packer's state and the session's counters
// (all the report thread's, gMtpSession included: one thread feeds it, no locks)
IOService *gMtp;
uint32_t gMtpOn;
icelandmtp::State gMtpState;
bool gMtpSession;
uint32_t mtpFrames, mtpReports, mtpErrors, mtpSessions;

uint64_t
nowMs(void)
{
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000000;
}

// ---- the command lines (piano's HidInput.h rules) ---------------------------------------------------------------------------
bool space(char c) { return c == ' ' || c == '\t'; }
const char *skip(const char *s) { while (space(*s)) { ++s; } return s; }

// One hex field; false when s holds none or it is too long.
bool
hex(const char *&s, uint32_t *out)
{
	s = skip(s);
	uint32_t v = 0;
	unsigned digits = 0;
	for (;; ++s) {
		const char c = *s;
		unsigned d;
		if (c >= '0' && c <= '9') {
			d = unsigned(c - '0');
		} else if (c >= 'a' && c <= 'f') {
			d = unsigned(c - 'a' + 10);
		} else if (c >= 'A' && c <= 'F') {
			d = unsigned(c - 'A' + 10);
		} else {
			break;
		}
		if (++digits > 8) {
			return false;
		}
		v = v << 4 | d;
	}
	if (!digits || (*s && !space(*s))) {
		return false;
	}
	*out = v;
	return true;
}

enum class Op : uint8_t { bad, keyboard, consumer, release, status, pointer };

struct Command {
	Op op = Op::bad;
	uint8_t keyboard[kKeyboardReportBytes] = {kReportKeyboard};
	uint16_t usage = 0;
	bool down = false;
	uint8_t buttons = 0;               // the pointer's
	uint16_t x = 0, y = 0;
};

Command
parse(const char *line)
{
	Command c;
	const char *s = skip(line);
	const char verb = *s;
	if (verb) {
		++s;
	}
	if (verb && *s && !space(*s)) {
		return c;
	}
	switch (verb) {
	case 'K': {
		uint32_t mods = 0;
		if (!hex(s, &mods) || mods > 0xff) {
			return c;
		}
		c.keyboard[1] = uint8_t(mods);
		unsigned keys = 0;
		while (*skip(s)) {
			uint32_t usage = 0;
			if (keys == 6 || !hex(s, &usage) || usage > 0xff) {
				return c;
			}
			c.keyboard[3 + keys++] = uint8_t(usage);
		}
		c.op = Op::keyboard;
		c.down = mods || keys;
		return c;
	}
	case 'C': {
		uint32_t usage = 0;
		if (!hex(s, &usage) || usage > 0x3ff || *skip(s)) {
			return c;
		}
		c.usage = uint16_t(usage);
		c.op = Op::consumer;
		c.down = usage != 0;
		return c;
	}
	case 'A': {
		uint32_t buttons = 0, x = 0, y = 0;
		if (!hex(s, &buttons) || buttons > 7 || !hex(s, &x) || x > kPointerMax || !hex(s, &y) || y > kPointerMax || *skip(s)) {
			return c;
		}
		c.buttons = uint8_t(buttons);
		c.x = uint16_t(x);
		c.y = uint16_t(y);
		c.op = Op::pointer;
		c.down = buttons != 0;
		return c;
	}
	case 'R':
	case '?':
		if (!*skip(s)) {
			c.op = verb == 'R' ? Op::release : Op::status;
		}
		return c;
	default:
		return c;
	}
}

// ---- the registry below the device: who is on it -----------------------------------------------------------------------------
// Counts the user clients below the device (the event service's and the device's own); with say, one line an entry.
unsigned
describe(IORegistryEntry *entry, unsigned depth, bool say, unsigned *lines)
{
	unsigned clients = 0;
	if (depth > 4) {
		return 0;
	}
	const bool client = entry->metaCast("IOUserClient") != nullptr;
	if (client) {
		clients++;
	}
	if (say && *lines < 16) {
		OSObject *creator = client ? entry->copyProperty(kIOUserClientCreatorKey) : nullptr;
		OSString *text = OSDynamicCast(OSString, creator);
		IOLog("icehid: tree: %u %s%s%s\n", depth, entry->getMetaClass()->getClassName(), text ? ", " : "",
		    text ? text->getCStringNoCopy() : "");
		OSSafeReleaseNULL(creator);
		++*lines;
	}
	if (OSIterator *it = entry->getChildIterator(gIOServicePlane)) {
		while (OSObject *child = it->getNextObject()) {
			if (IORegistryEntry *next = OSDynamicCast(IORegistryEntry, child)) {
				clients += describe(next, depth + 1, say, lines);
			}
		}
		it->release();
	}
	return clients;
}

unsigned
clients(bool say)
{
	unsigned lines = 0;
	return gDevice ? describe(gDevice, 0, say, &lines) : 0;
}

unsigned
pointerClients(bool say)
{
	unsigned lines = 0;
	IOService *pointer = __atomic_load_n(&gPointer, __ATOMIC_ACQUIRE);
	return pointer ? describe(pointer, 0, say, &lines) : 0;
}

void
pointerStatus(void)
{
	IOLog("icehid: pointer: reports=%u errors=%u driver=%u clients=%u\n", gC.pointer, gC.pointerErrors, gPtrDriverSeen ? 1 : 0,
	    pointerClients(false));
}

unsigned
touchClients(bool say)
{
	unsigned lines = 0;
	IOService *touch = __atomic_load_n(&gTouch, __ATOMIC_ACQUIRE);
	return touch ? describe(touch, 0, say, &lines) : 0;
}

void
touchStatus(void)
{
	IOLog("icehid: touch: frames=%u reports=%u errors=%u lifts=%u auto-lifts=%u overrun=%u driver=%u clients=%u display=%s\n",
	    gC.touchFrames, gC.touchReports, gC.touchErrors, gC.touchLifts, gC.touchAutoLifts, gC.touchOverrun,
	    gTouchDriverSeen ? 1 : 0, touchClients(false), gTouchDisplay[0] ? gTouchDisplay : "none");
	if (__atomic_load_n(&gMtp, __ATOMIC_ACQUIRE)) {	// HM-15: the trackpad beside the digitizer, one counts line
		IOLog("icehid: mtp: frames=%u reports=%u errors=%u sessions=%u session=%u\n", mtpFrames, mtpReports, mtpErrors,
		    mtpSessions, gMtpSession ? 1 : 0);
	}
}

unsigned
sensorClients(bool say)
{
	unsigned lines = 0;
	IOService *sensor = __atomic_load_n(&gSensor, __ATOMIC_ACQUIRE);
	return sensor ? describe(sensor, 0, say, &lines) : 0;
}

void
sensorStatus(void)
{
	IOLog("icehid: sensor: samples=%u reports=%u errors=%u overrun=%u driver=%u clients=%u\n", gC.sensorSamples,
	    gC.sensorReports, gC.sensorErrors, gC.sensorOverrun, gSensorDriverSeen ? 1 : 0, sensorClients(false));
}

unsigned
penClients(bool say)
{
	unsigned lines = 0;
	IOService *pen = __atomic_load_n(&gPen, __ATOMIC_ACQUIRE);
	return pen ? describe(pen, 0, say, &lines) : 0;
}

void
penStatus(void)
{
	IOLog("icehid: pen: samples=%u reports=%u tips=%u lifts=%u errors=%u overrun=%u driver=%u clients=%u\n", gC.penFrames,
	    gC.penReports, gC.penTips, gC.penLifts, gC.penErrors, gC.penOverrun, gPenDriverSeen ? 1 : 0, penClients(false));
}

void
status(const char *why)
{
	IOLog("icehid: %s: commands=%u (keyboard %u, consumer %u) bad=%u dropped=%u send-errors=%u releases=%u auto-releases=%u "
	    "button-events=%u (reports %u, power left out %u) led-reports=%u (last %02x) driver=%u clients=%u\n", why, gC.commands,
	    gC.keyboard, gC.consumer, gC.bad, gC.dropped, gC.sendErrors, gC.releases, gC.autoReleases, gC.buttonEvents,
	    gC.buttonReports, gC.powerMasked, gC.leds, gC.lastLeds, gDriverSeen ? 1 : 0, clients(false));
	if (gPower >= 2 || gBlKeys) {
		IOLog("icehid: %s: power key: %u short (light off %u, on %u), %u long, %u as the brightness shift; brightness steps %u "
		    "(refused %u)\n", why, gC.powerShort, gC.powerDark, gC.powerLight, gC.powerLong, gC.powerChordKeys, gC.brightnessSteps,
		    gC.brightnessRefused);
	}
}

// ---- the reports ------------------------------------------------------------------------------------------------------------
bool
send(const uint8_t *bytes, unsigned length)
{
	const IOReturn result = native_iceland_hid_send(gDevice, bytes, length);
	if (result != kIOReturnSuccess && ++gC.sendErrors <= 5) {
		IOLog("icehid: handleReport %#x (report %u)\n", result, bytes[0]);
	}
	return result == kIOReturnSuccess;
}

void
consumerReport(uint16_t pc, uint32_t buttons)
{
	uint16_t slots[kConsumerSlots] = {pc, 0, 0, 0};
	if (buttons & 1u << kButtonVolumeUp) {
		slots[1] = kUsageVolumeUp;
	}
	if (buttons & 1u << kButtonVolumeDown) {
		slots[2] = kUsageVolumeDown;
	}
	if (gPower == 1 && (buttons & 1u << kButtonPower)) {
		slots[3] = kUsagePower;
	}
	uint8_t report[kConsumerReportBytes] = {kReportConsumer};
	for (unsigned i = 0; i < kConsumerSlots; i++) {
		report[1 + 2 * i] = uint8_t(slots[i]);
		report[2 + 2 * i] = uint8_t(slots[i] >> 8);
	}
	send(report, sizeof(report));
}

// ---- w3-keys: the power key's shortcuts and the brightness steps ------------------------------------------------------------
// One shortcut, typed as a person does: the modifiers, then the key (page 7) and / or the consumer usage (slot 0), both
// released, then the modifiers. pc and shown are what the consumer report holds besides (put back after).
void
chord(uint8_t mods, uint8_t key, uint16_t consumer, uint16_t pc, uint32_t shown, uint32_t holdMs = 80)
{
	uint8_t report[kKeyboardReportBytes] = {kReportKeyboard, mods};
	if (mods) {
		send(report, sizeof(report));
		IOSleep(30);
	}
	if (key) {
		report[3] = key;
		send(report, sizeof(report));
	}
	if (consumer) {
		consumerReport(consumer, shown);
	}
	IOSleep(holdMs);
	if (consumer) {
		consumerReport(pc, shown);
	}
	if (key) {
		report[3] = 0;
		send(report, sizeof(report));
	}
	if (mods) {
		IOSleep(30);
		report[1] = 0;
		send(report, sizeof(report));
	}
}

// INST17R8 N-11, icehid_power=5: a tap sleeps the lit display (the lock, the backlight off) or wakes the dark one (the backlight
// on, the root domain's user-active request: powerd's display wake, sheng / caihong's way); nothing typed on the wake
void
powerTap(uint64_t heldMs, uint16_t pc, uint32_t shown)
{
	if (gDarkened && hakios_iceland_backlight_level() == 0) {
		const int error = hakios_iceland_backlight_power(1);
		IOPMrootDomain *root = IOService::getPMRootDomain();
		gDarkened = false;
		gC.powerLight++;
		if (root && gDevice) {
			root->requestUserActive(gDevice, "icehid power key");
		}
		if (gC.powerShort <= 20) {
			IOLog("icehid: power key: tap %u (%llu ms): display wake: the backlight on (%d), root domain user active (%s)\n",
			    gC.powerShort, heldMs, error, root ? "asked" : "no root domain");
		}
		return;
	}
	if (gPowerLock) {
		chord(kModControl | kModCommand, kKeyQ, 0, pc, shown);
	}
	const int dark = hakios_iceland_backlight_power(0);
	if (dark == 0) {
		gDarkened = true;
		gC.powerDark++;
	}
	if (gC.powerShort <= 20) {
		IOLog("icehid: power key: tap %u (%llu ms): display sleep: %s, %s\n", gC.powerShort, heldMs,
		    gPowerLock ? "Control-Command-Q typed" : "nothing typed (icehid_power_lock=0)",
		    dark == 0 ? "the backlight off" : "the backlight NOT switched off (no icebl=2?)");
	}
}

void
powerShort(uint64_t heldMs, uint16_t pc, uint32_t shown)
{
	gC.powerShort++;
	if (gPower == 5) {
		powerTap(heldMs, pc, shown);
		return;
	}
	if (gPower == 4 && gDarkened && hakios_iceland_backlight_level() == 0) {
		// the light this key put out comes back (a brightness step that lit it meanwhile ends this: the next press locks)
		const int error = hakios_iceland_backlight_power(1);
		gDarkened = false;
		gC.powerLight++;
		if (gC.powerShort <= 20) {
			IOLog("icehid: power key: short press %u (%llu ms): the backlight on again (%d), nothing typed\n", gC.powerShort,
			    heldMs, error);
		}
		return;
	}
	if (gPower == 3) {
		chord(kModControl | kModShift, 0, kUsageEject, pc, shown);
	} else {
		chord(kModControl | kModCommand, kKeyQ, 0, pc, shown);
	}
	int dark = -1;                                  // =4: the light off after the lock (0, or the backlight's error)
	if (gPower == 4) {
		dark = hakios_iceland_backlight_power(0);
		if (dark == 0) {
			gDarkened = true;
			gC.powerDark++;
		}
	}
	if (gC.powerShort <= 20) {
		IOLog("icehid: power key: short press %u (%llu ms): %s typed%s\n", gC.powerShort, heldMs,
		    gPower == 3 ? "Control-Shift-Eject (displays to sleep)" : "Control-Command-Q (lock the screen)",
		    dark == 0 ? ", then the backlight off" : dark > 0 ? ", the backlight NOT switched off (no icebl=2?)" : "");
	}
}

void
powerLong(uint64_t heldMs, uint16_t pc, uint32_t shown)
{
	gC.powerLong++;
	if (gPower == 5) {                              // INST17R8 N-11: the shutdown request is only logged
		if (gC.powerLong <= 20) {
			IOLog("icehid: power key: long press %u (held %llu ms): shutdown requested: logged only (icehid_power=5: no "
			    "dialog, nothing typed)\n", gC.powerLong, heldMs);
		}
		return;
	}
	const char *what = "Control + consumer Power";
	if (gPowerDialog == 1) {
		chord(kModControl, 0, kUsageEject, pc, shown, 300);
		what = "Control-Eject (held 300 ms)";
	} else if (gPowerDialog == 2) {
		chord(0, kKeyPower, 0, pc, shown);
		what = "the keyboard page's Power key";
	} else {
		chord(kModControl, 0, kUsagePower, pc, shown);  // never with Command: Control-Command-Power is IOHIDSystem's restart
	}
	if (gC.powerLong <= 20) {
		IOLog("icehid: power key: long press %u (held %llu ms): %s typed (the restart / sleep / shut down dialog)\n", gC.powerLong,
		    heldMs, what);
	}
}

void
brightness(int steps, const char *from)
{
	const int level = hakios_iceland_backlight_step(steps);
	if (level < 0) {
		if (++gC.brightnessRefused <= 3) {
			IOLog("icehid: brightness %+d from %s: the backlight refused (%d; icebl=2 not given, or no IC)\n", steps, from, -level);
		}
	} else {
		gC.brightnessSteps++;
	}
}

// The pointer's report (no report ID): buttons, X, Y, wheel 0, AC Pan 0. False when there is no pointer device.
bool
pointerReport(uint8_t buttons, uint16_t x, uint16_t y)
{
	IOService *pointer = __atomic_load_n(&gPointer, __ATOMIC_ACQUIRE);
	if (!pointer) {
		return false;
	}
	const uint8_t report[kPointerReportBytes] = {buttons, uint8_t(x), uint8_t(x >> 8), uint8_t(y), uint8_t(y >> 8), 0, 0};
	const IOReturn result = native_iceland_hid_send(pointer, report, sizeof(report));
	gC.pointer++;
	if (result != kIOReturnSuccess && ++gC.pointerErrors <= 5) {
		IOLog("icehid: pointer handleReport %#x\n", result);
	}
	return true;
}

// The digitizer's report for one frame (no report ID): the fingers down (tip + valid), then each finger of the frame before
// that is gone, once, by its identifier (slot + 1): valid, tip up, at its last place; then the count of both. held is the
// report thread's record of who is down, and where.
void
touchReport(const TouchFrame &frame, TouchFrame *held)
{
	IOService *touch = __atomic_load_n(&gTouch, __ATOMIC_ACQUIRE);
	if (!touch) {
		return;
	}
	uint8_t report[kTouchReportBytes] = {};
	unsigned n = 0;
	const auto put = [&](uint8_t bits, unsigned slot, uint16_t x, uint16_t y) {
		    uint8_t *f = report + n++ *kTouchFingerBytes;
		    f[0] = bits;
		    f[1] = uint8_t(slot + 1);
		    f[2] = uint8_t(x);
		    f[3] = uint8_t(x >> 8);
		    f[4] = uint8_t(y);
		    f[5] = uint8_t(y >> 8);
	    };
	for (unsigned slot = 0; slot < kTouchFingers; slot++) {
		if (frame.mask & 1u << slot) {
			held->x[slot] = frame.x[slot] > kTouchMax ? uint16_t(kTouchMax) : frame.x[slot];
			held->y[slot] = frame.y[slot] > kTouchMax ? uint16_t(kTouchMax) : frame.y[slot];
			put(3, slot, held->x[slot], held->y[slot]);
		}
	}
	const unsigned down = n;
	for (unsigned slot = 0; slot < kTouchFingers; slot++) {
		if ((held->mask & ~frame.mask) & 1u << slot) {
			put(2, slot, held->x[slot], held->y[slot]);
			gC.touchLifts++;
		}
	}
	held->mask = frame.mask;
	if (!n) {
		return;
	}
	report[kTouchFingers * kTouchFingerBytes] = uint8_t(n);
	const IOReturn result = native_iceland_hid_send(touch, report, sizeof(report));
	gC.touchReports++;
	if (result != kIOReturnSuccess && ++gC.touchErrors <= 5) {
		IOLog("icehid: touch handleReport %#x\n", result);
	}
	if (gC.touchReports <= 6 || (n != down && gC.touchLifts <= 12)) {      // the first reports, and the first lifts
		IOLog("icehid: touch report %u: %u down, %u lifted; first entry id %u at %#x, %#x (%#x)\n", gC.touchReports, down, n - down,
		    report[1], report[2] | report[3] << 8, report[4] | report[5] << 8, result);
	}
}

// HM-15: one touch frame to the trackpad, when a 2+ finger gesture owns it. True when the frame went to the
// trackpad (the caller then sends nothing to the digitizer), false outside a session with under 2 fingers (the
// caller sends it to the digitizer as before). The report thread is the only caller, so gMtpSession and the
// packer's state need no lock; held is the digitizer's record, lifted with one all-up frame as a session starts.
bool
mtpFeed(const TouchFrame &frame, TouchFrame *held)
{
	IOService *mtp = __atomic_load_n(&gMtp, __ATOMIC_ACQUIRE);
	if (!mtp) {
		return false;
	}
	const unsigned fingers = (unsigned)__builtin_popcount(frame.mask);
	if (!gMtpSession) {
		if (fingers < 2) {
			return false;
		}
		gMtpSession = true;
		mtpSessions++;
		if (mtpSessions <= 3) {
			IOLog("icehid: mtp session %u started: %u fingers\n", mtpSessions, fingers);
		}
		const TouchFrame none = {};
		touchReport(none, held);	// the digitizer's held fingers lift; from here it gets no frame of this gesture
	}
	mtpFrames++;
	uint8_t out[2][icelandmtp::kReportMax];
	uint32_t len[2] = {};
	const unsigned reports = icelandmtp::frame(gMtpState, frame.mask, frame.x, frame.y, (uint32_t)nowMs(), out, len);
	for (unsigned i = 0; i < reports; i++) {
		const IOReturn result = native_iceland_hid_send(mtp, out[i], len[i]);
		mtpReports++;
		if (result != kIOReturnSuccess && ++mtpErrors <= 5) {
			IOLog("icehid: mtp handleReport %#x\n", result);
		}
		if (mtpReports <= 6) {	// the first reports: what the trackpad is given
			IOLog("icehid: mtp report %u: %u bytes, %u fingers\n", mtpReports, len[i], fingers);
		}
	}
	if (!frame.mask) {
		gMtpSession = false;	// after this frame's liftoff reports (and its empty frame) were sent
	}
	return true;
}

// The motion sensor's report for one sample (no report ID): the three axes in milli-g (the sample is mm/s2, the gsensor's,
// 1 g = 9807), then the tilt: the edge that is up as tiltZ, in quarter turns of 90 degrees; tiltX and tiltY stay 0 (the hub
// reports no tilt of its own, only which edge is up, which is what Orientation: Device Orientation carries here).
void
sensorReport(const SensorFrame &sample)
{
	IOService *sensor = __atomic_load_n(&gSensor, __ATOMIC_ACQUIRE);
	if (!sensor) {
		return;
	}
	const auto milliG = [](int32_t mm) {
		    const int64_t value = (int64_t)mm * 1000 / 9807;
		    return int16_t(value < -32768 ? -32768 : value > 32767 ? 32767 : value);
	    };
	const int32_t orient = sample.orient < 0 ? 0 : sample.orient > 3 ? 3 : sample.orient;   // -1: the hub has not decided yet
	const SensorReport report = {milliG(sample.ax), milliG(sample.ay), milliG(sample.az), 0, 0, int16_t(orient * 90)};
	const IOReturn result = native_iceland_hid_send(sensor, (const uint8_t *)&report, sizeof(report));
	gC.sensorReports++;
	if (result != kIOReturnSuccess && ++gC.sensorErrors <= 5) {
		IOLog("icehid: sensor handleReport %#x\n", result);
	}
	if (gC.sensorReports <= 6) {                                  // the first reports: what the device is given
		IOLog("icehid: sensor report %u: %d, %d, %d milli-g, tilt %d (orient %d) (%#x)\n", gC.sensorReports, report.ax,
		    report.ay, report.az, report.tiltZ, sample.orient, result);
	}
}

// The stylus's report for one sample (no report ID, 9 bytes: IcelandHidReports.h). held is the report thread's record of
// whether the pen is in range and the last place it was; a sample with no flags is the pen leaving: one report, in range off,
// at the last place, pressure 0 (sent once).
void
penReport(const PenFrame &frame, PenFrame *held)
{
	IOService *pen = __atomic_load_n(&gPen, __ATOMIC_ACQUIRE);
	if (!pen) {
		return;
	}
	PenFrame f = frame;
	if (!(f.flags & kPenInRange)) {
		if (!(held->flags & kPenInRange)) {
			return;                                                     // already out: nothing to say
		}
		f = *held;
		f.flags = 0;
		f.pressure = 0;
		f.tx = f.ty = 0;
		gC.penLifts++;
	} else {
		f.x = f.x > kPenMax ? uint16_t(kPenMax) : f.x;
		f.y = f.y > kPenMax ? uint16_t(kPenMax) : f.y;
		f.pressure = f.pressure > kPenPressureMax ? uint16_t(kPenPressureMax) : f.pressure;
		f.flags &= uint8_t(kPenTip | kPenBarrel | kPenInRange | kPenBarrel2);
		if ((f.flags & kPenTip) && !(held->flags & kPenTip)) {
			gC.penTips++;
		}
	}
	const uint8_t report[kPenReportBytes] = {f.flags, uint8_t(f.x), uint8_t(f.x >> 8), uint8_t(f.y), uint8_t(f.y >> 8),
	    uint8_t(f.pressure), uint8_t(f.pressure >> 8), uint8_t(f.tx), uint8_t(f.ty)};
	*held = f;
	const IOReturn result = native_iceland_hid_send(pen, report, sizeof(report));
	gC.penReports++;
	if (result != kIOReturnSuccess && ++gC.penErrors <= 5) {
		IOLog("icehid: pen handleReport %#x\n", result);
	}
	if (gC.penReports <= 6 || (!f.flags && gC.penLifts <= 6)) {          // the first reports, and the first lifts
		IOLog("icehid: pen report %u: flags %#x at %#x, %#x, pressure %u, tilt %d, %d (%#x)\n", gC.penReports, f.flags, f.x, f.y,
		    f.pressure, f.tx, f.ty, result);
	}
}

void
hidThread(void *, wait_result_t)
{
	const uint8_t idle[kKeyboardReportBytes] = {kReportKeyboard};
	bool keys = false;                 // the commands hold a key or a modifier
	uint16_t pc = 0;                   // the commands' consumer usage
	uint8_t pb = 0;                    // the pointer's buttons held, and where
	uint16_t px = 0, py = 0;
	TouchFrame held = {};              // the digitizer's fingers down, and where
	PenFrame penHeld = {};             // the stylus: in range or not, and where
	uint64_t penLast = 0;
	uint64_t touchLast = 0;
	uint32_t buttonsSent = 0, reportedCommands = 0;
	// w3-keys: the side keys as the button driver has them (buttonsSent is what the consumer report shows of them), the
	// volume keys hidden from macOS until released (pressed as brightness keys), and the power press under way
	uint32_t buttonsRaw = 0, hidden = 0;
	bool powerDown = false, powerUsed = false;
	uint64_t powerAt = 0;
	uint64_t last = nowMs(), reported = 0;
	for (;;) {
		char line[kLineBytes];
		bool have = false;
		IOLockLock(gLock);
		if (gHead == gTail && !gReleaseWanted && gButtons == buttonsRaw && gTouchHead == gTouchTail && gSensorHead == gSensorTail && gPenHead == gPenTail) {
			// 100 ms only while a command holds something (the auto-release); else a line, a key or a closed port wakes us
			const uint32_t waitMs = keys || pc || pb || held.mask || gMtpSession || (penHeld.flags & kPenInRange) ? 100 :
			    gC.commands - gC.pointerCommands != reportedCommands ? 1000 : 60000;
			AbsoluteTime deadline;
			clock_interval_to_deadline(waitMs, kMillisecondScale, &deadline);
			IOLockSleepDeadline(gLock, &gRing, deadline, THREAD_UNINT);
		}
		if (gHead != gTail) {
			memcpy(line, gRing[gTail % kRingLines], kLineBytes);
			gTail++;
			have = true;
		}
		TouchFrame frame = {};
		bool haveFrame = false;
		if (gTouchHead != gTouchTail) {
			frame = gTouchRing[gTouchTail % kTouchRing];
			gTouchTail++;
			haveFrame = true;
		}
		SensorFrame sample = {};
		bool haveSample = false;
		if (gSensorHead != gSensorTail) {
			sample = gSensorRing[gSensorTail % kSensorRing];
			gSensorTail++;
			haveSample = true;
		}
		PenFrame penFrame = {};
		bool havePen = false;
		if (gPenHead != gPenTail) {
			penFrame = gPenRing[gPenTail % kPenRing];
			gPenTail++;
			havePen = true;
		}
		const bool release = gReleaseWanted;
		gReleaseWanted = false;
		const uint32_t buttons = gButtons;
		IOLockUnlock(gLock);
		if (release) {
			if (keys || pc) {
				send(idle, sizeof(idle));
				consumerReport(0, buttonsSent);
				gC.releases++;
			}
			if (pb) {
				pointerReport(0, px, py);
				gC.releases++;
			}
			keys = false;
			pc = 0;
			pb = 0;
			status("port closed");
		}
		if (haveFrame) {
			if (!mtpFeed(frame, &held)) {	// HM-15: outside a trackpad session the digitizer gets the frame, as before
				touchReport(frame, &held);
			}
			touchLast = nowMs();
		} else if (held.mask && nowMs() - touchLast > gHoldMs) {   // the touch thread went quiet with fingers down
			const TouchFrame none = {};
			touchReport(none, &held);
			gC.touchAutoLifts++;
			touchStatus();
		} else if (gMtpSession && nowMs() - touchLast > gHoldMs) {   // HM-15: the same, for a trackpad session (held is already lifted there)
			const TouchFrame none = {};
			mtpFeed(none, &held);
			gC.touchAutoLifts++;
			touchStatus();
		}
		if (haveSample) {
			sensorReport(sample);
		}
		if (havePen) {
			penReport(penFrame, &penHeld);
			penLast = nowMs();
		} else if ((penHeld.flags & kPenInRange) && nowMs() - penLast > gHoldMs) {   // the touch thread went quiet with the pen in range
			const PenFrame none = {};
			penReport(none, &penHeld);
			gC.touchAutoLifts++;
			penStatus();
		}
		if (buttons != buttonsRaw) {
			const uint32_t changed = buttons ^ buttonsRaw, pressed = changed & buttons;
			buttonsRaw = buttons;
			uint32_t shown = buttons;
			if (gPower >= 2) {
				if (pressed & kPowerBit) {
					powerDown = true;
					powerUsed = false;
					powerAt = nowMs();
				}
				if (powerDown && gBlKeys && (pressed & kVolumeBits)) {   // power held: the volume keys are the brightness keys
					if (pressed & 1u << kButtonVolumeUp) {
						brightness(1, "power + volume up");
					}
					if (pressed & 1u << kButtonVolumeDown) {
						brightness(-1, "power + volume down");
					}
					hidden |= pressed & kVolumeBits;
					if (!powerUsed) {
						powerUsed = true;                      // this press is a modifier now: no short, no long action
						gC.powerChordKeys++;
					}
				}
				// The power press is judged when it ends (keys-1: a timer at 1.2 s fired the long press while the owner was
				// still about to press volume): used as the brightness modifier = nothing more; held icehid_power_long ms
				// or more = the long press; else the short one.
				if ((changed & kPowerBit) && !(buttons & kPowerBit) && powerDown) {
					const uint64_t held = nowMs() - powerAt;
					if (powerUsed) {
						if (gC.powerChordKeys <= 20) {
							IOLog("icehid: power key: released after %llu ms as the brightness modifier: no short or long press\n",
							    held);
						}
					} else if (held >= gPowerLongMs) {
						powerLong(held, pc, buttonsSent);
						keys = false;
					} else {
						powerShort(held, pc, buttonsSent);
						keys = false;
					}
					powerDown = false;
				}
				hidden &= buttons;                             // a hidden key is shown again only after its release
				shown &= ~(kPowerBit | hidden);
			}
			if (shown != buttonsSent) {
				buttonsSent = shown;
				consumerReport(pc, shown);
				gC.buttonReports++;
			}
		}
		if (have) {
			const Command c = parse(line);
			last = nowMs();
			switch (c.op) {
			case Op::keyboard:
				send(c.keyboard, sizeof(c.keyboard));
				keys = c.down;
				gC.keyboard++;
				gC.commands++;
				break;
			case Op::consumer:
				if (gBlKeys && (c.usage == kUsageBrightnessUp || c.usage == kUsageBrightnessDown)) {
					brightness(c.usage == kUsageBrightnessUp ? 1 : -1, "a brightness key");   // and on to macOS, as piano does
				}
				pc = c.usage;
				consumerReport(pc, buttonsSent);
				gC.consumer++;
				gC.commands++;
				break;
			case Op::release:
				send(idle, sizeof(idle));
				pc = 0;
				consumerReport(0, buttonsSent);
				keys = false;
				if (pb) {
					pointerReport(0, px, py);
					pb = 0;
				}
				gC.releases++;
				gC.commands++;
				break;
			case Op::pointer:
				if (pointerReport(c.buttons, c.x, c.y)) {
					pb = c.buttons;
					px = c.x;
					py = c.y;
					gC.commands++;                         // the PC's tool compares this count with what it sent
					gC.pointerCommands++;                  // ... but a moving finger is no "activity" line
				} else {
					gC.bad++;                              // no pointer device (no icehid_ptr=1, no icetouch=3)
				}
				break;
			case Op::status:
				status("status");
				clients(true);
				if (__atomic_load_n(&gPointer, __ATOMIC_ACQUIRE)) {
					pointerStatus();
					pointerClients(true);
				}
				if (__atomic_load_n(&gTouch, __ATOMIC_ACQUIRE)) {
					touchStatus();
					touchClients(true);
				}
				if (__atomic_load_n(&gSensor, __ATOMIC_ACQUIRE)) {
					sensorStatus();
					sensorClients(true);
				}
				if (__atomic_load_n(&gPen, __ATOMIC_ACQUIRE)) {
					penStatus();
					penClients(true);
				}
				break;
			default:
				gC.bad++;
				break;
			}
		}
		const uint64_t now = nowMs();
		if ((keys || pc || pb) && now - last > gHoldMs) {
			if (keys || pc) {
				send(idle, sizeof(idle));
				consumerReport(0, buttonsSent);
			}
			if (pb) {
				pointerReport(0, px, py);
			}
			pc = 0;
			pb = 0;
			keys = false;
			gC.autoReleases++;
			status("held past icehid_hold, released");
		}
		if (gC.commands - gC.pointerCommands != reportedCommands && now - reported > 10000) {   // counts only, at most every 10 s
			reported = now;
			reportedCommands = gC.commands - gC.pointerCommands;
			if (!hakios_icequiet(ICEQUIET_STATS)) {
				status("activity");
			}
		}
	}
}

// ---- the self-test (icehid_test=N): a machine with no USB console ------------------------------------------------------------
void
testThread(void *, wait_result_t)
{
	unsigned waited = 0;
	for (; !gDriverSeen && waited < 300; waited += 2) {
		IOSleep(2000);
	}
	unsigned seen = 0, t = 0;
	const unsigned clientWait = gPower >= 2 || gBlKeys ? 900 : 120;   // w3-keys: until WindowServer listens (see the top)
	for (; t < clientWait && !(seen = clients(false)); t += 2) {   // a client of the event service: macOS listens
		IOSleep(2000);
	}
	IOLog("icehid: self-test: driver %u after %u s, %u clients after %u s more; %u rounds\n", gDriverSeen ? 1 : 0, waited, seen,
	    t, gTest);
	for (unsigned round = 1; round <= gTest; round++) {
		clients(true);
		const uint32_t leds = gC.leds;
		for (unsigned i = 0; i < 2; i++) {                      // Caps Lock on, then off: macOS answers each with an LED report
			iceland_hid_line("K 0 39");
			IOSleep(400);
			iceland_hid_line("K 0");
			IOSleep(2000);
		}
		iceland_hid_line("K 2");                                // shift+a, as the PC's tool types a capital
		iceland_hid_line("K 2 4");
		IOSleep(60);
		iceland_hid_line("K 2");
		iceland_hid_line("K 0");
		iceland_hid_line("C e9");                               // volume up from a command
		IOSleep(60);
		iceland_hid_line("C 0");
		IOSleep(500);
		const unsigned keys[] = {kButtonVolumeUp, kButtonVolumeDown, kButtonPower};
		for (unsigned key : keys) {                             // the side keys, as the button driver calls
			if (key == kButtonPower && gPower >= 2) {
				continue;                                       // (its own part below)
			}
			iceland_hid_button(key, 1);
			IOSleep(120);
			iceland_hid_button(key, 0);
			IOSleep(500);
		}
		const Counts before = gC;
		if (gBlKeys) {                                          // w3-keys: brightness down, then up again, from commands
			iceland_hid_line("C 70");
			IOSleep(60);
			iceland_hid_line("C 0");
			IOSleep(500);
			iceland_hid_line("C 6f");
			IOSleep(60);
			iceland_hid_line("C 0");
			IOSleep(500);
		}
		if (gPower >= 2) {
			if (gBlKeys) {                                      // power held: volume down, volume up = brightness down, up
				iceland_hid_button(kButtonPower, 1);
				IOSleep(200);
				iceland_hid_button(kButtonVolumeDown, 1);
				IOSleep(120);
				iceland_hid_button(kButtonVolumeDown, 0);
				IOSleep(200);
				iceland_hid_button(kButtonVolumeUp, 1);
				IOSleep(120);
				iceland_hid_button(kButtonVolumeUp, 0);
				IOSleep(200);
				iceland_hid_button(kButtonPower, 0);
				IOSleep(1000);
				iceland_hid_button(kButtonPower, 1);            // keys-1's case: power held past the long press, then volume
				IOSleep(gPowerLongMs + 300);
				iceland_hid_button(kButtonVolumeUp, 1);
				IOSleep(120);
				iceland_hid_button(kButtonVolumeUp, 0);
				IOSleep(200);
				iceland_hid_button(kButtonPower, 0);            // a modifier: no long press, no short press
				IOSleep(1000);
			}
			if (round == 1) {                                   // once: a later round would act on what the first one opened
				iceland_hid_button(kButtonPower, 1);            // a long press: the dialog, left up the hold
				IOSleep(gPowerLongMs + 500);
				iceland_hid_button(kButtonPower, 0);
				IOSleep(gTestHoldMs);
				iceland_hid_line("K 0 29");                     // Escape: the dialog's Cancel
				IOSleep(60);
				iceland_hid_line("K 0");
				IOSleep(1000);
				for (unsigned n = 0; n < (gPower >= 4 ? 2u : 1u); n++) {   // a short press: the lock (=4, =5: the light off, on)
					iceland_hid_button(kButtonPower, 1);
					IOSleep(150);
					iceland_hid_button(kButtonPower, 0);
					IOSleep(n == 0 ? gTestHoldMs : 3000);
				}
			}
		}
		iceland_hid_line("?");
		IOSleep(1000);
		IOLog("icehid: self-test round %u: %u LED reports came back from macOS (2 expected: Caps Lock on, off)\n", round,
		    gC.leds - leds);
		if (gPower >= 2 || gBlKeys) {
			const bool once = gPower >= 2 && round == 1;
			IOLog("icehid: self-test round %u: power key %u short (%u expected; light off %u, on %u: %u each expected), %u long "
			    "(%u), %u as the brightness shift (%u); brightness steps %u, refused %u (%u asked); %u send errors\n", round,
			    gC.powerShort - before.powerShort, once ? (gPower >= 4 ? 2 : 1) : 0, gC.powerDark - before.powerDark,
			    gC.powerLight - before.powerLight, once && gPower >= 4 ? 1 : 0, gC.powerLong - before.powerLong, once ? 1 : 0,
			    gC.powerChordKeys - before.powerChordKeys, gPower >= 2 && gBlKeys ? 2 : 0,
			    gC.brightnessSteps - before.brightnessSteps, gC.brightnessRefused - before.brightnessRefused,
			    gBlKeys ? (gPower >= 2 ? 5 : 2) : 0, gC.sendErrors - before.sendErrors);
		}
		if (round < gTest) {
			IOSleep(60 * 1000);
		}
	}
	thread_terminate(current_thread());
}

// ---- the pointer's self-test (icehid_ptr_test=N), through the entry the touch screen uses -----------------------------------
void
pointerTestThread(void *, wait_result_t)
{
	enum { kSteps = 16, kStep = 0x100 };
	unsigned waited = 0;
	for (; !gPtrDriverSeen && waited < 300; waited += 2) {
		IOSleep(2000);
	}
	unsigned seen = 0;
	for (unsigned t = 0; t < 300 && !(seen = pointerClients(false)); t += 2) {   // a client of the event service: macOS listens
		IOSleep(2000);
	}
	IOLog("icehid: pointer self-test: driver %u after %u s, %u clients; %u rounds\n", gPtrDriverSeen ? 1 : 0, waited, seen, gPtrTest);
	for (unsigned round = 1; round <= gPtrTest; round++) {
		const uint32_t reports = gC.pointer, errors = gC.pointerErrors, bad = gC.bad;
		const uint32_t x0 = 0x1000 + 0x1800 * (round & 3), y0 = 0x2000;
		for (unsigned i = 0; i <= kSteps; i++) {                // a move down the diagonal, no button
			iceland_hid_pointer(0, x0 + i * kStep, y0 + i * kStep);
			IOSleep(30);
		}
		iceland_hid_pointer(1, x0 + kSteps * kStep, y0 + kSteps * kStep);   // a click at its end
		IOSleep(80);
		iceland_hid_pointer(0, x0 + kSteps * kStep, y0 + kSteps * kStep);
		IOSleep(500);
		for (unsigned i = kSteps; i-- > 0;) {                   // a drag back up, as a finger sends it
			iceland_hid_pointer(1, x0 + i * kStep, y0 + i * kStep);
			IOSleep(30);
		}
		iceland_hid_pointer(0, x0, y0);
		IOSleep(1000);
		iceland_hid_line("?");
		IOSleep(1000);
		IOLog("icehid: pointer self-test round %u: %u reports (%u expected), %u errors, %u bad lines; parked at %#x, %#x\n", round,
		    gC.pointer - reports, 2 * kSteps + 4, gC.pointerErrors - errors, gC.bad - bad, x0, y0);
		if (round < gPtrTest) {
			IOSleep(60 * 1000);
		}
	}
	thread_terminate(current_thread());
}

// ---- the digitizer's self-test (icehid_touch_test=N), through the entry the touch screen uses -------------------------------
void
touchTestThread(void *, wait_result_t)
{
	enum { kSteps = 16, kStep = 0x100 };
	unsigned waited = 0;
	for (; !gTouchDriverSeen && waited < 300; waited += 2) {
		IOSleep(2000);
	}
	unsigned seen = 0, t = 0;
	for (; t < gTouchWait && !(seen = touchClients(false)); t += 2) {   // a client of the event service: macOS listens
		IOSleep(2000);
	}
	IOLog("icehid: touch self-test: driver %u after %u s, %u clients after %u s more; %u rounds\n", gTouchDriverSeen ? 1 : 0, waited,
	    seen, t, gTouchTest);
	if (gTouchDelay != 0) {                                        // icehid_touch_delay: the rounds start later, not at once
		IOLog("icehid: touch self-test: icehid_touch_delay=%u: the rounds start in %u s\n", gTouchDelay, gTouchDelay);
		IOSleep(gTouchDelay * 1000);
	}
	for (unsigned round = 1; round <= gTouchTest; round++) {
		const Counts before = gC;
		uint16_t xs[kTouchFingers] = {}, ys[kTouchFingers] = {};
		const uint16_t x0 = uint16_t(0x1000 + 0x1800 * (round & 3)), y0 = 0x2000;
		xs[0] = x0;                                             // a tap
		ys[0] = y0;
		iceland_hid_touch(1, xs, ys);
		IOSleep(80);
		iceland_hid_touch(0, xs, ys);
		IOSleep(500);
		for (unsigned i = 0; i <= kSteps; i++) {                // a drag down the diagonal
			xs[0] = uint16_t(x0 + i * kStep);
			ys[0] = uint16_t(y0 + i * kStep);
			iceland_hid_touch(1, xs, ys);
			IOSleep(30);
		}
		iceland_hid_touch(0, xs, ys);
		IOSleep(500);
		xs[0] = x0;                                             // two fingers down together, the second lifts first
		ys[0] = y0;
		xs[1] = uint16_t(x0 + 0x800);
		ys[1] = uint16_t(y0 + 0x800);
		iceland_hid_touch(3, xs, ys);
		IOSleep(100);
		iceland_hid_touch(1, xs, ys);
		IOSleep(100);
		iceland_hid_touch(0, xs, ys);
		IOSleep(1000);
		iceland_hid_line("?");
		IOSleep(1000);
		IOLog("icehid: touch self-test round %u: %u frames, %u reports (%u expected), %u lifts (4 expected), %u errors, %u auto-lifts, "
		    "%u overrun; from %#x, %#x\n", round, gC.touchFrames - before.touchFrames, gC.touchReports - before.touchReports,
		    kSteps + 7, gC.touchLifts - before.touchLifts, gC.touchErrors - before.touchErrors,
		    gC.touchAutoLifts - before.touchAutoLifts, gC.touchOverrun - before.touchOverrun, x0, y0);
		if (round < gTouchTest) {
			IOSleep(gTouchGap * 1000);                              // icehid_touch_gap, default 60 s
		}
	}
	thread_terminate(current_thread());
}

// ---- render1 r4g: the scripted gesture player (icegst=1 | icegst=<s>; default off) ------------------------------------------
// The owner tests by hand only the keyboard pairing; the render runs' movement is replayed by the kernel instead, through the
// SAME entries real input uses: iceland_hid_touch() (the digitizer's frames, as bsd/dev/hakios_iceland_touch.c hands them in)
// and iceland_hid_line() (the keyboard's "K" lines, as the USB console's monitor does). From icegst seconds after boot (1 =
// the default 480 s: after the autofix restart at ~330-380 s and a settle), deterministic and timed:
//   idle 120 s, move 120 s, idle 120 s, move 120 s, done.
// A move block repeats a ~10-s cycle: Mission Control in and out (Control-Up twice), three one-finger drags across the
// screen's upper middle (where a centred window's title bar lies: it moves; elsewhere a drag selects or scrolls), a
// two-finger vertical scroll in the middle (up, then down), a three-finger sideways swipe and back, App Expose in and out
// (Control-Down twice). Frames 16 ms apart (~60 Hz), coordinates 0..0x7fff over the display.
// A real touch ends it at once: the touch driver stamps hakios_ui_touch_at at every finger down (the player's own frames do
// not pass there); the player then lifts its fingers, releases every key ("R") and stops for good. Every phase start / end
// and the stop are "icegesture:" lines with the uptime, so a console can be cut into idle and move phases. No state outside
// the thread (its stack); it is only started with the word on the line.
extern "C" volatile uint64_t hakios_ui_touch_at;
extern "C" void hakios_ft_input(unsigned kind);   // FT1 (osfmk/arm64/hakios_frametime.c, iceft=1): what the player does now

uint64_t
gestureUptime(void)
{
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_SEC;
}

// sleeps MS milliseconds in 16-ms steps; false as soon as a real finger came down since the player began (TOUCH0)
bool
gestureWait(uint32_t ms, uint64_t touch0)
{
	for (uint32_t done = 0; done < ms; done += 16) {
		if (hakios_ui_touch_at != touch0) {
			return false;
		}
		IOSleep(16);
	}
	return hakios_ui_touch_at == touch0;
}

// one key chord as a person types it: the modifiers and the key down, held 80 ms, everything up
bool
gestureKey(const char *down, uint64_t touch0)
{
	hakios_ft_input(1);                     // FT1: a key chord
	iceland_hid_line(down);
	const bool ok = gestureWait(80, touch0);
	iceland_hid_line("K 0");
	return ok;
}

// WS1 (01 Dec), icegesture_hz=N: sleeps until DEADLINE (mach time), so a drag's frames keep their cadence however long a sleep
// overran (IOSleep(16) steps ran ~16.9 ms in fps1a: each 120-s idle phase took 125-127 s); false as soon as a real finger came
// down since the player began (TOUCH0)
static bool
gestureWaitUntil(uint64_t deadline, uint64_t touch0)
{
	if (hakios_ui_touch_at != touch0) {
		return false;
	}
	if (deadline > mach_absolute_time()) {
		clock_delay_until(deadline);
	}
	return hakios_ui_touch_at == touch0;
}

// FINGERS fingers (1..3, 0x600 apart across) from (x0, y0) to (x1, y1) in STEPS frames 16 ms apart, then lifted.
// WS1 (01 Dec), HZ (boot-arg icegesture_hz=N, 61..240; 60 or absent: exactly as before): STEPS x HZ / 60 frames on absolute
// deadlines 1/HZ s apart, so the same path in the same time with HZ touch reports a second (fps1a: 60 Hz drags, while the panel
// runs at 120 Hz; a window that follows the finger can only move as often as the finger reports). The lift and its 300 ms after
// are as before.
bool
gestureDrag(unsigned fingers, int x0, int y0, int x1, int y1, unsigned steps, uint64_t touch0, unsigned *frames, uint32_t hz)
{
	uint16_t xs[kTouchFingers] = {}, ys[kTouchFingers] = {};
	const uint32_t mask = (1u << fingers) - 1;
	const bool paced = hz > 60;
	const unsigned n = paced ? steps * hz / 60 : steps;
	uint64_t period = 0, next = 0;
	if (paced) {
		nanoseconds_to_absolutetime(NSEC_PER_SEC / hz, &period);
		next = mach_absolute_time();
	}
	hakios_ft_input(1 + fingers);           // FT1: a drag of FINGERS fingers
	for (unsigned i = 0; i <= n; i++) {
		const int x = x0 + (x1 - x0) * (int)i / (int)n, y = y0 + (y1 - y0) * (int)i / (int)n;
		for (unsigned f = 0; f < fingers; f++) {
			const int fx = x + (int)f * 0x600;
			xs[f] = uint16_t(fx < 0 ? 0 : fx > 0x7fff ? 0x7fff : fx);
			ys[f] = uint16_t(y < 0 ? 0 : y > 0x7fff ? 0x7fff : y);
		}
		iceland_hid_touch(mask, xs, ys);
		(*frames)++;
		next += period;
		if (!(paced ? gestureWaitUntil(next, touch0) : gestureWait(16, touch0))) {
			iceland_hid_touch(0, xs, ys);
			return false;
		}
	}
	iceland_hid_touch(0, xs, ys);
	(*frames)++;
	return gestureWait(300, touch0);
}

// FPS1 (01 Dec), icegesture_wait=N with no digitizer at its end (DRAGS false): a drag's time passes without touches (marked
// "nothing" for the frame-time probe), so the cycle keeps its length and its key chords their times; DRAGS true: gestureDrag
bool
gestureDragOr(bool drags, unsigned fingers, int x0, int y0, int x1, int y1, unsigned steps, uint64_t touch0, unsigned *frames,
    uint32_t hz)
{
	if (drags) {
		return gestureDrag(fingers, x0, y0, x1, y1, steps, touch0, frames, hz);
	}
	hakios_ft_input(0);
	return gestureWait((steps + 1) * 16 + 300, touch0);
}

// one move block of SECONDS: the ~10-s cycle until the time is up; false when a real touch ended it. DRAGS: see gestureDragOr
// (always true without icegesture_wait: the drags go to iceland_hid_touch as before). HZ: the drags' rate (gestureDrag)
bool
gestureMove(uint32_t seconds, uint64_t touch0, unsigned *frames, unsigned *cycles, bool drags, uint32_t hz)
{
	const uint64_t until = gestureUptime() + seconds;
	while (gestureUptime() < until) {
		if (!gestureKey("K 01 52", touch0) || !gestureWait(1800, touch0) ||       // Mission Control (Control-Up) in ...
		    !gestureKey("K 01 52", touch0) || !gestureWait(1200, touch0)) {       // ... and out
			return false;
		}
		for (unsigned k = 0; k < 3; k++) {                                       // drags across the upper middle and back
			const int y = 0x1400 + (int)k * 0x700;
			if (!gestureDragOr(drags, 1, 0x4000, y, 0x2000, y, 40, touch0, frames, hz) ||
			    !gestureDragOr(drags, 1, 0x2000, y, 0x4000, y, 40, touch0, frames, hz)) {
				return false;
			}
		}
		if (!gestureDragOr(drags, 2, 0x3800, 0x5000, 0x3800, 0x3000, 40, touch0, frames, hz) ||  // two-finger scroll up, then down
		    !gestureDragOr(drags, 2, 0x3800, 0x3000, 0x3800, 0x5000, 40, touch0, frames, hz) ||
		    !gestureDragOr(drags, 3, 0x5000, 0x4000, 0x2000, 0x4000, 30, touch0, frames, hz) ||  // three-finger swipe left, then right
		    !gestureDragOr(drags, 3, 0x2000, 0x4000, 0x5000, 0x4000, 30, touch0, frames, hz)) {
			return false;
		}
		if (!gestureKey("K 01 51", touch0) || !gestureWait(1500, touch0) ||       // App Expose (Control-Down) in ...
		    !gestureKey("K 01 51", touch0) || !gestureWait(1200, touch0)) {       // ... and out
			return false;
		}
		(*cycles)++;
	}
	return true;
}

void
gestureThread(void *arg, wait_result_t)
{
	const uint32_t start = (uint32_t)(uintptr_t)arg;
	unsigned frames = 0, cycles = 0;
	// FPS1 (01 Dec), boot-arg icegesture_wait=N (default 0: as before, the drags go to iceland_hid_touch whatever the "armed"
	// line said): this thread is started before the touch digitizer (IcelandHidProbe's start: icegst, then startTouch), so the
	// "armed" line read gTouch ~60 ms too early (final1: "ABSENT" at 107.154 s, the digitizer at 107.216 s; its drags ran:
	// 3200 touch reports a move phase). With the word the player first waits for the digitizer (open and started), at most
	// 30 s (N=1) or N s (2..120), then chooses: drags and key chords, or key chords only (each drag's time passes untouched),
	// and says which. Waiting here (at the arming, ~107 s, before icegst's start) moves no phase: the wait also ends 1 s before
	// the start (short runs: icegst=240), so the schedule (and reset-after's margin) never moves.
	uint32_t waitWord = 0;
	bool drags = true;
	if (PE_parse_boot_argn("icegesture_wait", &waitWord, sizeof(waitWord)) && waitWord != 0) {
		uint32_t limitMs = (waitWord == 1 ? 30u : waitWord > 120 ? 120u : waitWord) * 1000u;
		const uint64_t now = gestureUptime();
		const uint32_t before = now + 1 < start ? (uint32_t)(start - now - 1) * 1000u : 0u;
		limitMs = limitMs < before ? limitMs : before;
		uint32_t waited = 0;
		while (waited < limitMs && !(__atomic_load_n(&gTouch, __ATOMIC_ACQUIRE) && __atomic_load_n(&gOpen, __ATOMIC_ACQUIRE))) {
			IOSleep(100);
			waited += 100;
		}
		drags = __atomic_load_n(&gTouch, __ATOMIC_ACQUIRE) && __atomic_load_n(&gOpen, __ATOMIC_ACQUIRE);
		IOLog("icegesture: icegesture_wait=%u: digitizer %s after %u ms (limit %u ms): the player plays %s\n", waitWord,
		    drags ? "present" : "ABSENT", waited, limitMs, drags ? "drags and key chords" : "key chords only (no touches)");
	}
	// FPS1 (01 Dec), boot-arg icegst_phase=<s> (default 120, as before; 10..600): each of the four phases' length, so a short
	// run can play 60-s phases. Without the word nothing changes.
	uint32_t phaseS = 120;
	if (PE_parse_boot_argn("icegst_phase", &phaseS, sizeof(phaseS))) {
		phaseS = phaseS < 10 ? 10 : phaseS > 600 ? 600 : phaseS;
	}

	// WS1 (01 Dec), boot-arg icegesture_hz=N (61..240; absent or 60: the 16-ms steps as before): the drags' touch reports N a
	// second on absolute deadlines (gestureDrag). Without the word nothing changes.
	uint32_t hz = 60;
	if (PE_parse_boot_argn("icegesture_hz", &hz, sizeof(hz))) {
		hz = hz < 60 ? 60 : hz > 240 ? 240 : hz;
		IOLog("icegesture: icegesture_hz=%u: drags at %u touch reports a second (%s)\n", hz, hz,
		    hz > 60 ? "absolute deadlines, the same paths in the same time" : "the 16-ms steps as before");
	}

	IOLog("icegesture: armed: from %u s after boot: idle %u s, move %u s, idle %u s, move %u s (digitizer %s); a real touch "
	    "stops it\n", start, phaseS, phaseS, phaseS, phaseS, __atomic_load_n(&gTouch, __ATOMIC_ACQUIRE) ? "present" : "ABSENT: key chords only");
	while (gestureUptime() < start) {
		IOSleep(1000);
	}
	const uint64_t touch0 = hakios_ui_touch_at;
	for (unsigned p = 0; p < 4; p++) {
		const Counts before = gC;
		const unsigned f0 = frames, c0 = cycles;
		const char *phase = p == 0 ? "idle 1" : p == 1 ? "move 1" : p == 2 ? "idle 2" : "move 2";
		bool ok;

		IOLog("icegesture: t=%llu %s start\n", gestureUptime(), phase);
		hakios_ft_input(0);                     // FT1: nothing yet
		ok = (p & 1) ? gestureMove(phaseS, touch0, &frames, &cycles, drags, hz) : gestureWait(phaseS * 1000, touch0);
		IOLog("icegesture: t=%llu %s end: %u frames, %u cycles, %u touch reports, %u keyboard commands\n", gestureUptime(), phase,
		    frames - f0, cycles - c0, gC.touchReports - before.touchReports, gC.commands - before.commands);
		hakios_ft_input(0);                     // FT1: the phase is over
		if (!ok) {
			uint16_t xs[kTouchFingers] = {}, ys[kTouchFingers] = {};
			iceland_hid_touch(0, xs, ys);
			iceland_hid_line("R");
			IOLog("icegesture: t=%llu stopped: a real touch came down (%s); fingers lifted, keys released\n", gestureUptime(),
			    phase);
			thread_terminate(current_thread());
			return;
		}
	}
	IOLog("icegesture: t=%llu done: %u frames, %u cycles\n", gestureUptime(), frames, cycles);
	thread_terminate(current_thread());
}

// ---- the motion sensor's self-test (icehid_sns_test=N), through the entry the DSP's samples use ----------------------------
void
sensorTestThread(void *, wait_result_t)
{
	unsigned waited = 0;
	for (; !gSensorDriverSeen && waited < 300; waited += 2) {
		IOSleep(2000);
	}
	unsigned seen = 0, t = 0;
	for (; t < gSensorWait && !(seen = sensorClients(false)); t += 2) {   // a client of the event service: macOS listens
		IOSleep(2000);
	}
	IOLog("icehid: sensor self-test: driver %u after %u s, %u clients after %u s more; %u rounds\n", gSensorDriverSeen ? 1 : 0,
	    waited, seen, t, gSensorTest);
	for (unsigned round = 1; round <= gSensorTest; round++) {
		const Counts before = gC;
		iceland_hid_sensor(8160, 20, 5960, 0);                  // on the stand, landscape: the hub's own first reading
		IOSleep(300);
		iceland_hid_sensor(100, -9000, 2000, 3);                // turned onto its other edge
		IOSleep(300);
		iceland_hid_line("?");
		IOSleep(1000);
		IOLog("icehid: sensor self-test round %u: %u samples, %u reports (2 expected), %u errors, %u overrun; from %d, %d, %d "
		    "mm/s2 and orient %d\n", round, gC.sensorSamples - before.sensorSamples, gC.sensorReports - before.sensorReports,
		    gC.sensorErrors - before.sensorErrors, gC.sensorOverrun - before.sensorOverrun, 8160, 20, 5960, 0);
		if (round < gSensorTest) {
			IOSleep(60 * 1000);
		}
	}
	thread_terminate(current_thread());
}

// ---- the stylus's self-test (icehid_pen_test=N), through the entry the touch screen's pen block uses -------------------------
// Each round is a stroke: hover in, the tip down with the pressure rising 0 to 16384 while moving across the middle of the display
// (barrel button on for the last third), lifted, the pen out. A pressure test app (Preview markup, or any app that draws with a
// stylus) shows the stroke without a pen at the glass.
void
penTestThread(void *, wait_result_t)
{
	unsigned waited = 0;
	for (; !gPenDriverSeen && waited < 300; waited += 2) {
		IOSleep(2000);
	}
	unsigned seen = 0, t = 0;
	for (; t < gPenWait && !(seen = penClients(false)); t += 2) {   // a client of the event service: macOS listens
		IOSleep(2000);
	}
	IOLog("icehid: pen self-test: driver %u after %u s, %u clients after %u s more; %u rounds\n", gPenDriverSeen ? 1 : 0, waited,
	    seen, t, gPenTest);
	for (unsigned round = 1; round <= gPenTest; round++) {
		const Counts before = gC;
		for (unsigned i = 0; i < 3; i++) {                      // hover
			iceland_hid_pen(kPenInRange, 0x2000 + i * 0x100, 0x4000, 0, 10, -10);
			IOSleep(16);
		}
		const unsigned steps = 30;
		for (unsigned i = 0; i <= steps; i++) {                 // the stroke: pressure up, then down again
			const uint32_t up = i <= steps / 2 ? i : steps - i;
			const uint32_t pressure = up * 2 * kPenPressureMax / steps;
			const uint32_t flags = kPenInRange | kPenTip | (i * 3 >= steps * 2 ? kPenBarrel : 0);
			iceland_hid_pen(flags, 0x2000 + i * 0x180, 0x4000 + (i % 2) * 0x40, pressure, int32_t(i) - 15, 15 - int32_t(i));
			IOSleep(16);
		}
		iceland_hid_pen(kPenInRange, 0x2000 + steps * 0x180, 0x4000, 0, 0, 0);   // lifted, still in range
		IOSleep(100);
		iceland_hid_pen(0, 0, 0, 0, 0, 0);                      // out
		IOSleep(200);
		iceland_hid_line("?");
		IOSleep(1000);
		IOLog("icehid: pen self-test round %u: %u samples, %u reports (%u expected), %u tip downs (1 expected), %u lifts (1 expected), "
		    "%u errors, %u overrun\n", round, gC.penFrames - before.penFrames, gC.penReports - before.penReports, steps + 1 + 3 + 2,
		    gC.penTips - before.penTips, gC.penLifts - before.penLifts, gC.penErrors - before.penErrors,
		    gC.penOverrun - before.penOverrun);
		if (round < gPenTest) {
			IOSleep(30 * 1000);
		}
	}
	thread_terminate(current_thread());
}

// ---- the start --------------------------------------------------------------------------------------------------------------
bool
eventServicePublished(void *, void *, IOService *service, IONotifier *)
{
	for (IOService *provider = service->getProvider(); provider; provider = provider->getProvider()) {
		if (provider->metaCast("NativeIcelandHid")) {
			const bool pointer = native_iceland_hid_is_pointer(provider), touch = native_iceland_hid_is_touch(provider);
			const bool sensor = native_iceland_hid_is_sensor(provider), pen = native_iceland_hid_is_pen(provider);
			if (pen) {
				gPenDriverSeen = true;
			} else if (sensor) {
				gSensorDriverSeen = true;
			} else if (touch) {
				gTouchDriverSeen = true;
			} else if (pointer) {
				gPtrDriverSeen = true;
			} else {
				gDriverSeen = true;
			}
			IOLog("icehid: event service %s published on the %s: macOS has it\n", service->getMetaClass()->getClassName(),
			    pen ? "stylus" : sensor ? "motion sensor" : touch ? "touch digitizer" : pointer ? "pointer" : "keyboard");
			break;
		}
	}
	return true;
}

__attribute__((noreturn)) void
fail(int step, const char *why)
{
	gStage = -step;
	IOLog("icehid: not started (step %d: %s)\n", step, why);
	thread_terminate(current_thread());
	__builtin_unreachable();
}

// piano's PianoUsbHIDEventDriver personality, for our pair
bool
addPersonality(uint32_t vendorId, uint32_t productId)
{
	OSDictionary *p = OSDictionary::withCapacity(6);
	OSString *bundle = OSString::withCString("com.apple.iokit.IOHIDFamily");
	OSString *cls = OSString::withCString("IOHIDEventDriver");
	OSString *provider = OSString::withCString("IOHIDInterface");
	OSNumber *vendor = OSNumber::withNumber(vendorId, 32);
	OSNumber *product = OSNumber::withNumber(productId, 32);
	OSNumber *score = OSNumber::withNumber(3000, 32);
	bool ok = p && bundle && cls && provider && vendor && product && score && p->setObject(kCFBundleIdentifierKey, bundle) &&
	    p->setObject(kIOClassKey, cls) && p->setObject(kIOProviderClassKey, provider) && p->setObject("VendorID", vendor) &&
	    p->setObject("ProductID", product) && p->setObject(kIOProbeScoreKey, score);
	if (ok) {
		const OSObject *objects[] = {p};
		OSArray *drivers = OSArray::withObjects(objects, 1);
		ok = drivers && gIOCatalogue->addDrivers(drivers, true);
		OSSafeReleaseNULL(drivers);
	}
	OSSafeReleaseNULL(score);
	OSSafeReleaseNULL(product);
	OSSafeReleaseNULL(vendor);
	OSSafeReleaseNULL(provider);
	OSSafeReleaseNULL(cls);
	OSSafeReleaseNULL(bundle);
	OSSafeReleaseNULL(p);
	return ok;
}

// The second device (input step 3). A failure here leaves the keyboard as it is.
void
startPointer(void)
{
	const bool personality = addPersonality(kVendorId, kPointerProductId);
	IOService *device = native_iceland_hid_allocate_pointer();
	IOService *parent = IOService::getResourceService();
	int step = 0;
	if (!device || !device->metaCast("IOHIDDevice") || !device->init(nullptr) || !parent) {
		step = 4;
	} else {
		device->setProperty("Built-In", true);
		if (!device->attach(parent)) {
			step = 5;
		} else if (!device->start(parent)) {
			device->detach(parent);
			step = 6;
		}
	}
	if (step) {
		OSSafeReleaseNULL(device);
		IOLog("icehid: pointer not started (step %d)\n", step);
		return;
	}
	__atomic_store_n(&gPointer, device, __ATOMIC_RELEASE);   // held for the life of the system
	IOLog("icehid: pointer started: product %#x, %u-byte descriptor, registry ID %#llx, personality %s\n", kPointerProductId,
	    (unsigned)sizeof(kPointerDescriptor), device->getRegistryEntryID(), personality ? "added" : "NOT added");
	if (gPtrTest) {
		thread_t thread = nullptr;
		if (kernel_thread_start(pointerTestThread, nullptr, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
}

// ---- icetouch_pair=1: follow the display instead of waiting for it ---------------------------------------------------------
uint64_t
pairNowMs(void)
{
	uint64_t abs = 0, ns = 0;
	clock_get_uptime(&abs);
	absolutetime_to_nanoseconds(abs, &ns);
	return ns / 1000000ull;
}

// The IOMFBUUID the display publishes (same 36-character test as displayUUID below), once.
bool
pairReadUuid(IOService *display, char *text, size_t size)
{
	bool found = false;
	OSObject *value = display->copyProperty("IOMFBUUID");
	if (OSString *uuid = OSDynamicCast(OSString, value)) {
		found = uuid->getLength() == 36 && strlcpy(text, uuid->getCStringNoCopy(), size) < size;
	}
	OSSafeReleaseNULL(value);
	return found;
}

void
pairApplyTo(IOService *device)
{
	if (!device) {
		return;
	}
	device->setProperty("displayUUID", gTouchDisplay);
	device->setProperty("kUSBContainerID", gTouchDisplay);
	if (OSIterator *children = device->getChildIterator(gIOServicePlane)) {   // the event service, which copied them at its start
		while (OSObject *child = children->getNextObject()) {
			if (IORegistryEntry *entry = OSDynamicCast(IORegistryEntry, child)) {
				entry->setProperty("displayUUID", gTouchDisplay);
				entry->setProperty("kUSBContainerID", gTouchDisplay);
			}
		}
		children->release();
	}
}

// The devices that exist now get the UUID (those started later read gPairReady themselves; startTouch and startPen call this
// again after their start for a pairing that landed between their check and their start).
void
pairApply(void)
{
	if (!__atomic_load_n(&gPairReady, __ATOMIC_ACQUIRE)) {
		return;
	}
	pairApplyTo(__atomic_load_n(&gTouch, __ATOMIC_ACQUIRE));
	pairApplyTo(__atomic_load_n(&gPen, __ATOMIC_ACQUIRE));
}

void
pairTry(IOService *display, uint32_t how)
{
	char text[sizeof(gTouchDisplay)];
	if (__atomic_load_n(&gPairClaim, __ATOMIC_ACQUIRE)) {
		return;
	}
	if (!pairReadUuid(display, text, sizeof(text))) {
		__atomic_add_fetch(&gPairEmpty, 1, __ATOMIC_RELAXED);
		return;
	}
	uint32_t zero = 0;
	if (!__atomic_compare_exchange_n(&gPairClaim, &zero, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		return;
	}
	strlcpy(gTouchDisplay, text, sizeof(gTouchDisplay));
	gPairHow = how;
	gPairMs = pairNowMs() - gPairProbeMs;
	__atomic_store_n(&gPairReady, 1, __ATOMIC_RELEASE);
	IOLog("icehid: touch pair: paired %s after %llu ms (publish callbacks %u, property changes %u, empty reads %u), "
	    "displayUUID %s\n", how == 1 ? "at once (display already there)" : how == 2 ? "by the publish notification" :
	    "by a property change", gPairMs, gPairPublishes, gPairChanges, gPairEmpty, gTouchDisplay);
	pairApply();
}

IOReturn
pairInterest(void *, void *, UInt32 type, IOService *display, void *, vm_size_t)
{
	if (type == kIOMessageServicePropertyChange) {
		__atomic_add_fetch(&gPairChanges, 1, __ATOMIC_RELAXED);
		pairTry(display, 3);
	}
	return kIOReturnSuccess;
}

// Hold the interest on the display (once): a display that publishes before it has set IOMFBUUID pairs at the change.
void
pairWatch(IOService *display)
{
	if (!gPairInterest && !__atomic_load_n(&gPairClaim, __ATOMIC_ACQUIRE)) {
		gPairInterest = display->registerInterest(gIOGeneralInterest, pairInterest, nullptr, nullptr);   // held for the life of the system
	}
}

bool
pairPublished(void *, void *, IOService *display, IONotifier *)
{
	__atomic_add_fetch(&gPairPublishes, 1, __ATOMIC_RELAXED);
	pairTry(display, 2);
	if (!__atomic_load_n(&gPairClaim, __ATOMIC_ACQUIRE)) {
		pairWatch(display);
		pairTry(display, 3);   // set between the first read and the interest
	}
	return true;
}

void
pairWatchdog(thread_call_param_t, thread_call_param_t)
{
	if (!__atomic_load_n(&gPairReady, __ATOMIC_ACQUIRE)) {
		IOLog("icehid: touch pair: still unpaired after 60 s (publish callbacks %u, property changes %u, empty reads %u): "
		    "no NativeLegacyDisplay with an IOMFBUUID yet, still following it\n", gPairPublishes, gPairChanges, gPairEmpty);
	}
}

// Start following; returns true when the display was there with its UUID already. Never blocks.
bool
pairStart(void)
{
	gPairProbeMs = pairNowMs();
	gPairWatchdog = thread_call_allocate(pairWatchdog, nullptr);
	if (gPairWatchdog) {
		uint64_t deadline = 0;
		clock_interval_to_deadline(60, NSEC_PER_SEC, &deadline);
		thread_call_enter_delayed(gPairWatchdog, deadline);
	}
	if (OSDictionary *matching = IOService::serviceMatching("NativeLegacyDisplay")) {
		IOService *display = IOService::copyMatchingService(matching);
		if (display) {
			pairTry(display, 1);
			if (!__atomic_load_n(&gPairClaim, __ATOMIC_ACQUIRE)) {
				pairWatch(display);   // there, but no UUID yet
			}
			display->release();
		}
		if (!__atomic_load_n(&gPairClaim, __ATOMIC_ACQUIRE)) {
			// a display not there yet (or still without its UUID) publishes into this; one already there fires it at once
			gPairPublish = IOService::addMatchingNotification(gIOPublishNotification, matching, pairPublished, nullptr, nullptr);
		}
		matching->release();
	}
	const bool ready = __atomic_load_n(&gPairReady, __ATOMIC_ACQUIRE) != 0;
	if (!ready) {
		IOLog("icehid: touch pair: NativeLegacyDisplay not paired yet; following it (icetouch_pair=1, no bounded wait)\n");
	}
	return ready;
}

// The display's UUID for the digitizer: the string the display itself publishes as IOMFBUUID (iokit/Native/GopFramebuffer/
// NativeLegacyDisplay.cpp publishDisplayContainer; the tablet's line "disp: NativeLegacyDisplay started ... IOMFBUUID ..."),
// read from that service rather than made again here. The display starts beside this worker, so it is waited for.
bool
displayUUID(char *text, size_t size)
{
	OSDictionary *matching = IOService::serviceMatching("NativeLegacyDisplay");
	if (!matching) {
		return false;
	}
	IOService *display = IOService::waitForMatchingService(matching, 30ull * NSEC_PER_SEC);
	matching->release();
	if (!display) {
		return false;
	}
	bool found = false;
	for (unsigned tries = 0; tries < 50 && !found; tries++) {      // the property is set in its start
		OSObject *value = display->copyProperty("IOMFBUUID");
		if (OSString *uuid = OSDynamicCast(OSString, value)) {
			found = uuid->getLength() == 36 && strlcpy(text, uuid->getCStringNoCopy(), size) < size;
		}
		OSSafeReleaseNULL(value);
		if (!found) {
			IOSleep(100);
		}
	}
	display->release();
	return found;
}

// The digitizer device (input step 4), in the pointer's place. A failure here leaves the keyboard as it is.
void
startTouch(void)
{
	const bool personality = addPersonality(kVendorId, kTouchProductId);
	bool paired;
	if (gPair) {
		paired = pairStart();
	} else {
		paired = displayUUID(gTouchDisplay, sizeof(gTouchDisplay));
		if (!paired) {
			gTouchDisplay[0] = 0;
		}
	}
	IOService *device = native_iceland_hid_allocate_touch();
	IOService *parent = IOService::getResourceService();
	int step = 0;
	if (!device || !device->metaCast("IOHIDDevice") || !device->init(nullptr) || !parent) {
		step = 4;
	} else {
		// sheng's set (NativeHidInput.cpp:446-456): a built-in, display-integrated digitizer whose reports are dispatched as
		// one collection, tied to the display by its UUID (WindowServer) and its container ID (CoreDisplay's EDID route)
		device->setProperty("Built-In", true);
		device->setProperty("DisplayIntegrated", true);
		device->setProperty("DigitizerCollectionDispatch", true);
		if (paired) {
			device->setProperty("displayUUID", gTouchDisplay);
			device->setProperty("kUSBContainerID", gTouchDisplay);
		}
		if (!device->attach(parent)) {
			step = 5;
		} else if (!device->start(parent)) {
			device->detach(parent);
			step = 6;
		}
	}
	if (step) {
		OSSafeReleaseNULL(device);
		IOLog("icehid: touch digitizer not started (step %d)\n", step);
		return;
	}
	__atomic_store_n(&gTouch, device, __ATOMIC_RELEASE);   // held for the life of the system
	IOLog("icehid: touch digitizer started: product %#x, %u-byte descriptor, %u fingers, registry ID %#llx, personality %s, "
	    "displayUUID %s\n", kTouchProductId, (unsigned)sizeof(kTouchDescriptor), (unsigned)kTouchFingers,
	    device->getRegistryEntryID(), personality ? "added" : "NOT added",
	    paired ? gTouchDisplay : gPair ? "NOT set yet (icetouch_pair=1: set when the display publishes its IOMFBUUID)" :
	    "NOT set (no NativeLegacyDisplay with an IOMFBUUID in 30 s): WindowServer will not take it");
	if (gPair) {
		pairApply();   // a pairing between the check above and the store of gTouch
	}
	if (gTouchTest) {
		thread_t thread = nullptr;
		if (kernel_thread_start(touchTestThread, nullptr, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
}

// HM-15: the trackpad device, beside the digitizer. No personality of ours: Apple's own AppleTopCaseDriverV2
// personality "Mac MTP MT - TopCase - MTP" must match it (Built-In set here; transport FIFO and vendor/product 0
// are the device's own answers in NativeIcelandHid.cpp). A failure here leaves the digitizer as it is.
void
startMtp(void)
{
	IOService *device = native_iceland_hid_allocate_mtp();
	IOService *parent = IOService::getResourceService();
	int step = 0;
	if (!device || !device->metaCast("IOHIDDevice") || !device->init(nullptr) || !parent) {
		step = 4;
	} else {
		device->setProperty("Built-In", true);
		if (!device->attach(parent)) {
			step = 5;
		} else if (!device->start(parent)) {
			device->detach(parent);
			step = 6;
		}
	}
	if (step) {
		OSSafeReleaseNULL(device);
		IOLog("icehid: mtp trackpad not started (step %d)\n", step);
		return;
	}
	__atomic_store_n(&gMtp, device, __ATOMIC_RELEASE);	// held for the life of the system
	IOLog("icehid: mtp trackpad started: %u-byte descriptor, registry ID %#llx\n", (unsigned)sizeof(kMtpDescriptor),
	    device->getRegistryEntryID());
}

// S18-PEN: the stylus, beside the touch digitizer (same display tie: gTouchDisplay is the UUID startTouch found). A failure here
// leaves the digitizer as it is.
void
startPen(void)
{
	const bool personality = addPersonality(kVendorId, kPenProductId);
	IOService *device = native_iceland_hid_allocate_pen();
	IOService *parent = IOService::getResourceService();
	int step = 0;
	if (!device || !device->metaCast("IOHIDDevice") || !device->init(nullptr) || !parent) {
		step = 4;
	} else {
		device->setProperty("Built-In", true);
		device->setProperty("DisplayIntegrated", true);
		if (gPair ? __atomic_load_n(&gPairReady, __ATOMIC_ACQUIRE) != 0 : gTouchDisplay[0] != 0) {
			device->setProperty("displayUUID", gTouchDisplay);
			device->setProperty("kUSBContainerID", gTouchDisplay);
		}
		if (!device->attach(parent)) {
			step = 5;
		} else if (!device->start(parent)) {
			device->detach(parent);
			step = 6;
		}
	}
	if (step) {
		OSSafeReleaseNULL(device);
		IOLog("icehid: stylus not started (step %d)\n", step);
		return;
	}
	__atomic_store_n(&gPen, device, __ATOMIC_RELEASE);   // held for the life of the system
	IOLog("icehid: stylus started: product %#x, %u-byte descriptor, registry ID %#llx, personality %s, displayUUID %s\n",
	    kPenProductId, (unsigned)sizeof(kPenDescriptor), device->getRegistryEntryID(), personality ? "added" : "NOT added",
	    gTouchDisplay[0] ? gTouchDisplay : "NOT set");
	if (gPair) {
		pairApply();
	}
	if (gPenTest) {
		thread_t thread = nullptr;
		if (kernel_thread_start(penTestThread, nullptr, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
}

// w4-sensors: the motion sensor (icehid_sns=1), beside the keyboard and independent of the touch screen's two devices. A
// failure here leaves the keyboard as it is.
void
startSensor(void)
{
	const bool personality = addPersonality(kVendorId, kSensorProductId);
	IOService *device = native_iceland_hid_allocate_sensor();
	IOService *parent = IOService::getResourceService();
	int step = 0;
	if (!device || !device->metaCast("IOHIDDevice") || !device->init(nullptr) || !parent) {
		step = 4;
	} else {
		device->setProperty("Built-In", true);
		if (!device->attach(parent)) {
			step = 5;
		} else if (!device->start(parent)) {
			device->detach(parent);
			step = 6;
		}
	}
	if (step) {
		OSSafeReleaseNULL(device);
		IOLog("icehid: motion sensor not started (step %d)\n", step);
		return;
	}
	__atomic_store_n(&gSensor, device, __ATOMIC_RELEASE);   // held for the life of the system
	IOLog("icehid: motion sensor started: product %#x, %u-byte descriptor, registry ID %#llx, personality %s\n", kSensorProductId,
	    (unsigned)sizeof(kSensorDescriptor), device->getRegistryEntryID(), personality ? "added" : "NOT added");
	if (gSensorTest) {
		thread_t thread = nullptr;
		if (kernel_thread_start(sensorTestThread, nullptr, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
}

void
worker(void *, wait_result_t)
{
	native_wait_for_launchd("icehid");
	const OSReturn loaded = OSKextLoadKextWithIdentifier("com.apple.iokit.IOHIDFamily");
	if (loaded != kOSReturnSuccess && loaded != kOSKextReturnStartStopError) {
		IOLog("icehid: IOHIDFamily not loaded (%#x)\n", loaded);
		fail(1, "the family kext");
	}
	void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
	if (!handle) {
		fail(2, "preModLoad");
	}
	native_iceland_hid_static_init();
	const OSReturn meta = OSMetaClass::postModLoad(handle);
	if (meta) {
		IOLog("icehid: postModLoad %#x\n", meta);
		fail(3, "the metaclass");
	}
	if (OSDictionary *matching = IOService::serviceMatching("IOHIDEventService")) {
		gPublished = IOService::addMatchingNotification(gIOFirstPublishNotification, matching, eventServicePublished, nullptr, nullptr);
		matching->release();
	}
	const bool personality = addPersonality(keyboardVendorId(), kProductId);   // the device's own pair (IcelandHidReports.h)
	IOService *device = native_iceland_hid_allocate();
	IOService *parent = IOService::getResourceService();
	if (!device || !device->metaCast("IOHIDDevice") || !device->init(nullptr) || !parent) {
		OSSafeReleaseNULL(device);
		fail(4, "the device object");
	}
	device->setProperty("Built-In", true);          // kIOHIDBuiltInKey, as piano sets it
	if (!device->attach(parent)) {
		device->release();
		fail(5, "attach");
	}
	if (!device->start(parent)) {
		device->detach(parent);
		device->release();
		fail(6, "IOHIDDevice::start");
	}
	gDevice = device;                                // held for the life of the system
	thread_t thread = nullptr;
	if (kernel_thread_start(hidThread, nullptr, &thread) != KERN_SUCCESS) {
		fail(7, "the report thread");
	}
	thread_deallocate(thread);
	gStage = 10;
	__atomic_store_n(&gOpen, true, __ATOMIC_RELEASE);
	iceland_pogo_probe();
	IOLog("icehid: keyboard started: vendor %#x product %#x, %u-byte descriptor, registry ID %#llx, IOHIDEventDriver personality "
	    "%s; hold %u ms, power key %s\n", keyboardVendorId(), kProductId, (unsigned)sizeof(kDescriptor), device->getRegistryEntryID(),
	    personality ? "added" : "NOT added", gHoldMs, gPower == 1 ? "consumer Power" : gPower == 2 ? "short = lock, long = dialog" :
	    gPower == 3 ? "short = displays to sleep, long = dialog" : gPower == 4 ? "short = lock + light off / light on, long = dialog" :
	    gPower == 5 ? "tap = display sleep / wake (root domain user active), long = logged only" : "left out");
	if (gPower >= 2 || gBlKeys) {
		IOLog("icehid: power key long press %u ms, dialog shortcut %u; brightness keys %s; tap %s\n", gPowerLongMs, gPowerDialog,
		    gBlKeys ? "step the backlight (icebl_keys=1)" : "off",
		    gPower != 5 ? "n/a" : gPowerLock ? "types the lock chord (icehid_power_lock=1)" : "only darkens (icehid_power_lock=0)");
	}
	{
		/* render1 r4g: icegst=1 (from 480 s) or icegst=<s> (from s seconds after boot, 2..3600): the gesture player */
		uint32_t gst = 0;
		if (PE_parse_boot_argn("icegst", &gst, sizeof(gst)) && gst != 0) {
			const uint32_t from = gst == 1 ? 480 : gst < 3600 ? gst : 3600;
			if (kernel_thread_start(gestureThread, (void *)(uintptr_t)from, &thread) == KERN_SUCCESS) {
				thread_deallocate(thread);
			}
		}
	}
	if (gTest) {
		if (kernel_thread_start(testThread, nullptr, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
	// The touch screen is one device or the other, never both (the owner's rule): the digitizer with icetouch_dig=1, else the
	// pointer when it is asked for.
	if (gDig) {
		IOLog("icehid: touch as digitizer (pointer off): icetouch_dig=1\n");
		startTouch();
		if (gPenOn) {	// S18-PEN: the stylus beside it (icepen=1, built in; icepen=0 turns it off)
			startPen();
		}
		if (gMtpOn) {	// HM-15: the trackpad beside it (icetouch_mtp=1, built in; icetouch_mtp=0 turns it off)
			startMtp();
		}
	} else if (gPtr) {
		IOLog("icehid: touch as pointer (digitizer off): no icetouch_dig=1\n");
		startPointer();
	}
	// w4-sensors: the motion sensor, a device of its own (no touch screen is involved: it is the Hub's accelerometer)
	if (gSns) {
		IOLog("icehid: motion sensor on: icehid_sns=1\n");
		startSensor();
	}
	thread_terminate(current_thread());
}
}  // namespace

// ---- the entry points -------------------------------------------------------------------------------------------------------
// One command line (NUL-terminated, without any prefix). Any thread that may take a mutex; not from interrupt context.
void
iceland_hid_line(const char *line)
{
	if (!line || !__atomic_load_n(&gOpen, __ATOMIC_ACQUIRE)) {
		return;
	}
	IOLockLock(gLock);
	if (gHead - gTail >= kRingLines) {
		gC.dropped++;
	} else {
		strlcpy(gRing[gHead % kRingLines], line, kLineBytes);
		gHead++;
	}
	IOLockWakeup(gLock, &gRing, true);
	IOLockUnlock(gLock);
}

// The lines' source went away (DTR off, a bus reset): what the commands hold is released.
void
iceland_hid_port_closed(void)
{
	if (!__atomic_load_n(&gOpen, __ATOMIC_ACQUIRE)) {
		return;
	}
	IOLockLock(gLock);
	gReleaseWanted = true;
	IOLockWakeup(gLock, &gRing, true);
	IOLockUnlock(gLock);
}

extern "C" void hakios_ui_kick(uint64_t before);   /* bsd/dev/hakios_iceland_cpu.c (KERNPERF #6 below; also declared by iceland_hid_touch) */

// A side key changed (bsd/dev/hakios_iceland_buttons.c's thread): button is sys/redwood_input.h's REDWOOD_BUTTON_*.
void
iceland_hid_button(uint32_t button, int pressed)
{
	/* KERNPERF #6: a side key is HID activity like a key report (fuxi wakes its governor on its button
	 * events): run the CPU governor's tick at once (hakios_ui_kick's want-gating and throttle apply;
	 * before=0 skips the throttle -- a button press/release is discrete, not a report stream). */
	hakios_ui_kick(0);
	if (button < kButtonPower || button > kButtonVolumeDown || !__atomic_load_n(&gOpen, __ATOMIC_ACQUIRE)) {
		return;
	}
	IOLockLock(gLock);
	gC.buttonEvents++;
	if (button == kButtonPower && !gPower) {
		gC.powerMasked++;
	} else {
		gButtons = pressed ? gButtons | 1u << button : gButtons & ~(1u << button);
		IOLockWakeup(gLock, &gRing, true);
	}
	IOLockUnlock(gLock);
}

// The pointer (the touch screen's thread, the self-test): buttons bit 0 left, x and y in 0..0x7fff over the display. As a
// line of the ring, so reports keep their order with everything else; returns at once without a pointer device.
void
iceland_hid_pointer(uint32_t buttons, uint32_t x, uint32_t y)
{
	if (!__atomic_load_n(&gPointer, __ATOMIC_ACQUIRE)) {
		return;
	}
	char line[kLineBytes];
	const uint32_t max = icelandhid::kPointerMax;
	snprintf(line, sizeof(line), "A %x %x %x", buttons & 7, x > max ? max : x, y > max ? max : y);
	iceland_hid_line(line);
}

// The digitizer (the touch screen's thread, the self-test): one report's finger set. Bit n of mask = slot n (0..9) is down,
// at xs[n], ys[n] in 0..0x7fff over the display. Queued for the report thread; returns at once without a digitizer device.
// When the ring is full the newest frame is replaced: the last state always arrives, so no finger stays down.
// ELD1 (30 Nov): every finger-down frame that reaches macOS -- the digitizer's and the gesture player's -- stamps
// hakios_ui_htouch_at (bsd/dev/hakios_iceland_cpu.c), which the elden-route touch rules read beside hakios_ui_touch_at.
// hakios_ui_touch_at itself stays the real digitizer's alone: the player stops on a change of it.
extern "C" volatile uint64_t hakios_ui_htouch_at;
// WS1 (01 Dec), iceramp=1 (bsd/dev/hakios_iceland_cpu.c): the first finger-down frame after a quiet spell runs the CPU governor's
// and the GPU DCVS's tick at once (nothing without the word)
extern "C" void hakios_ui_kick(uint64_t before);
// FPAC (06 Dec), icetouchlat (osfmk/arm64/hakios_touchlat.c; built in, icetouchlat=0 turns it off): each frame's finger set
// and its lowest finger's place, for the stamp of a touch's first moving frame
extern "C" void hakios_tl_touch(uint32_t mask, uint32_t x, uint32_t y);

void
iceland_hid_touch(uint32_t mask, const uint16_t *xs, const uint16_t *ys)
{
	if (!__atomic_load_n(&gTouch, __ATOMIC_ACQUIRE) || !__atomic_load_n(&gOpen, __ATOMIC_ACQUIRE) || !xs || !ys) {
		return;
	}
	if (mask != 0) {
		const uint64_t before = hakios_ui_htouch_at;
		hakios_ui_htouch_at = mach_absolute_time();
		hakios_ui_kick(before);          // WS1 iceramp=1 (returns at once without it)
	}
	TouchFrame frame = {};
	frame.mask = uint16_t(mask & ((1u << icelandhid::kTouchFingers) - 1));
	for (unsigned slot = 0; slot < icelandhid::kTouchFingers; slot++) {
		if (frame.mask & 1u << slot) {
			frame.x[slot] = xs[slot];
			frame.y[slot] = ys[slot];
		}
	}
	{
		const unsigned low = frame.mask ? unsigned(__builtin_ctz(frame.mask)) : 0;
		hakios_tl_touch(frame.mask, frame.x[low], frame.y[low]);          // FPAC icetouchlat
	}
	IOLockLock(gLock);
	gC.touchFrames++;
	if (gTouchHead - gTouchTail >= kTouchRing) {
		gC.touchOverrun++;
		gTouchRing[(gTouchHead - 1) % kTouchRing] = frame;
	} else {
		gTouchRing[gTouchHead % kTouchRing] = frame;
		gTouchHead++;
	}
	IOLockWakeup(gLock, &gRing, true);
	IOLockUnlock(gLock);
}

// The motion sensor (bsd/dev/hakios_iceland_sensors.c's pump thread, at the hub's rate, and the self-test): one accelerometer
// sample in mm/s2 (the gsensor's units) and which edge of the Pad is up (kern.iceorient: -1 not known yet, 0..3). Queued for
// the report thread; returns at once without a motion sensor device. When the ring is full the newest sample is replaced: the
// last reading is the one that counts.
void
iceland_hid_sensor(int ax_mm, int ay_mm, int az_mm, int orient)
{
	if (!__atomic_load_n(&gSensor, __ATOMIC_ACQUIRE) || !__atomic_load_n(&gOpen, __ATOMIC_ACQUIRE)) {
		return;
	}
	SensorFrame sample = {ax_mm, ay_mm, az_mm, orient};
	IOLockLock(gLock);
	gC.sensorSamples++;
	if (gSensorHead - gSensorTail >= kSensorRing) {
		gC.sensorOverrun++;
		gSensorRing[(gSensorHead - 1) % kSensorRing] = sample;
	} else {
		gSensorRing[gSensorHead % kSensorRing] = sample;
		gSensorHead++;
	}
	IOLockWakeup(gLock, &gRing, true);
	IOLockUnlock(gLock);
}

// The stylus (the touch screen's thread, bsd/dev/hakios_iceland_touch.c's pen block, and the self-test): one sample. flags: bit 0
// tip, bit 1 barrel, bit 2 in range, bit 3 second barrel (0 = the pen left); x, y in 0..0x7fff over the display; pressure
// 0..16384; the tilts in degrees (-60..60). Queued for the report thread; returns at once without a stylus device. When the ring
// is full the newest sample is replaced: the last state always arrives.
void
iceland_hid_pen(uint32_t flags, uint32_t x, uint32_t y, uint32_t pressure, int32_t tilt_x, int32_t tilt_y)
{
	if (!__atomic_load_n(&gPen, __ATOMIC_ACQUIRE) || !__atomic_load_n(&gOpen, __ATOMIC_ACQUIRE)) {
		return;
	}
	const auto tilt = [](int32_t v) {
		    return int8_t(v < -icelandhid::kPenTiltMax ? -icelandhid::kPenTiltMax : v > icelandhid::kPenTiltMax ? icelandhid::kPenTiltMax : v);
	    };
	PenFrame frame = {};
	frame.flags = uint8_t(flags & 0xf);
	frame.x = uint16_t(x > icelandhid::kPenMax ? icelandhid::kPenMax : x);
	frame.y = uint16_t(y > icelandhid::kPenMax ? icelandhid::kPenMax : y);
	frame.pressure = uint16_t(pressure > icelandhid::kPenPressureMax ? icelandhid::kPenPressureMax : pressure);
	frame.tx = tilt(tilt_x);
	frame.ty = tilt(tilt_y);
	IOLockLock(gLock);
	gC.penFrames++;
	if (gPenHead - gPenTail >= kPenRing) {
		gC.penOverrun++;
		gPenRing[(gPenHead - 1) % kPenRing] = frame;
	} else {
		gPenRing[gPenHead % kPenRing] = frame;
		gPenHead++;
	}
	IOLockWakeup(gLock, &gRing, true);
	IOLockUnlock(gLock);
}

// macOS wrote the keyboard's LED report (NativeIcelandHid::setReport, in the writer's context)
void
native_iceland_hid_led_observed(uint32_t leds, uint32_t bytes)
{
	gC.leds = gC.leds + 1;
	gC.lastLeds = leds;
	if (gC.leds <= 8) {
		char name[20] = {};
		proc_selfname(name, sizeof(name));
		IOLog("icehid: LED report %u from %s: %u bytes, LEDs %02x (Caps Lock %s)\n", gC.leds, name, bytes, leds,
		    leds & 2 ? "on" : "off");
	}
}

// The board entry (IOKitBSDInit, after IOBSD is published)
void
native_iceland_hid_probe(void)
{
	unsigned enabled = 0;
	if (!PE_parse_boot_argn("icehid", &enabled, sizeof(enabled)) || enabled != 1) {
		return;
	}
	PE_parse_boot_argn("icehid_hold", &gHoldMs, sizeof(gHoldMs));
	PE_parse_boot_argn("icehid_power", &gPower, sizeof(gPower));
	PE_parse_boot_argn("icehid_test", &gTest, sizeof(gTest));
	if (gTest > 8) {
		gTest = 8;
	}
	/* w3-keys */
	if (gPower > 5) {
		gPower = 0;
	}
	PE_parse_boot_argn("icehid_test_hold", &gTestHoldMs, sizeof(gTestHoldMs));
	gTestHoldMs = gTestHoldMs < 1000 ? 1000 : gTestHoldMs > 300000 ? 300000 : gTestHoldMs;
	PE_parse_boot_argn("icehid_power_long", &gPowerLongMs, sizeof(gPowerLongMs));
	gPowerLongMs = gPowerLongMs < 400 ? 400 : gPowerLongMs > 5000 ? 5000 : gPowerLongMs;
	PE_parse_boot_argn("icehid_power_dialog", &gPowerDialog, sizeof(gPowerDialog));
	PE_parse_boot_argn("icehid_power_lock", &gPowerLock, sizeof(gPowerLock));
	gPowerLock = gPowerLock != 0;
	PE_parse_boot_argn("icebl_keys", &gBlKeys, sizeof(gBlKeys));
	gBlKeys = gBlKeys == 1;
	/* input step 3: the pointer device, asked for by name or by the touch screen's reports (icetouch=3) */
	unsigned touch = 0;
	PE_parse_boot_argn("icehid_ptr", &gPtr, sizeof(gPtr));
	if (PE_parse_boot_argn("icetouch", &touch, sizeof(touch)) && touch >= 3) {
		gPtr = 1;
	}
	PE_parse_boot_argn("icehid_ptr_test", &gPtrTest, sizeof(gPtrTest));
	if (gPtrTest > 8) {
		gPtrTest = 8;
	}
	/* input step 4: the digitizer in the pointer's place (icetouch_dig=1): then no pointer device at all */
	PE_parse_boot_argn("icetouch_dig", &gDig, sizeof(gDig));
	gDig = gDig == 1;
	PE_parse_boot_argn("icetouch_pair", &gPair, sizeof(gPair));   // UP-touchpair: default 0 (the bounded wait), not built in
	gPair = gPair == 1 && gDig;
	PE_parse_boot_argn("icetouch_mtp", &gMtpOn, sizeof(gMtpOn));	// HM-15: default 0 here; the built-in boot string sets 1
	gMtpOn = gMtpOn != 0;
	if (gDig) {
		gPtr = 0;
		gPtrTest = 0;
	}
	PE_parse_boot_argn("icehid_touch_test", &gTouchTest, sizeof(gTouchTest));
	if (gTouchTest > 8) {
		gTouchTest = 8;
	}
	PE_parse_boot_argn("icehid_touch_wait", &gTouchWait, sizeof(gTouchWait));
	gTouchWait = gTouchWait > 900 ? 900 : gTouchWait;
	PE_parse_boot_argn("icehid_touch_delay", &gTouchDelay, sizeof(gTouchDelay));
	gTouchDelay = gTouchDelay > 900 ? 900 : gTouchDelay;
	PE_parse_boot_argn("icehid_touch_gap", &gTouchGap, sizeof(gTouchGap));
	gTouchGap = gTouchGap < 5 ? 5 : gTouchGap > 600 ? 600 : gTouchGap;
	/* S18-PEN: the stylus beside the digitizer (icepen=1, built in; only with icetouch_dig=1) and its self-test */
	PE_parse_boot_argn("icepen", &gPenOn, sizeof(gPenOn));
	gPenOn = gPenOn == 1 && gDig;
	PE_parse_boot_argn("icehid_pen_test", &gPenTest, sizeof(gPenTest));
	if (gPenTest > 8) {
		gPenTest = 8;
	}
	PE_parse_boot_argn("icehid_pen_wait", &gPenWait, sizeof(gPenWait));
	gPenWait = gPenWait > 900 ? 900 : gPenWait;
	/* w4-sensors: the motion sensor beside the keyboard (icehid_sns=1); laneD: also on with the sensor share's umbrella id */
	if (!PE_parse_boot_argn("icehid_sns", &gSns, sizeof(gSns))) {
		gSns = PE_iceland_laned('2') ? 1 : 0;
	}
	gSns = gSns == 1;
	PE_parse_boot_argn("icehid_sns_test", &gSensorTest, sizeof(gSensorTest));
	if (gSensorTest > 8) {
		gSensorTest = 8;
	}
	PE_parse_boot_argn("icehid_sns_wait", &gSensorWait, sizeof(gSensorWait));
	gSensorWait = gSensorWait > 900 ? 900 : gSensorWait;
	gLock = IOLockAlloc();
	gRing = static_cast<char(*)[kLineBytes]>(IOMallocZeroData(kRingLines * kLineBytes));
	gTouchRing = static_cast<TouchFrame *>(IOMallocZeroData(kTouchRing * sizeof(TouchFrame)));
	gSensorRing = static_cast<SensorFrame *>(IOMallocZeroData(kSensorRing * sizeof(SensorFrame)));
	gPenRing = static_cast<PenFrame *>(IOMallocZeroData(kPenRing * sizeof(PenFrame)));
	thread_t thread = nullptr;
	if (!gLock || !gRing || !gTouchRing || !gSensorRing || !gPenRing) {
		gStage = -8;
	} else if (kernel_thread_start(worker, nullptr, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		gStage = -9;
	}
}

#endif /* XNU_TARGET_OS_OSX */

// Wave 7.25: magnetic pogo keyboard + trackpad callbacks (opt-in pogo-kbd=4, takasugl via UniXNU/UniXNU-iceland PR #2).
extern "C" bool iceland_swipe_ready(void) { return false; }
extern "C" void iceland_swipe_send(uint32_t value) { (void)value; }

extern "C" int
iceland_pogo_report(const uint8_t *keys)
{
	if (!gDevice || !__atomic_load_n(&gOpen, __ATOMIC_ACQUIRE)) {
		return -1;
	}
	uint8_t report[icelandhid::kKeyboardReportBytes] = {icelandhid::kReportKeyboard};
	memcpy(report + 1, keys, 8);
	return native_iceland_hid_send(gDevice, report, sizeof(report)) == kIOReturnSuccess ? 0 : -1;
}

extern "C" int
iceland_pogo_consumer(uint8_t bits)
{
	if (!gDevice || !__atomic_load_n(&gOpen, __ATOMIC_ACQUIRE)) {
		return -1;
	}
	static const struct { uint8_t mask; uint16_t usage; } kMap[] = {
		{ 4u, 0x00e9u },   /* Volume Up */
		{ 8u, 0x00eau },   /* Volume Down */
		{ 16u, 0x00e2u },  /* Mute */
		{ 32u, 0x00cdu },  /* Play/Pause */
		{ 64u, 0x00b5u },  /* Scan Next Track */
		{ 128u, 0x00b6u }, /* Scan Previous Track */
	};
	uint8_t report[icelandhid::kConsumerReportBytes] = {icelandhid::kReportConsumer};
	unsigned slot = 0;
	for (unsigned i = 0; i < sizeof(kMap) / sizeof(kMap[0]) && slot < icelandhid::kConsumerSlots; ++i) {
		if (bits & kMap[i].mask) {
			report[1 + slot * 2] = uint8_t(kMap[i].usage & 0xffu);
			report[2 + slot * 2] = uint8_t(kMap[i].usage >> 8);
			++slot;
		}
	}
	return native_iceland_hid_send(gDevice, report, sizeof(report)) == kIOReturnSuccess ? 0 : -1;
}

extern "C" int
iceland_pogo_pointer(const uint8_t *report)
{
	if (!gDevice || !__atomic_load_n(&gOpen, __ATOMIC_ACQUIRE)) {
		return -1;
	}
	return native_iceland_hid_send(gDevice, report, 6) == kIOReturnSuccess ? 0 : -1;
}

/* W733: Native MTCompactV7 Apple Trackpad gesture feed for Pogo Cover touchpad */
static icelandmtp::State gPogoMtpState;
static uint32_t gPogoMtpReports;

extern "C" bool
iceland_mtp_active(void)
{
	return gMtpOn != 0 && __atomic_load_n(&gMtp, __ATOMIC_ACQUIRE) != nullptr;
}

extern "C" void
iceland_mtp_feed(uint16_t mask, const uint16_t x[10], const uint16_t y[10])
{
	IOService *mtp = __atomic_load_n(&gMtp, __ATOMIC_ACQUIRE);
	if (!mtp || gMtpOn == 0) {
		return;
	}
	const uint16_t zeros[10] = {};
	const uint16_t *px = x ? x : zeros;
	const uint16_t *py = y ? y : zeros;
	uint8_t out[2][icelandmtp::kReportMax];
	uint32_t len[2] = {};
	unsigned reports = 0;
	if (gLock) {
		IOLockLock(gLock);
	}
	reports = icelandmtp::frame(gPogoMtpState, mask, px, py, (uint32_t)nowMs(), out, len);
	if (gLock) {
		IOLockUnlock(gLock);
	}
	for (unsigned i = 0; i < reports; i++) {
		(void)native_iceland_hid_send(mtp, out[i], len[i]);
		if (++gPogoMtpReports <= 3) {
			IOLog("icehid: pogo mtp report %u: %u bytes, mask %#x\n", gPogoMtpReports, len[i], (unsigned)mask);
		}
	}
}
extern "C" void iceland_touch_sleep(bool entering) { (void)entering; }
