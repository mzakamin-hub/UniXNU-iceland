// SPDX-License-Identifier: BSD-2-Clause-Patent
// CH2 item 2 (30 Nov 2026): the 26C5035r collection's IOWatchdog (com.apple.driver.AppleARMWatchdogTimer) as our kernel sees it.
// The declaration is UniXNU-caihong 9977d5de scripts/build_pad_watchdog.py:60-75 (the header it generates for its PadWatchdog),
// checked against our own fixture (build/runs/ch2/scripts/g01-wdt-fixture.py, made the way UniXNU-sheng c8f92b2
// scripts/gen-board-abi.py makes its fixtures): 276 slots (IOService's 272 + enableWatchdog 0xe2f7, disableWatchdog 0x59b4,
// extendWatchdog 0x7d00, publishProperties 0xb78a: each the discriminator of its own mangled name), the instance 0xf8 bytes,
// IOService slots the original overrides 0 / 1 (destructors), 7 (getMetaClass), 191 (stop), 244 (newUserClient).
// gen_bindings.py checks the compiled vtable slot by slot against that fixture.
#pragma once
#include <IOKit/IOService.h>

class IOWatchdog : public IOService {
	OSDeclareAbstractStructors(IOWatchdog)
	unsigned char originalPrivate[0xf8 - sizeof(IOService)];

public:
	bool start(IOService *, unsigned long long, unsigned long long);
	void stop(IOService *) override;
	IOReturn newUserClient(task_t, void *, UInt32, OSDictionary *, IOUserClient **) override;
	virtual void enableWatchdog() = 0;
	virtual void disableWatchdog() = 0;
	virtual void extendWatchdog() = 0;
	virtual void publishProperties();
};

static_assert(sizeof(IOWatchdog) == 0xf8, "the original IOWatchdog's instance size (26C5035r)");
