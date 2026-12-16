/*
 * iceland w3-power, boot-arg thermal-level=1 (macOS, needs the governor: icecpu=5): the CPU temperatures as macOS's thermal
 * pressure level.
 *
 * Without it macOS has no thermal input on the Pad: the level stays nominal while the governor lowers the clusters at 90 C.
 * thermalmonitord (26C5035r) does not compute a level: it opens IOServiceMatching("AppleSMCSensorDispatcher") with type 0, asks
 * selector 0 (one scalar out: the number of keys) and selector 1 (60 bytes: fifteen 32-bit key codes, the first character in the
 * top byte), then once a second selector 2 (60 bytes: the values in the order of the codes), and posts the value of key 'mTPL'
 * as kOSThermalNotificationPressureLevelName (com.apple.system.thermalpressurelevel) when it changes: 0 nominal, 1 moderate,
 * 2 heavy, 3 trapping, 4 sleeping. Selector 3 (88 bytes in) is a write request with no caller in this build. The user client
 * refuses a task without the boolean entitlement com.apple.private.smcsensor.user-access, as Apple's does. Those are the facts
 * lenzhang's UniXNU-sheng found and wrote down (github.com/lenzhang/UniXNU-sheng 6880068 package/ThermalLevel.h:6-25,
 * BSD-2-Clause-Patent); this file follows its design (package/ThermalLevel.cpp: the service and the user client with Apple's
 * class names, selectors 0-3, the level from trip points with hysteresis) and is written here.
 *
 * Apple's class lives in com.apple.driver.AppleSMC, which is not in this kernel's collection (only ApplePMGR of that family), so
 * the names are free; the classes are always registered and the service is published only with thermal-level=1. AppleSMC itself
 * is not published: thermalmonitord logs that it cannot reach the SMC for its other keys and goes on (sheng's finding).
 *
 * The level: the hottest CPU sensor of each domain from the governor's 100 ms check (bsd/dev/hakios_iceland_cpu.c,
 * hakios_iceland_cpu_temp_deci: tsens1 / tsens3 as Linux's DT names them) and, as a third input, the hottest of the rest of
 * the SoC (hakios_iceland_tsens_soc_deci: the cache, QMX, NSP, GPU, DDR, modem, camera and video sensors, tsens0 / 2 / 4 / 5 /
 * 6, read with icetsens / icecpu_trips / icegpu_thermal / thermal-level). An input's level is the number of trips it crossed,
 * moderate at 90 C, heavy at 105 C, trapping at 112 C, each kept until the reading is 5 C below it
 * (4 C at trapping: DT alert1 hysteresis 4000 mC, flat.dts:8218-8220); the level is the
 * highest of the three. These are this board's trips, not sheng's (SM8550: 90 / 95 / 110): 90 C is where the governor
 * starts lowering the cap (hakios_iceland_cpu.c CAPSTART_DECI), 105 C and 112 C are the kaanapali DT's cpu alert0/alert1
 * passive trips (105000 / 112000 millidegrees), the same table as that file's ice_die_trip / ice_die_hyst, whose die
 * input is this same hottest-of-domains-and-rest reading. A fourth input, the shell level
 * (hakios_iceland_shell_level: the battery gauge's temperature now, its own 41 / 45 / 51 C trips in
 * bsd/dev/hakios_iceland_cpu.c), counts as it is. An input without a reading counts as nominal. Computed at most twice a
 * second (the daemon asks once a second). Lines "icethermal: ...": the publish, the first open, every change of level (at
 * most 100), refused opens.
 *
 * G3 (surv10 rank 3, 12 Dec), icepm_lpm=1 (built in; icepm_lpm=0 never registers): this file also registers for
 * IOPMrootDomain's LowPowerMode PM setting (Sheng PR #183 ShengPowerPolicy method, BSD-2-Clause-Patent, written
 * here: an IOPM setting controller whose value the board governors read) and stores powerd's value in hakios_pm_lpm
 * (bsd/dev/hakios_iceland_cpu.c), which ceilings both CPU domains and the GPU DCVS while it is 1 ("icepm_lpm: lpm
 * on, ..."). No kIOPMSettingLowPowerModeKey macro exists in this tree: the string "LowPowerMode" is the key, as
 * IOPM.h's setting macros are strings. The root domain relays it only because IOPMrootDomain::start's settings
 * list carries it (iokit/Kernel/IOPMrootDomain.cpp, G3).
 */
