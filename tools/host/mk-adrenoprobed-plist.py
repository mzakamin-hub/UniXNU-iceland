#!/usr/bin/env python3
"""Write the launchd job that runs the GPU probe daemon once at load (the GPU addon's daemons/ entry).

usage: mk-adrenoprobed-plist.py OUTPUT

The job is UniXNU's (scripts/build-adreno-metal-plugin.py:155-157, github.com/UniXNU/UniXNU, read and
never run here, as the briefing requires): label org.blu-sharky.adrenoprobed, ProgramArguments
/private/var/ngpu/bin/adrenoprobed, RunAtLoad, no KeepAlive, ThrottleInterval 30, UserName root,
StandardErrorPath /dev/null. The daemon itself is built by the same script (NativeAdrenoProbeDaemon.cpp).

Where the file goes in the add-on differs by kernel route:

  - UniXNU ships it as daemons/<label>.plist; their kernel (and our iPadOS path,
    kern_exec.c native_gpu_addon_prepare) shows /private/var/ngpu/daemons over /System/Library/LaunchDaemons.
  - Our macOS path (kern_exec.c native_owner_macos_gpu_addon) mounts no such view: it writes the
    add-on's files and probes /Library/GPUBundles. So the plist goes in as
    Library/LaunchDaemons/<label>.plist, which native_gpu_addon_install writes to /Library/LaunchDaemons
    on the Data volume (launchd's third-party daemon directory; the sealed system volume is not written).

The name is the label with .plist: our iPadOS mount probes exactly
/System/Library/LaunchDaemons/org.blu-sharky.adrenoprobed.plist, so the label is not a free choice.
"""
import argparse
import plistlib
from pathlib import Path

LABEL = "org.blu-sharky.adrenoprobed"
PROGRAM = "/private/var/ngpu/bin/adrenoprobed"

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("output")
args = ap.parse_args()

job = {
    "Label": LABEL,
    "ProgramArguments": [PROGRAM],
    "RunAtLoad": True,
    "KeepAlive": False,
    "ThrottleInterval": 30,
    "UserName": "root",
    "StandardErrorPath": "/dev/null",
}
out = Path(args.output)
out.write_bytes(plistlib.dumps(job, fmt=plistlib.FMT_XML))
print(f"{out}: {out.stat().st_size} B, {LABEL} -> {PROGRAM} (RunAtLoad, KeepAlive false)")
print(f"addon path: Library/LaunchDaemons/{LABEL}.plist")
