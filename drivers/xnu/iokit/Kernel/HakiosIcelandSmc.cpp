/*
 * iceland PERF11A rank17 (10 Dec), boot-arg icesmc=1 (default off, NOT built in: a line word): an AppleSMC
 * stand-in service with a finite key table, so a client that enumerates SMC keys walks off the end of the
 * table (cmd 8 past the last key answers 0xb8, "key not found") instead of spinning against a missing
 * service. That is the shape caihong's PadSmc.cpp (BSD-2-Clause-Patent) publishes for its gauge: three
 * keys, #KEY (ui32, the key count), B0AV (ui16, battery voltage in mV) and CHCE (flag, charger present),
 * cmd 5 read / cmd 9 key-info / cmd 8 enumerate-by-index. Written here against our own gauge reports
 * (RedwoodBattery calls hakios_iceland_smc_report() with each reading); the key table is static const.
 *
 * Apple's AppleSMC kext is not in this kernel's collection (the m3 collection carries only an
 * AppleSMCFamily reference), so the class name is free, as HakiosIcelandThermalLevel.cpp's
 * AppleSMCSensorDispatcher is. The classes are always registered; the service is published only with
 * icesmc=1, and never if a foreign "AppleSMC" service is already registered by something else.
 *
 * This does NOT remove exec_deny=PerfPowerServices from the built-in line (pexpert/arm/pe_builtin_args.c):
 * that deny entry is what stops the daemon today, and dropping it is a separate owner-visible line change
 * to make only after icesmc=1 has been seen to satisfy the daemon on the tablet. With both in place the
 * daemon stays denied and this service sits published but unopened.
 *
 * Gauge snapshot (one 32-bit word in the service object): bit 17 valid reading, bit 16 charger present,
 * low 16 bits millivolts. B0AV with no valid millivolts answers 0xb8, as PadSmc's does.
 * Lines "icesmc: ...".
 */
#if defined(XNU_TARGET_OS_OSX)
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <libkern/c++/OSIterator.h>
#include <pexpert/pexpert.h>

namespace {
constexpr uint32_t smcCode(const char (&s)[5])
{
	return uint32_t(uint8_t(s[0])) << 24 | uint32_t(uint8_t(s[1])) << 16 |
	    uint32_t(uint8_t(s[2])) << 8 | uint32_t(uint8_t(s[3]));
}
struct SmcKey {
	uint32_t name, type;
	uint8_t size, attributes;
};
/* static const (in __DATA_CONST,__const): the finite table, three keys */
const SmcKey kSmcKeys[] __attribute__((section("__DATA_CONST,__const"))) = {
	{smcCode("#KEY"), smcCode("ui32"), 4, 0x80},
	{smcCode("B0AV"), smcCode("ui16"), 2, 0x84},
	{smcCode("CHCE"), smcCode("flag"), 1, 0x80},
};
constexpr unsigned kSmcKeyCount = sizeof(kSmcKeys) / sizeof(kSmcKeys[0]);
constexpr const char *kSmcEntitlement = "com.apple.private.applesmc.user-access";
constexpr uint32_t kSmcValidBit = 1u << 17, kSmcOnlineBit = 1u << 16;

struct SmcMessage {
	uint32_t key;
	uint8_t reserved[24];
	uint32_t size, type;
	uint8_t attributes, padding[3], result, status, command, pad;
	uint32_t index;
	uint8_t bytes[120];
};
static_assert(sizeof(SmcMessage) == 168 && offsetof(SmcMessage, bytes) == 48 &&
    offsetof(SmcMessage, result) == 40 && offsetof(SmcMessage, command) == 42, "SMC message layout");
}  // namespace

class AppleSMC : public IOService {
	OSDeclareDefaultStructors(AppleSMC);
public:
	/* the gauge snapshot (see the header): object state, zero at birth = no valid reading */
	void setGauge(uint32_t value)
	{
		__atomic_store_n(&gauge_, value, __ATOMIC_RELEASE);
	}
	uint32_t gauge() const
	{
		return __atomic_load_n(&gauge_, __ATOMIC_ACQUIRE);
	}
private:
	uint32_t gauge_;
};
OSDefineMetaClassAndStructors(AppleSMC, IOService)