#if defined(XNU_TARGET_OS_OSX)
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/pwr_mgt/RootDomain.h>	/* G3 icepm_lpm: IOPMrootDomain::registerPMSettingController */
#include <libkern/c++/OSBoolean.h>	/* G3 icepm_lpm */
#include <libkern/c++/OSNumber.h>	/* G3 icepm_lpm */
#include <libkern/c++/OSSymbol.h>	/* G3 icepm_lpm: the "LowPowerMode" key */
#include <kern/clock.h>
#include <kern/thread_call.h>	/* icepm_lpm_test */
#include <IOKit/pwr_mgt/IOPM.h>	/* S16 K4 PT-03: kIOPMThermalLevelWarningKey, kIOPMCPUPowerLimitsKey */
#include <libkern/c++/OSDictionary.h>	/* S16 K4 PT-03 */
#include <pexpert/pexpert.h>

extern "C" {
int32_t hakios_iceland_cpu_temp_deci(unsigned domain);   /* tenths of a degree; -1000: no reading */
uint32_t hakios_iceland_cpu_temp_checks(void);           /* CHK TH1: readings stored so far */
int hakios_chk_word(const char *name, unsigned int bit); /* CHK: pexpert/arm/pe_builtin_args.c */
int32_t hakios_iceland_tsens_soc_deci(void);             /* ... the rest of the SoC (tsens0/2/4/5/6); -1000: no reading */
uint32_t hakios_iceland_shell_level(void);               /* 0..3 = nominal..trapping; 0 without a reading */
uint32_t hakios_iceland_thermal_arg(const char *name, uint32_t bundle);   /* w5-thermal: icethermal=1's bundle */
int hakios_iceland_thermal_level_publish(void);
extern volatile uint32_t hakios_pm_lpm;                    /* G3 icepm_lpm (bsd/dev/hakios_iceland_cpu.c) */
extern volatile uint32_t hakios_iceland_iopm_warn, hakios_iceland_iopm_pct;   /* S16 K4 PT-03 icethermal_iopm (the governor's state) */
uint32_t hakios_iceland_lpm_cpu_mhz(uint32_t d);           /* G3 icepm_lpm: a domain's LPM ceiling in MHz */
uint32_t hakios_iceland_lpm_gpu_mhz(void);                 /* G3 icepm_lpm: the GPU LPM ceiling in MHz */
IOReturn hakios_iceland_lpm_inject(bool on);               /* icepm_lpm_test=1: IOPMrootDomain.cpp */
}

