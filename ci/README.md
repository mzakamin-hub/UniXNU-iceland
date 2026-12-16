# CI: the GPU user space

The GPU user space is built on GitHub's macOS runners by the public repository
[mzakamin-hub/iceland-gpu-userland](https://github.com/mzakamin-hub/iceland-gpu-userland), because Apple's macOS SDK
may only be used on a Mac. This repository does not duplicate it.

## What it builds

From pinned public sources (UniXNU with AdrenoMetal, Adreno740, GopFramebuffer, AdrenoPM4, AdrenoFirmware; the Mesa
mirror with UniXNU's recorded patches and ours; the metal2vulkan bridge):

1. Turnip, Mesa's Vulkan driver for Adreno, with UniXNU's Darwin kernel back end, for `arm64e-apple-macos27.0`.
2. The Metal plugin bundle (`NativeAdrenoMetal.bundle`), the `adrenoprobed` daemon and `Shader Cache.app`.

Our patches there are few, hash-pinned in `pins/inputs.json` and re-checked on every run. The add-on of installs
7.0b to 7.2 is `nm2-1`: the shader-cache fix (the cache settles after the first boot), elden's texture-layout fix, a
fail signal for refused command buffers and cross-process shared events (after UniXNU NativeMetal, MIT, credited in
the NOTICE of that repository's `kit2-nm2` branch).

Install 7.3 uses `addon-kit2-g3-1`, built from branch
[`kit2-g3`](https://github.com/mzakamin-hub/iceland-gpu-userland/tree/kit2-g3) at 7ca67e82 by CI run
[46836621099](https://github.com/mzakamin-hub/iceland-gpu-userland/actions/runs/46836621099), with KIT3 G-1: the compositor worker QoS after AdrenoMetal #84 (MIT) and UniXNU #346 (BSD-2-Clause-Patent). Its SHA-256s
are in `configs/gpu-addon.pins`; the files themselves are not in this repository.

Install 7.6k uses `addon-kit2-fast-1`: 7.3's add-on with NativeMetal's `NMAdrenoMetal.bundle` built from branch
[`nm-a840-fast`](https://github.com/mzakamin-hub/iceland-gpu-userland/tree/nm-a840-fast) at 8e51fc4235b4 by CI run
[47951210986](https://github.com/mzakamin-hub/iceland-gpu-userland/actions/runs/47951210986) (bundle tag
bbc9d8a9de97). NativeMetal (UniXNU, MIT) is WindowServer's and every process's Metal plug-in since the 7.6 kernels;
the branch's own patches for the Adreno 840 are listed in that repository, the newest three in this install:
0044 (shader immediates through the shader preamble, after Mesa's `load_shader_consts_via_preamble`: the picture
glitch fix), 0045 (WindowServer's render targets in system memory) and 0046 (FastSync on, after NativeMetal PR #69).
The add-on's SHA-256s are in `configs/gpu-addon.pins`.

Install 7.16r5e uses `addon-kit2-allk-25r5`: the fast-1 / allk add-on with the NativeMetal bundle of CI run
[49509494146](https://github.com/mzakamin-hub/iceland-gpu-userland/actions/runs/49509494146) (bundle tag 6000dd666e98,
built from commit 9a11129d, which is in that repository's branch
[`s16-k9`](https://github.com/mzakamin-hub/iceland-gpu-userland/tree/s16-k9): NativeMetal for the Adreno 840 with the
patches 0120-0128, MIT) and the launch-daemon plists of the quiet system added by `tools/host/mk-gpu-addon.py`'s
companions. Later NativeMetal patches (0129-0144) are in the branches `s16-k9` and `s18-nm-ci` of the same repository
and are not in this install. The add-on's SHA-256s are in `configs/gpu-addon.pins`; the files themselves are not in this
repository.

## How it plugs in

1. A kernel lane that needs a user-space change pushes a branch to iceland-gpu-userland.
2. `scripts/auto/ci-one.sh BRANCH` dispatches its workflow, waits until the run has really completed and downloads
   the artifact.
3. `tools/host/mk-gpu-addon.py` packs the artifact into the Data add-on (`gpu.addon`) and
   `tools/host/mk-trustcache-bundle.py` makes the trust cache for its executables.
4. The install kit (`scripts/install/`) pins the add-on and its trust cache by SHA-256 next to the kernel.

The kernel side of the same interface is `drivers/xnu/iokit/Kernel/AGXAccelerator.cpp` (the IOAccelerator macOS's
Metal looks for) and `drivers/xnu/bsd/dev/hakios_iceland_gpu.c` (the Adreno 840 itself).

## This repository's own check

`.github/workflows/publish-check.yml` runs `scripts/check-publishable.sh --history` on every push and pull request.
