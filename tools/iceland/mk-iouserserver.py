#!/usr/bin/env python3
# iceland: build xnu-deps/iig-hdr/IOUserServer.h = macOS 26.1 SDK's generated header
# + IOUserServer::Panic from xnu-12377's IOUserServer.iig, in iig output style.
import os
os.chdir(os.path.expanduser("${ICELAND_ROOT}/research/hakios-arm64e-iceland/base/xnu-deps"))
src = "MacOSX26.1.sdk/System/Library/Frameworks/Kernel.framework/Headers/DriverKit/IOUserServer.h"
s = open(src).read()


def rep(old, new):
    global s
    assert old in s, repr(old)
    s = s.replace(old, new, 1)


BS = "\\\n"  # backslash-newline as in iig output
rep("#include <DriverKit/IOService.h>  /* .iig include */\n",
    "#include <DriverKit/IOService.h>  /* .iig include */\n\n"
    "/* iceland: macOS 26.1 SDK header + IOUserServer::Panic (xnu-12377 IOUserServer.iig),\n"
    "   hand-extended in iig output style. Panic_ID is a placeholder: DriverKit RPC is stubbed. */\n"
    "#define kIOUserServrMaxPanicReasonLength    1024\n"
    "#define kIOUserServrMaxExitReasonLength     1024\n"
    "#define kIOUserServrMaxModulePathLength     1024\n")
rep("#define IOUserServer_Exit_ID ",
    "#define IOUserServer_Panic_ID            0x1ce1a0d000000001ULL\n#define IOUserServer_Exit_ID ")
rep("#define IOUserServer_Exit_Args " + BS,
    "#define IOUserServer_Panic_Args " + BS + "        const char * reason\n\n"
    "#define IOUserServer_Exit_Args " + BS)
rep("    kern_return_t" + BS + "    Exit(" + BS,
    "    kern_return_t" + BS + "    Panic(" + BS + "        const char * reason," + BS +
    "        OSDispatchMethod supermethod = NULL);" + BS + BS +
    "    kern_return_t" + BS + "    Exit(" + BS)
rep("    typedef kern_return_t (*Exit_Handler)",
    "    typedef kern_return_t (*Panic_Handler)(OSMetaClassBase * target, IOUserServer_Panic_Args);" + BS +
    "    static kern_return_t" + BS + "    Panic_Invoke(const IORPC rpc," + BS +
    "        OSMetaClassBase * target," + BS + "        Panic_Handler func);" + BS + BS +
    "    typedef kern_return_t (*Exit_Handler)")
rep("    kern_return_t" + BS + "    RegisterService_Impl(",
    "    kern_return_t" + BS + "    Panic_Impl(IOUserServer_Panic_Args);" + BS + BS +
    "    kern_return_t" + BS + "    RegisterService_Impl(")
os.makedirs("iig-hdr", exist_ok=True)
open("iig-hdr/IOUserServer.h", "w").write(s)
print("override written")