namespace {
constexpr unsigned kSlots = 15, kArrayBytes = 4 * kSlots, kWriteBytes = 88, kSelectors = 4;
constexpr uint32_t kKeyMTPL = 0x6d54504cu;              /* 'mTPL' */
constexpr const char *kEntitlement = "com.apple.private.smcsensor.user-access";
constexpr int32_t kTripDeci[3] = {900, 1050, 1120}, kHystDeci[3] = {50, 50, 40};   /* kern-clean11: kaanapali DT alert0/alert1 + governor cap (see header), as hakios_iceland_cpu.c ice_die_trip/ice_die_hyst; was sheng's SM8550 trips */
constexpr unsigned kInputs = 3;         /* the two CPU domains and the rest of the SoC */
const char *const kLevelName[5] = {"nominal", "moderate", "heavy", "trapping", "sleeping"};

IOLock *gLock;
uint8_t gCrossed[kInputs], gLevel;
uint64_t gLastAbs, gMinAbs;
uint32_t gChanges, gOpens, gRefused, gReads, gWrites, gUnsupported;

/* with gLock held */
unsigned
currentLevel()
{
	const uint64_t now = mach_absolute_time();

	if (gLastAbs != 0 && now - gLastAbs < gMinAbs) {
		return gLevel;
	}
	gLastAbs = now;
	int32_t deci[kInputs];
	unsigned level = 0;
	/*
	 * CHK TH1, boot-arg icetherm_stale=1 (default 0: as before): the governor's two domain readings count as no reading once
	 * the governor has stored none for 3 rounds in a row (its thread stopped: a stale hot value would hold the level up, a
	 * stale cool one hide heat behind the live inputs only), as UniXNU-caihong 9977d5de package/PadThermalLevel.cpp:94-113
	 * (kStaleRounds 3, BSD-2-Clause-Patent). The rest of the SoC and the shell are read live and stay. A line at each change.
	 */
	static int staleOn = -1;
	static uint32_t lastChecks, sameRounds;
	if (staleOn < 0) {
		staleOn = hakios_chk_word("icetherm_stale", 0x200);
	}
	bool stale = false;
	if (staleOn == 1) {
		const uint32_t checks = hakios_iceland_cpu_temp_checks();
		const uint32_t was = sameRounds;
		sameRounds = checks == lastChecks ? (sameRounds < 3 ? sameRounds + 1 : 3) : 0;
		lastChecks = checks;
		stale = sameRounds >= 3;
		if ((was >= 3) != stale) {
			IOLog("icethermal: icetherm_stale=1: the governor's readings %s (%u stored)\n", stale ? "STALE: left out" : "fresh again", checks);
		}
	}

	for (unsigned d = 0; d < kInputs; d++) {
		deci[d] = d < 2 ? (stale ? -1000 : hakios_iceland_cpu_temp_deci(d)) : hakios_iceland_tsens_soc_deci();
		unsigned crossed = 0;

		if (deci[d] > -1000) {
			for (unsigned t = 0; t < 3; t++) {
				const int32_t at = gCrossed[d] > t ? kTripDeci[t] - kHystDeci[t] : kTripDeci[t];

				if (deci[d] < at) {
					break;
				}
				crossed = t + 1;
			}
		}
		gCrossed[d] = (uint8_t)crossed;
		level = crossed > level ? crossed : level;
	}
	const uint32_t shell = hakios_iceland_shell_level();      /* the fourth input: its own level, as it is */

	level = shell > level ? shell : level;
	if (level != gLevel) {
		const int32_t soc = deci[kInputs - 1] > -1000 ? deci[kInputs - 1] : 0;   /* (0.0 when there is no reading) */

		if (gChanges++ < 100) {
			IOLog("icethermal: level %u (%s) from %u (d0 %d.%d C, d1 %d.%d C, soc %d.%d C, shell level %u)\n", level,
			    kLevelName[level], gLevel, deci[0] / 10, deci[0] < 0 ? 0 : deci[0] % 10, deci[1] / 10,
			    deci[1] < 0 ? 0 : deci[1] % 10, soc / 10, soc < 0 ? 0 : soc % 10, shell);
		}
		gLevel = (uint8_t)level;
	}
	return level;
}

/*
 * G3 (surv10 rank 3, 12 Dec), icepm_lpm=1 (built in; =0 never registers): macOS Low Power Mode, Sheng PR #183
 * ShengPowerPolicy method (BSD-2-Clause-Patent, written here). The value is powerd's "LowPowerMode" PM setting on
 * IOPMrootDomain (no kIOPMSettingLowPowerModeKey macro exists in this tree: the string is the key, as IOPM.h's
 * setting macros are strings); the root domain relays it because IOPMrootDomain::start's settings list carries it
 * (iokit/Kernel/IOPMrootDomain.cpp, G3). Stored in hakios_pm_lpm (bsd/dev/hakios_iceland_cpu.c), read by both
 * governors' ceilings; a line at each change.
 */
bool
lpmValue(OSObject *val)
{
	OSBoolean *b = OSDynamicCast(OSBoolean, val);
	OSNumber *n;

	if (b != nullptr) {
		return b->isTrue();
	}
	n = OSDynamicCast(OSNumber, val);
	return n != nullptr && n->unsigned32BitValue() != 0;
}

void
lpmApply(bool on)
{
	const uint32_t now = on ? 1 : 0;

	if (__atomic_load_n(&hakios_pm_lpm, __ATOMIC_RELAXED) == now) {
		return;
	}
	__atomic_store_n(&hakios_pm_lpm, now, __ATOMIC_RELEASE);
	if (on) {
		IOLog("icepm_lpm: lpm on, cpu d0 ceiling %u MHz d1 ceiling %u MHz gpu ceiling %u MHz\n", hakios_iceland_lpm_cpu_mhz(0),
		    hakios_iceland_lpm_cpu_mhz(1), hakios_iceland_lpm_gpu_mhz());
	} else {
		IOLog("icepm_lpm: lpm off\n");
	}
}

IOReturn
lpmChanged(OSObject *, const OSSymbol *, OSObject *val, uintptr_t)
{
	lpmApply(lpmValue(val));
	return kIOReturnSuccess;
}

/*
 * icepm_lpm_test=1 (NOT built in; default 0): sudo is not on the tablet and no sudoers file can go into the RAM image, so the
 * kernel sets the root domain's "LowPowerMode" PM setting itself: 60 s after the governor's publish (tick 5) on, held 30 s, then
 * off, through the root domain's own relay (hakios_iceland_lpm_inject -> setPMSetting -> lpmChanged), so the ceiling path runs
 * as with powerd's value. Lines "icepm_lpm: selftest on" / "icepm_lpm: selftest off" (and the setting's own "lpm on" / "lpm off").
 */
thread_call_t lpmTestCall;
unsigned lpmTestStage;

void
lpmTestAction(thread_call_param_t, thread_call_param_t)
{
	uint64_t deadline;

	if (lpmTestStage == 0) {
		lpmTestStage = 1;
		IOLog("icepm_lpm: selftest on (%#x)\n", hakios_iceland_lpm_inject(true));
		clock_interval_to_deadline(30, NSEC_PER_SEC, &deadline);
		thread_call_enter_delayed(lpmTestCall, deadline);
	} else if (lpmTestStage == 1) {
		lpmTestStage = 2;
		IOLog("icepm_lpm: selftest off (%#x)\n", hakios_iceland_lpm_inject(false));
	}
}

void
lpmRegister()
{
	static bool done;
	static OSObject *handle;                /* kept for the kernel's life: releasing it deregisters */
	uint32_t word = 1;
	IOPMrootDomain *root;
	const OSSymbol *csym;
	OSSymbol *sym;
	const OSSymbol *settings[2];
	IOReturn ret;

	if (done) {
		return;
	}
	done = true;                            /* once: the publish below is called once (the governor's tick 5) */
	if (PE_parse_boot_argn("icepm_lpm", &word, sizeof(word)) && word == 0) {
		return;                         /* icepm_lpm=0 on a line: never register, the governors never ceiling */
	}
	root = IOService::getPMRootDomain();
	csym = OSSymbol::withCString("LowPowerMode");
	sym = const_cast<OSSymbol *>(csym);        /* copyPMSetting takes a non-const key */
	if (root == nullptr || sym == nullptr) {
		IOLog("icepm_lpm: not registered (no root domain or key)\n");
		return;
	}
	settings[0] = sym;
	settings[1] = nullptr;
	ret = root->registerPMSettingController(settings, lpmChanged, nullptr, 0, &handle);
	if (ret != kIOReturnSuccess || handle == nullptr) {
		IOLog("icepm_lpm: registerPMSettingController failed (%#x)\n", ret);
	} else {
		uint32_t test = 0;

		if (PE_parse_boot_argn("icepm_lpm_test", &test, sizeof(test)) && test == 1) {
			uint64_t deadline;

			lpmTestCall = thread_call_allocate(lpmTestAction, nullptr);
			if (lpmTestCall != nullptr) {
				clock_interval_to_deadline(60, NSEC_PER_SEC, &deadline);
				thread_call_enter_delayed(lpmTestCall, deadline);
				IOLog("icepm_lpm: selftest armed: on in 60 s, off 30 s later (icepm_lpm_test=1)\n");
			}
		}
		OSObject *cur = root->copyPMSetting(sym);       /* OSPtr is a plain pointer in this configuration */

		if (cur != nullptr) {
			lpmApply(lpmValue(cur));    /* a setting made before we registered */
			cur->release();
		}
	}
	sym->release();
}

/*
 * S16 K4 PT-03 (15 Dec 2026), icethermal_iopm (code default 1; icethermal_iopm=0 never registers): the governor's thermal state
 * (bsd/dev/hakios_iceland_cpu.c: hakios_iceland_iopm_warn 0 / 5 / 10, hakios_iceland_iopm_pct) to IOPMrootDomain, so powerd, dasd and
 * Spotlight can see the heat (pmset -g therm said "No thermal warning level has been recorded"). Method: yzddmr6 4f8f9904 / 9a301261
 * Sm8750Thermal.cpp publishThermalPressure (BSD-2-Clause-Patent): systemPowerEventOccurred(Thermal_Level_Warning, level) and
 * systemPowerEventOccurred(CPU_Power_Limits, {CPU_Speed_Limit, CPU_Scheduler_Limit}); written here, the stages are the governor's.
 * Only 0 / 5 / 10 are sent (kIOPMThermalLevelNormal / Danger / Critical): 100 and 110 would set thermalWarningState, make powerd create
 * .thermalpressure and let ThermalTrap sleep the machine. The governor kicks a thread call; at most one publish a second. Lines
 * "icethermal: iopm: ...".
 */
thread_call_t iopmCall;
uint64_t iopmLastAbs, iopmMinAbs;
uint32_t iopmPubWarn = UINT32_MAX, iopmPubPct = UINT32_MAX, iopmPublishes;
const OSSymbol *iopmSymWarn, *iopmSymLimits;

void
iopmAction(thread_call_param_t, thread_call_param_t)
{
	IOPMrootDomain *root = IOService::getPMRootDomain();
	const uint32_t warn = __atomic_load_n(&hakios_iceland_iopm_warn, __ATOMIC_ACQUIRE);
	const uint32_t pct = __atomic_load_n(&hakios_iceland_iopm_pct, __ATOMIC_ACQUIRE);

	iopmLastAbs = mach_absolute_time();
	if (root == nullptr || iopmSymWarn == nullptr || iopmSymLimits == nullptr) {
		return;
	}
	if (warn != iopmPubWarn && root->systemPowerEventOccurred(iopmSymWarn, warn) == kIOReturnSuccess) {
		iopmPubWarn = warn;
	}
	if (pct != iopmPubPct) {
		OSDictionary *limits = OSDictionary::withCapacity(2);
		OSNumber *speed = OSNumber::withNumber((unsigned long long)pct, 32);
		OSNumber *sched = OSNumber::withNumber(100ULL, 32);

		if (limits != nullptr && speed != nullptr && sched != nullptr) {
			limits->setObject(kIOPMCPUPowerLimitProcessorSpeedKey, speed);
			limits->setObject(kIOPMCPUPowerLimitSchedulerTimeKey, sched);
			if (root->systemPowerEventOccurred(iopmSymLimits, limits) == kIOReturnSuccess) {
				iopmPubPct = pct;
			}
		}
		OSSafeReleaseNULL(limits);
		OSSafeReleaseNULL(speed);
		OSSafeReleaseNULL(sched);
	}
	if (iopmPublishes++ < 40) {
		IOLog("icethermal: iopm: Thermal_Level_Warning %u, CPU_Speed_Limit %u%% (published %u / %u)\n", warn, pct, iopmPubWarn,
		    iopmPubPct);
	}
}

void
iopmRegister()
{
	static bool done;
	uint32_t word = 1;

	if (done) {
		return;
	}
	done = true;
	if (PE_parse_boot_argn("icethermal_iopm", &word, sizeof(word)) && word == 0) {
		return;
	}
	iopmSymWarn = OSSymbol::withCString(kIOPMThermalLevelWarningKey);
	iopmSymLimits = OSSymbol::withCString(kIOPMCPUPowerLimitsKey);
	iopmCall = thread_call_allocate(iopmAction, nullptr);
	if (iopmSymWarn == nullptr || iopmSymLimits == nullptr || iopmCall == nullptr) {
		IOLog("icethermal: iopm: icethermal_iopm=1: not registered (no symbol or thread call)\n");
		return;
	}
	nanoseconds_to_absolutetime(NSEC_PER_SEC, &iopmMinAbs);
	IOLog("icethermal: iopm: icethermal_iopm=1: the governor's state goes to IOPM (0 / 5 / 10 and CPU_Speed_Limit; never 100 / 110)\n");
	thread_call_enter(iopmCall);            /* the first state (clears the root domain's "unknown") */
}
}  // namespace

