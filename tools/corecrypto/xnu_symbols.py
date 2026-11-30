"""From UniXNU (github.com/UniXNU/UniXNU, d830d23), scripts/xnu_symbols.py, BSD-2-Clause-Patent; adapted for
iceland: the kernel is the object list of this build tree's link (link.filelist), not UniXNU's checkpoint
layout, and the linked image is only the fallback (it carries linked-in provider archives too).
"""
import subprocess
from pathlib import Path

OBJ = 'BUILD/obj/DEVELOPMENT_ARM64_BCM2837'
KERNEL = OBJ + '/mach.development.bcm2837.unstripped.noctf'
NM = '${ICELAND_ROOT}/build/cctools-956/install/bin/nm'


def defined_names(paths, global_only):
    """Defined symbol names of Mach-O files."""
    names = set()
    paths = [str(path) for path in paths]
    for start in range(0, len(paths), 200):
        command = [NM, *(['-g'] if global_only else []), '-U', '-j', *paths[start:start + 200]]
        names |= {line.strip() for line in subprocess.check_output(command, text=True).splitlines() if line.startswith('_')}
    return names


def kernel_names(root, global_only=True):
    """Names of the macOS kernel this archive is linked into: its own objects, else the linked image.

    The image is linked with provider archives too, so its globals would count a provider's own names as
    kernel exports and hide a real clash under the provider's namespaced spelling. link.filelist names only
    the kernel's own objects, which is what a provider has to coexist with; the image is the fallback when
    no kernel pass has written the list.
    """
    root = Path(root)
    filelist = root / OBJ / 'link.filelist'
    if filelist.is_file():
        objects = [line.strip() for line in filelist.read_text().splitlines() if line.strip()]
        names = defined_names([path for path in objects if Path(path).is_file()], global_only)
        aliases = root / OBJ / 'all-alias.exp'
        if aliases.is_file():
            names |= {word for line in aliases.read_text().splitlines() for word in line.split() if word.startswith('_')}
        return names
    kernel = root / KERNEL
    if kernel.is_file():
        return defined_names([kernel], global_only)
    raise SystemExit('No XNU symbol names: run a kernel pass first (it writes link.filelist)')
