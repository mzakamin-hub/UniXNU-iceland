/*
 * iceland icewifi_menu (bsd/dev/hakios_iceland_wifimenu.c): the wireless framework's connection to en0, IOServiceOpen type 0
 * on the interface (found by IOInterfaceName), the transport it prefers to ioctls: only this one hands back a request's own
 * result, which its scan needs to find the end of the result list.
 *
 * sheng's ShengWifiUserClient (UniXNU-sheng c8f92b2 package/ShengEthernet.cpp:73-212, BSD-2-Clause-Patent, ported with
 * attribution). Methods, as the framework calls them (IOConnectCallStructMethod):
 *   0  an Apple80211 request: input {request code, data length, data[0x3c00], the 40-byte request}, output the request's
 *      data (4 bytes: the value of a request without data); the result is the request's errno. The framework fills the
 *      request's name, type and value only: a set's length is the length in front, a get's is the output's size.
 *   1  one byte: requests go through this connection (1)
 *   5  one byte: events through this connection's event pipe (0: the framework listens on the kernel event socket)
 *   7  one byte: a DriverKit driver (0)
 * A set needs the administrator privilege, as the wireless daemon has. The class is ours: IO80211Family's
 * IO80211APIUserClient is in the collection. airportd's profile allows that class only; NativeSandboxGrantProcess on the
 * interface names the daemons whose refusal is granted (IOUserClient.cpp, IcelandSandboxGrant).
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <sys/errno.h>

extern "C" {
int native_null_ethernet_is_iface(const void *softc);
int hakios_iceland_wifimenu_on(void);
int hakios_iceland_wifimenu_kreq(unsigned long cmd, void *req, void *buffer, uint32_t capacity);
void hakios_iceland_wifimenu_opened(void);
IOUserClient *HakiosIcelandWifiMenuClient(IOService *service, task_t task);
}

#define ICEWM_SET 0x802869c8U
#define ICEWM_GET 0xc02869c9U

class IcelandWifiUserClient : public IOUserClient {
	OSDeclareDefaultStructors(IcelandWifiUserClient)
	enum { kInputSize = 0x3c30, kRequestAt = 0x3c08, kDataAt = 8, kDataMax = 0x3c00 };
	bool fAdministrator;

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
	bool
	initWithTask(task_t owningTask, void *securityID, UInt32 type) override
	{
		if (!IOUserClient::initWithTask(owningTask, securityID, type)) {
			return false;
		}
		fAdministrator = clientHasPrivilege(securityID, kIOClientPrivilegeAdministrator) == kIOReturnSuccess;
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
		switch (selector) {
		case 0: return request(args);
		case 1: return answerByte(args, 1);
		case 5: case 7: return answerByte(args, 0);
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
		// the caller's pages are wired for the copy (readBytes of an unprepared descriptor panics)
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

		memcpy(&code, input, 4);
		memcpy(&sent, input + 4, 4);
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
				result = static_cast<IOReturn>(hakios_iceland_wifimenu_kreq(code, input + kRequestAt, input + kDataAt, length));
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
	bzero(input, kInputSize);           /* a join's passphrase passed through here */
	IOFreeData(input, kInputSize);
	return result;
}

/* is_io_service_open_extended, type 0: en0's interface gets this client (NULL: the service's own newUserClient) */
IOUserClient *
HakiosIcelandWifiMenuClient(IOService *service, task_t task)
{
	static volatile SInt32 said;

	if (!service || !hakios_iceland_wifimenu_on() || !native_null_ethernet_is_iface(service)) {
		return nullptr;
	}
	IcelandWifiUserClient *client = OSTypeAlloc(IcelandWifiUserClient);
	if (!client || !client->initWithTask(task, task, 0)) {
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
	if (OSIncrementAtomic(&said) < 8) {
		IOLog("icewifi_menu: the wireless framework's connection to en0 (type 0) opened\n");
	}
	hakios_iceland_wifimenu_opened();       /* WIFI-JOIN: DRIVER_AVAILABLE at its first request (icewifi_menu_gaps 0x4) */
	return client;
}