/* from the governor's tick when its published state changed (bsd/dev/hakios_iceland_cpu.c); a no-op until iopmRegister ran */
extern "C" void
hakios_iceland_iopm_kick(void)
{
	if (iopmCall == nullptr) {
		return;
	}
	const uint64_t at = iopmLastAbs + iopmMinAbs;

	if (mach_absolute_time() >= at) {
		thread_call_enter(iopmCall);
	} else {
		thread_call_enter_delayed(iopmCall, at);
	}
}

class AppleSMCSensorDispatcher : public IOService {
	OSDeclareDefaultStructors(AppleSMCSensorDispatcher)
};
OSDefineMetaClassAndStructors(AppleSMCSensorDispatcher, IOService)

class AppleSMCSensorDispatcherUserClient : public IOUserClient {
	OSDeclareDefaultStructors(AppleSMCSensorDispatcherUserClient)

	static IOReturn
	sCount(OSObject *, void *, IOExternalMethodArguments *args)
	{
		args->scalarOutput[0] = 1;              /* one key: mTPL */
		return kIOReturnSuccess;
	}
	static IOReturn
	sKeys(OSObject *, void *, IOExternalMethodArguments *args)
	{
		uint32_t keys[kSlots] = {};

		if (args->structureOutput == nullptr) {
			return kIOReturnBadArgument;
		}
		keys[0] = kKeyMTPL;
		memcpy(args->structureOutput, keys, sizeof(keys));
		return kIOReturnSuccess;
	}
	static IOReturn
	sValues(OSObject *, void *, IOExternalMethodArguments *args)
	{
		uint32_t values[kSlots] = {};

		if (args->structureOutput == nullptr) {
			return kIOReturnBadArgument;
		}
		IOLockLock(gLock);
		values[0] = currentLevel();
		gReads++;
		IOLockUnlock(gLock);
		memcpy(args->structureOutput, values, sizeof(values));
		return kIOReturnSuccess;
	}
	/* Apple's writes the request's keys to the SMC; there is none: counted and dropped (a count above five pairs is refused) */
	static IOReturn
	sWrite(OSObject *, void *, IOExternalMethodArguments *args)
	{
		if (args->structureInput == nullptr) {
			return kIOReturnBadArgument;
		}
		IOLockLock(gLock);
		gWrites++;
		IOLockUnlock(gLock);
		return static_cast<const uint8_t *>(args->structureInput)[0] <= 5 ? kIOReturnSuccess : kIOReturnBadArgument;
	}

public:
	bool
	initWithTask(task_t task, void *security, UInt32 type) override
	{
		OSObject *entitlement = copyClientEntitlement(task, kEntitlement);
		const bool entitled = entitlement == kOSBooleanTrue;

		OSSafeReleaseNULL(entitlement);
		if (!entitled) {
			IOLockLock(gLock);
			const uint32_t refused = ++gRefused;
			IOLockUnlock(gLock);
			if (refused <= 10) {
				IOLog("icethermal: an open without %s refused (%u so far)\n", kEntitlement, refused);
			}
			return false;
		}
		return IOUserClient::initWithTask(task, security, type);
	}
	bool
	start(IOService *provider) override
	{
		if (OSDynamicCast(AppleSMCSensorDispatcher, provider) == nullptr || !IOUserClient::start(provider)) {
			return false;
		}
		setProperty(kIOUserClientDefaultLockingKey, kOSBooleanTrue);    /* one external method at a time, as Apple's */
		IOLockLock(gLock);
		const uint32_t opens = ++gOpens;
		const unsigned level = currentLevel();
		IOLockUnlock(gLock);
		if (opens <= 3) {
			IOLog("icethermal: opened (%u): level %u (%s)\n", opens, level, kLevelName[level]);
		}
		return true;
	}
	IOReturn
	clientClose() override
	{
		terminate();
		return kIOReturnSuccess;
	}
	IOReturn
	externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *, void *) override
	{
		/* selectors 0 to 3 of Apple's table: the scalar counts and structure sizes IOUserClient::externalMethod checks */
		static const IOExternalMethodDispatch methods[kSelectors] = {
			{&AppleSMCSensorDispatcherUserClient::sCount, 0, 0, 1, 0},
			{&AppleSMCSensorDispatcherUserClient::sKeys, 0, 0, 0, kArrayBytes},
			{&AppleSMCSensorDispatcherUserClient::sValues, 0, 0, 0, kArrayBytes},
			{&AppleSMCSensorDispatcherUserClient::sWrite, 0, kWriteBytes, 0, 0},
		};

		if (selector >= kSelectors) {
			IOLockLock(gLock);
			gUnsupported++;
			IOLockUnlock(gLock);
			return kIOReturnUnsupported;
		}
		return IOUserClient::externalMethod(selector, args, const_cast<IOExternalMethodDispatch *>(&methods[selector]), this, nullptr);
	}
};
OSDefineMetaClassAndStructors(AppleSMCSensorDispatcherUserClient, IOUserClient)