class AppleSMCClient : public IOUserClient {
	OSDeclareDefaultStructors(AppleSMCClient);
	AppleSMC *smc_ = nullptr;
	/* selectors 0 and 1: session open/close, no-ops here (PadSmc's shape) */
	static IOReturn
	session(OSObject *, void *, IOExternalMethodArguments *)
	{
		return kIOReturnSuccess;
	}
	/* selector 2: the libSMC read interface (cmd 5 read, cmd 8 enumerate, cmd 9 key info) */
	static IOReturn
	readGauge(OSObject *target, void *, IOExternalMethodArguments *args)
	{
		AppleSMCClient *self = OSDynamicCast(AppleSMCClient, target);
		AppleSMC *smc = self ? self->smc_ : nullptr;
		const SmcMessage *in;
		SmcMessage *out;
		uint32_t name, index, size, value;
		uint8_t cmd;

		if (!args->structureInput || !args->structureOutput) {
			return kIOReturnBadArgument;
		}
		in = static_cast<const SmcMessage *>(args->structureInput);
		name = in->key;
		index = in->index;
		size = in->size;
		cmd = in->command;
		out = static_cast<SmcMessage *>(args->structureOutput);
		bzero(out, sizeof(*out));
		if (cmd == 8) {	/* enumerate by index: past the end is 0xb8, not a spin */
			if (index < kSmcKeyCount) {
				out->key = kSmcKeys[index].name;
			} else {
				out->result = 0xb8;
			}
			return kIOReturnSuccess;
		}
		if (cmd != 5 && cmd != 9) {
			return kIOReturnUnsupported;
		}
		for (unsigned i = 0; i < kSmcKeyCount; i++) {
			if (kSmcKeys[i].name != name) {
				continue;
			}
			out->key = name;
			out->size = kSmcKeys[i].size;
			out->type = kSmcKeys[i].type;
			out->attributes = kSmcKeys[i].attributes;
			if (cmd == 9) {
				return kIOReturnSuccess;
			}
			if (size != kSmcKeys[i].size) {
				return kIOReturnBadArgument;
			}
			value = smc ? smc->gauge() : 0;
			if (name == smcCode("#KEY")) {
				out->bytes[3] = uint8_t(kSmcKeyCount);
			} else if (!(value & kSmcValidBit)) {
				return kIOReturnNotReady;
			} else if (name == smcCode("CHCE")) {
				out->bytes[0] = uint8_t((value >> 16) & 1);
			} else if (value & 0xffff) {	/* B0AV */
				out->bytes[0] = uint8_t(value);
				out->bytes[1] = uint8_t(value >> 8);
			} else {
				out->result = 0xb8;
			}
			return kIOReturnSuccess;
		}
		out->result = 0xb8;
		return kIOReturnSuccess;
	}
public:
	bool
	initWithTask(task_t task, void *security, UInt32 type) override
	{
		OSObject *entitlement;
		bool allowed;

		if (type != 0) {
			return false;
		}
		entitlement = copyClientEntitlement(task, kSmcEntitlement);
		allowed = entitlement == kOSBooleanTrue;
		OSSafeReleaseNULL(entitlement);
		return (allowed || clientHasPrivilege(task, kIOClientPrivilegeAdministrator) == kIOReturnSuccess) &&
		    IOUserClient::initWithTask(task, security, type);
	}
	bool
	start(IOService *provider) override
	{
		smc_ = OSDynamicCast(AppleSMC, provider);
		if (smc_ == nullptr || !IOUserClient::start(provider)) {
			return false;
		}
		setProperty(kIOUserClientDefaultLockingKey, kOSBooleanTrue);
		return true;
	}
	IOReturn
	clientClose() override
	{
		terminate();
		return kIOReturnSuccess;
	}
	IOReturn
	externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *,
	    OSObject *, void *) override
	{
		static const IOExternalMethodDispatch methods[] = {
			{&session, 0, 0, 0, 0},
			{&session, 0, 0, 0, 0},
			{&readGauge, 0, sizeof(SmcMessage), 0, sizeof(SmcMessage)},
		};

		if (selector >= sizeof(methods) / sizeof(methods[0])) {
			return kIOReturnUnsupported;
		}
		return IOUserClient::externalMethod(selector, args, const_cast<IOExternalMethodDispatch *>(&methods[selector]), this, nullptr);
	}
};
OSDefineMetaClassAndStructors(AppleSMCClient, IOUserClient)

/*
 * From RedwoodBattery::report() with every gauge reading: publish our AppleSMC the first time icesmc=1 is
 * seen, and keep its gauge snapshot current. With the word off this is one boot-arg parse per battery
 * report (~5 s) and nothing else. Millivolts above what B0AV (ui16) can hold read as no voltage, as in
 * PadSmc's gauge. A foreign service already named AppleSMC (metaCast by name, not castable to our class)
 * stops us publishing a second one under the same name.
 */
extern "C" void
hakios_iceland_smc_report(uint32_t millivolts, bool online, bool valid)
{
	uint32_t w = 0;
	uint32_t snapshot;
	IOService *platform;
	AppleSMC *service;
	OSIterator *it;
	bool foreign = false, haveOurs = false;

	(void)PE_parse_boot_argn("icesmc", &w, sizeof(w));
	if (w != 1) {
		return;
	}
	snapshot = (valid ? kSmcValidBit : 0) | (online ? kSmcOnlineBit : 0) |
	    (millivolts > 0xffff ? 0 : millivolts);
	platform = IOService::getPlatform();
	if (platform == nullptr) {
		return;
	}
	it = platform->getChildIterator(gIOServicePlane);
	if (it != nullptr) {
		while (OSObject *object = it->getNextObject()) {
			IOService *child = OSDynamicCast(IOService, object);

			if (child == nullptr || !child->metaCast("AppleSMC")) {
				continue;
			}
			AppleSMC *mine = OSDynamicCast(AppleSMC, child);

			if (mine != nullptr) {
				mine->setGauge(snapshot);
				haveOurs = true;
			} else {
				foreign = true;
			}
			break;
		}
		it->release();
	}
	if (foreign || haveOurs) {
		return;
	}
	service = OSTypeAlloc(AppleSMC);
	if (service == nullptr || !service->init()) {
		OSSafeReleaseNULL(service);
		return;
	}
	service->setGauge(snapshot);
	service->setProperty("IOUserClientClass", "AppleSMCClient");
	if (!service->attach(platform) || !service->start(platform)) {
		service->detach(platform);
		service->release();
		return;
	}
	service->registerService();
	IOLog("icesmc: AppleSMC published (icesmc=1): finite key table #KEY/B0AV/CHCE (%u keys); "
	    "cmd 8 past end -> 0xb8\n", kSmcKeyCount);
	service->release();	/* the platform's attachment keeps it */
}
#endif /* XNU_TARGET_OS_OSX */
