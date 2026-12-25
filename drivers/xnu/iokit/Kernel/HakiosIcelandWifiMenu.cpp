/*
 * iceland icewifi_menu + icewifi_awdl: IOServiceOpen type 0 user client for en0 and awdl0.
 * Extends IcelandWifiUserClient with UniXNU-sheng's awdl0 shared-memory event pipe
 * (selectors 2-5 + clientMemoryForType 1/2) when opened on awdl0 (icewifi_awdl=1).
 * en0 behavior is 100% unchanged when icewifi_awdl=0 (default).
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/clock.h>
#include <sys/errno.h>
#include "../Native/NullEthernet/WifiAwdlIoucRing.h"

extern "C" {
int native_null_ethernet_is_iface(const void *softc);
int native_null_ethernet_is_awdl_iface(const void *softc);
int native_null_ethernet_awdl_enabled(void);
int native_null_ethernet_awdl_kreq(unsigned long cmd, void *req, void *buffer, uint32_t capacity);
int hakios_iceland_wifimenu_on(void);
int hakios_iceland_wifimenu_kreq(unsigned long cmd, void *req, void *buffer, uint32_t capacity);
void hakios_iceland_wifimenu_opened(void);
void sheng_ethernet_awdl_post_event(uint32_t code, const void *payload, size_t length);
IOUserClient *HakiosIcelandWifiMenuClient(IOService *service, task_t task);
}

#define ICEWM_SET 0x802869c8U
#define ICEWM_GET 0xc02869c9U
#define ICEWM_IOC_CARD_CAPS         12
#define ICEWM_IOC_VIRTUAL_IF_CREATE 94
#define ICEWM_IOC_VIRTUAL_IF_DELETE 95
#define ICEWM_IOC_GATEWAY_ADDRESS   450
#define ICEWM_VIRT_ROLE_AWDL        6u
#define ICEWM_CAPS_EXT_BYTES        23u

class IcelandWifiUserClient;
static IOLock *gAwdlPipeLock = nullptr;
static IcelandWifiUserClient *gAwdlPipeClients = nullptr;

static IOLock *
awdlPipeLock(void)
{
	IOLock *lock = gAwdlPipeLock;
	if (!lock) {
		IOLock *created = IOLockAlloc();
		if (created && !OSCompareAndSwapPtr(nullptr, created, &gAwdlPipeLock)) {
			IOLockFree(created);
		}
		lock = gAwdlPipeLock;
	}
	return lock;
}

class IcelandWifiUserClient : public IOUserClient {
	OSDeclareDefaultStructors(IcelandWifiUserClient)
	enum { kInputSize = 0x3c30, kRequestAt = 0x3c08, kDataAt = 8, kDataMax = 0x3c00 };
	bool fAdministrator = false;
	bool fIsAwdl = false;
	IOBufferMemoryDescriptor *fEventRingBuffer = nullptr;
	IOBufferMemoryDescriptor *fEventRingState = nullptr;
	OSAsyncReference64 fEventAsyncRef = {};
	bool fEventHaveAsyncRef = false;
	bool fEventPipeRegistered = false;
	uint16_t fEventSeq = 0;
	IcelandWifiUserClient *fEventPipeNext = nullptr;

	static IOReturn
	answerByte(IOExternalMethodArguments *args, uint8_t value)
	{
		if (!args->structureOutput || args->structureOutputSize < 1) {
			return kIOReturnBadArgument;
		}
		*static_cast<uint8_t *>(args->structureOutput) = value;
		args->structureOutputSize = 1;
		return kIOReturnSuccess;
	}
	IOReturn request(IOExternalMethodArguments *args);

public:
	void setIsAwdl(bool v) { fIsAwdl = v; }
	IcelandWifiUserClient *nextEventPipeClient() const { return fEventPipeNext; }

	bool
	initWithTask(task_t owningTask, void *securityID, UInt32 type) override
	{
		if (!IOUserClient::initWithTask(owningTask, securityID, type)) {
			return false;
		}
		fAdministrator = clientHasPrivilege(securityID, kIOClientPrivilegeAdministrator) == kIOReturnSuccess;
		return true;
	}

	void
	haltEventPipe(void)
	{
		OSAsyncReference64 oldRef = {};
		bool releaseOld = false;
		IOLock *lock = gAwdlPipeLock;
		if (lock) {
			IOLockLock(lock);
			if (fEventPipeRegistered) {
				for (IcelandWifiUserClient **cur = &gAwdlPipeClients; *cur; cur = &(*cur)->fEventPipeNext) {
					if (*cur == this) {
						*cur = fEventPipeNext;
						break;
					}
				}
				fEventPipeNext = nullptr;
				fEventPipeRegistered = false;
			}
			if (fEventHaveAsyncRef) {
				memcpy(oldRef, fEventAsyncRef, sizeof(oldRef));
				memset(fEventAsyncRef, 0, sizeof(fEventAsyncRef));
				fEventHaveAsyncRef = false;
				releaseOld = true;
			}
			IOLockUnlock(lock);
		}
		if (releaseOld) {
			releaseAsyncReference64(oldRef);
		}
	}

	IOReturn
	initEventPipe(void)
	{
		if (!fIsAwdl) {
			return kIOReturnUnsupported;
		}
		IOLock *lock = awdlPipeLock();
		if (!lock) {
			return kIOReturnNoMemory;
		}
		IOBufferMemoryDescriptor *ring = nullptr;
		IOBufferMemoryDescriptor *state = nullptr;
		IOLockLock(lock);
		const bool needAlloc = !fEventRingBuffer || !fEventRingState;
		IOLockUnlock(lock);
		if (needAlloc) {
			const IOOptionBits memOpts = static_cast<IOOptionBits>(kIODirectionInOut) |
			    static_cast<IOOptionBits>(kIOMemoryKernelUserShared);
			ring = IOBufferMemoryDescriptor::inTaskWithOptions(
			    kernel_task, memOpts, SHENG_AWDL_IOUC_RING_BYTES, page_size);
			state = IOBufferMemoryDescriptor::inTaskWithOptions(
			    kernel_task, memOpts, SHENG_AWDL_IOUC_STATE_BYTES, page_size);
			if (!ring || !state) {
				OSSafeReleaseNULL(ring);
				OSSafeReleaseNULL(state);
				return kIOReturnNoMemory;
			}
		}
		IOLockLock(lock);
		if (!fEventRingBuffer && ring) { fEventRingBuffer = ring; ring = nullptr; }
		if (!fEventRingState && state) { fEventRingState = state; state = nullptr; }
		if (fEventRingBuffer) bzero(fEventRingBuffer->getBytesNoCopy(), fEventRingBuffer->getLength());
		if (fEventRingState) bzero(fEventRingState->getBytesNoCopy(), fEventRingState->getLength());
		fEventSeq = 0;
		if (!fEventPipeRegistered) {
			fEventPipeNext = gAwdlPipeClients;
			gAwdlPipeClients = this;
			fEventPipeRegistered = true;
		}
		IOLockUnlock(lock);
		OSSafeReleaseNULL(ring);
		OSSafeReleaseNULL(state);
		return kIOReturnSuccess;
	}

	IOReturn
	registerEventAsync(IOExternalMethodArguments *args)
	{
		if (!fIsAwdl) {
			return kIOReturnUnsupported;
		}
		if (!args || !args->asyncReference || args->asyncWakePort == MACH_PORT_NULL) {
			return kIOReturnBadArgument;
		}
		IOLock *lock = awdlPipeLock();
		if (!lock) {
			return kIOReturnNoMemory;
		}
		OSAsyncReference64 nextRef = {};
		const uint32_t count = args->asyncReferenceCount < kOSAsyncRef64Count ? args->asyncReferenceCount : kOSAsyncRef64Count;
		memcpy(nextRef, args->asyncReference, count * sizeof(io_user_reference_t));
		OSAsyncReference64 oldRef = {};
		bool releaseOld = false;
		IOLockLock(lock);
		if (fEventHaveAsyncRef) {
			memcpy(oldRef, fEventAsyncRef, sizeof(oldRef));
			releaseOld = true;
		}
		memcpy(fEventAsyncRef, nextRef, sizeof(fEventAsyncRef));
		fEventHaveAsyncRef = true;
		if (!fEventPipeRegistered && fEventRingBuffer && fEventRingState) {
			fEventPipeNext = gAwdlPipeClients;
			gAwdlPipeClients = this;
			fEventPipeRegistered = true;
		}
		IOLockUnlock(lock);
		if (releaseOld) {
			releaseAsyncReference64(oldRef);
		}
		return kIOReturnSuccess;
	}

	void
	pushAwdlEventLocked(uint32_t code, const void *payload, size_t length, uint64_t sec, uint64_t usec)
	{
		if (!fEventRingBuffer || !fEventRingState) {
			return;
		}
		uint8_t *ring = static_cast<uint8_t *>(fEventRingBuffer->getBytesNoCopy());
		auto *state = static_cast<volatile sheng_awdl_iouc_ring_state *>(fEventRingState->getBytesNoCopy());
		if (!ring || !state) {
			return;
		}
		if (sheng_awdl_iouc_ring_write(ring, static_cast<uint32_t>(fEventRingBuffer->getLength()),
		    state, &fEventSeq, code, "awdl0", payload, length, sec, usec) && fEventHaveAsyncRef) {
			sendAsyncResult64WithOptions(fEventAsyncRef, kIOReturnSuccess, nullptr, 0, kIOUserNotifyOptionCanDrop);
		}
	}

	IOReturn
	clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override
	{
		if (!fIsAwdl || !options || !memory) {
			return kIOReturnUnsupported;
		}
		IOLock *lock = gAwdlPipeLock;
		if (!lock) {
			return kIOReturnNotReady;
		}
		IOReturn rc = kIOReturnBadArgument;
		IOLockLock(lock);
		if (type == 1 && fEventRingBuffer) {
			*options = kIOMapReadOnly;
			fEventRingBuffer->retain();
			*memory = fEventRingBuffer;
			rc = kIOReturnSuccess;
		} else if (type == 2 && fEventRingState) {
			*options = 0;
			fEventRingState->retain();
			*memory = fEventRingState;
			rc = kIOReturnSuccess;
		}
		IOLockUnlock(lock);
		return rc;
	}

	IOReturn
	clientClose() override
	{
		haltEventPipe();
		terminate();
		return kIOReturnSuccess;
	}

	void
	free() override
	{
		haltEventPipe();
		OSSafeReleaseNULL(fEventRingBuffer);
		OSSafeReleaseNULL(fEventRingState);
		IOUserClient::free();
	}

	IOReturn
	externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *, void *) override
	{
		switch (selector) {
		case 0: return request(args);
		case 1: return answerByte(args, 1);
		case 2: return registerEventAsync(args);
		case 3: return initEventPipe();
		case 4:
			if (!fIsAwdl) { return kIOReturnUnsupported; }
			haltEventPipe();
			return kIOReturnSuccess;
		case 5: return answerByte(args, fIsAwdl ? 1 : 0);
		case 7: return answerByte(args, 0);
		default: return kIOReturnUnsupported;
		}
	}
};

OSDefineMetaClassAndStructors(IcelandWifiUserClient, IOUserClient)

IOReturn
IcelandWifiUserClient::request(IOExternalMethodArguments *args)
{
	uint8_t *input = static_cast<uint8_t *>(IOMallocData(kInputSize));
	IOReturn result = kIOReturnBadArgument;
	bool have = false;

	if (!input) {
		return kIOReturnNoMemory;
	}
	bzero(input, kInputSize);
	if (IOMemoryDescriptor *in = args->structureInputDescriptor) {
		if (in->getLength() == kInputSize && in->prepare() == kIOReturnSuccess) {
			have = in->readBytes(0, input, kInputSize) == kInputSize;
			in->complete();
		}
	} else if (args->structureInput && args->structureInputSize == kInputSize) {
		memcpy(input, args->structureInput, kInputSize);
		have = true;
	}
	if (have) {
		uint32_t code, sent, length;
		int32_t reqType = 0, reqVal = 0;

		memcpy(&code, input, 4);
		memcpy(&sent, input + 4, 4);
		memcpy(&reqType, input + kRequestAt + 16, 4);
		memcpy(&reqVal, input + kRequestAt + 20, 4);
		memcpy(&length, input + kRequestAt + 24, 4);
		const bool set = code == ICEWM_SET;
		const uint32_t room = args->structureOutputDescriptor ? args->structureOutputDescriptorSize : args->structureOutputSize;
		if (!length) {
			if (set) {
				length = sent;
			} else if (room > 4) {
				length = room < kDataMax ? room : uint32_t(kDataMax);
			}
			memcpy(input + kRequestAt + 24, &length, 4);
		}
		if ((set || code == ICEWM_GET) && length <= kDataMax && sent <= kDataMax) {
			if (set && !fAdministrator) {
				result = kIOReturnNotPrivileged;
			} else {
				const bool awdlOn = native_null_ethernet_awdl_enabled() != 0;
				if (!fIsAwdl && awdlOn && set && reqType == ICEWM_IOC_VIRTUAL_IF_CREATE) {
					uint32_t role = static_cast<uint32_t>(reqVal);
					if (length >= 16) {
						memcpy(&role, input + kDataAt + 12, 4);
					}
					result = (role == ICEWM_VIRT_ROLE_AWDL) ? 0 : EOPNOTSUPP;
				} else if (!fIsAwdl && awdlOn && set &&
				    (reqType == ICEWM_IOC_VIRTUAL_IF_DELETE || reqType == ICEWM_IOC_GATEWAY_ADDRESS)) {
					result = 0;
				} else {
					result = static_cast<IOReturn>(fIsAwdl
					    ? native_null_ethernet_awdl_kreq(code, input + kRequestAt, input + kDataAt, length)
					    : hakios_iceland_wifimenu_kreq(code, input + kRequestAt, input + kDataAt, length));
					if (!result && !set && !fIsAwdl && awdlOn && reqType == ICEWM_IOC_CARD_CAPS) {
						uint32_t capsLen = 0;
						memcpy(&capsLen, input + kRequestAt + 24, 4);
						if (capsLen > kDataMax) capsLen = kDataMax;
						if (capsLen < ICEWM_CAPS_EXT_BYTES && room >= ICEWM_CAPS_EXT_BYTES) {
							bzero(input + kDataAt + capsLen, ICEWM_CAPS_EXT_BYTES - capsLen);
							capsLen = ICEWM_CAPS_EXT_BYTES;
							memcpy(input + kRequestAt + 24, &capsLen, 4);
						}
						if (capsLen >= 5) input[kDataAt + 4] |= 0x01u;
						if (capsLen >= 10) input[kDataAt + 9] &= static_cast<uint8_t>(~0x01u);
					}
				}
				if (!result && !set) {
					uint32_t value;

					memcpy(&value, input + kRequestAt + 20, 4);
					memcpy(&length, input + kRequestAt + 24, 4);
					if (length > kDataMax) {
						length = kDataMax;
					}
					const void *from = length ? static_cast<const void *>(input + kDataAt) : &value;
					const uint32_t bytes = length ? length : 4;
					if (IOMemoryDescriptor *out = args->structureOutputDescriptor) {
						const uint32_t n = bytes < args->structureOutputDescriptorSize ? bytes : args->structureOutputDescriptorSize;
						if (out->prepare() != kIOReturnSuccess) {
							result = kIOReturnVMError;
						} else {
							if (out->writeBytes(0, from, n) != n) {
								result = kIOReturnVMError;
							} else {
								args->structureOutputDescriptorSize = n;
							}
							out->complete();
						}
					} else if (args->structureOutput) {
						const uint32_t n = bytes < args->structureOutputSize ? bytes : args->structureOutputSize;
						memcpy(args->structureOutput, from, n);
						args->structureOutputSize = n;
					}
				}
			}
		}
	}
	bzero(input, kInputSize);
	IOFreeData(input, kInputSize);
	return result;
}

void
sheng_ethernet_awdl_post_event(uint32_t code, const void *payload, size_t length)
{
	IOLock *lock = gAwdlPipeLock;
	if (!lock) {
		return;
	}
	clock_sec_t sec = 0;
	clock_usec_t usec = 0;
	clock_get_calendar_microtime(&sec, &usec);
	IOLockLock(lock);
	for (IcelandWifiUserClient *c = gAwdlPipeClients; c; c = c->nextEventPipeClient()) {
		c->pushAwdlEventLocked(code, payload, length, static_cast<uint64_t>(sec), static_cast<uint64_t>(usec));
	}
	IOLockUnlock(lock);
}

/* is_io_service_open_extended, type 0: en0 and awdl0 interfaces get this client */
IOUserClient *
HakiosIcelandWifiMenuClient(IOService *service, task_t task)
{
	static volatile SInt32 said;

	if (!service || !hakios_iceland_wifimenu_on()) {
		return nullptr;
	}
	const bool isAwdl = native_null_ethernet_is_awdl_iface(service) != 0;
	if (!isAwdl && !native_null_ethernet_is_iface(service)) {
		return nullptr;
	}
	IcelandWifiUserClient *client = OSTypeAlloc(IcelandWifiUserClient);
	if (!client) {
		return nullptr;
	}
	client->setIsAwdl(isAwdl);
	if (!client->initWithTask(task, task, 0)) {
		OSSafeReleaseNULL(client);
		return nullptr;
	}
	if (!client->attach(service)) {
		client->release();
		return nullptr;
	}
	if (!client->start(service)) {
		client->detach(service);
		client->release();
		return nullptr;
	}
	if (OSIncrementAtomic(&said) < 12) {
		IOLog("icewifi_menu: the wireless framework's connection to %s (type 0) opened\n",
		    isAwdl ? "awdl0" : "en0");
	}
	if (!isAwdl) {
		hakios_iceland_wifimenu_opened();
	}
	return client;
}