/* from the governor's thread once it has temperatures; 1 published, 0 not asked (no thermal-level=1), < 0 failed */
int
hakios_iceland_thermal_level_publish(void)
{
	static bool done;
	unsigned mode;

	lpmRegister();	/* G3 icepm_lpm: independent of thermal-level below (the governors run without it) */
	iopmRegister();	/* S16 K4 PT-03 icethermal_iopm: independent too */
	/* w5-thermal: thermal-level's own boot-arg, or the icethermal=1 bundle (thermal-level=0 still turns it off) */
	mode = hakios_iceland_thermal_arg("thermal-level", 1);
	if (done || mode != 1) {
		return 0;
	}
	done = true;
	IOService *platform = IOService::getPlatform();

	gLock = IOLockAlloc();
	nanoseconds_to_absolutetime(500 * NSEC_PER_MSEC, &gMinAbs);
	AppleSMCSensorDispatcher *service = OSTypeAlloc(AppleSMCSensorDispatcher);

	if (gLock == nullptr || platform == nullptr || service == nullptr || !service->init()) {
		OSSafeReleaseNULL(service);
		IOLog("icethermal: thermal-level=1: not published (no lock, platform or service)\n");
		return -1;
	}
	service->setProperty("IOUserClientClass", "AppleSMCSensorDispatcherUserClient");
	if (!service->attach(platform)) {
		service->release();
		IOLog("icethermal: thermal-level=1: not published (attach)\n");
		return -2;
	}
	if (!service->start(platform)) {
		service->detach(platform);
		service->release();
		IOLog("icethermal: thermal-level=1: not published (start)\n");
		return -3;
	}
	service->registerService();
	IOLockLock(gLock);
	const unsigned level = currentLevel();
	IOLockUnlock(gLock);
	IOLog("icethermal: AppleSMCSensorDispatcher published (thermalmonitord's mTPL): level %u (%s); moderate / heavy / trapping at "
	    "90 / 105 / 112 C\n", level, kLevelName[level]);
	service->release();                     /* the platform's attachment keeps it */
	return 1;
}
#endif /* XNU_TARGET_OS_OSX */
