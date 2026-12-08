/*
 * iceland macOS port: the boot arguments this kernel builds in (S7 backlog item 11; chain plan 11.9, row 11).
 *
 * The way is UniXNU-sheng's (1108068): pexpert/gen/bootargs.c has a weak, empty PE_builtin_boot_args that
 * PE_parse_boot_argn() and PE_parse_boot_arg_str() - and so every TUNABLE - read when the command line lacks an
 * argument, and the board defines the string in an object of its own (sheng: package/BootWatchdogPolicy.c:58-60, its
 * macOS part under XNU_TARGET_OS_OSX). UniXNU's kperf-static-if-builtin-args makes the static keys read it as well
 * (osfmk/kern/static_if_common.c).
 *
 * What goes in here: the switches every macOS route of ours sets the same way - the QEMU loader route, the QEMU and
 * tablet A3 routes (build/runs/a3/device/a3-args-*.toml) and the tablet loader route (hakios-macos
 * device/iceland/board.toml:135) all carried them as of xnu-macos 2b7d64a - and that only the kernel reads, through
 * PE_parse_boot_argn(), PE_parse_boot_arg_str() or a TUNABLE. Since w4-scale it also carries the one default the owner
 * made rather than a route: icedisp_scale=2 (a density for the nub, so WindowServer makes the 2x mode its default), which
 * any line still overrides with icedisp_scale=1 (or 0) for the display of no physical size. Since m8-tb24 also the
 * owner's icetb24=1 (the 24 MHz Mach timebase; icetb24=0 on a line turns it off). Since m9-thermal the thermal set
 * icethermal=2 icecpu_tstat=0 and core retention iceidle=2 (icethermal=0 or iceidle=0 on a line turns them off). Since
 * merge9 also Bluetooth (icebt=4 icebt_chipid=0x98) and the Wi-Fi upload fix (icewifi_txerr=1); icebt=0 or
 * icewifi_txerr=0 on a line turns them off. Since m10-120hz the display at 120 Hz (vsync=120 vsync-fixed=1
 * vsync-lock=1); vsync=60 (or vsync-lock=0) on a line turns that back.
 * What stays on the command line: whatever the loader, DarwinBoot or userspace reads from it (kern.bootargs, the panic
 * log's "Boot args:" and launchd's "boot-args =" show the command line only), and whatever a route or a run changes:
 * -v, serial=, debug=, lowdma=, cpus=, secentry=, memory-outside=, native-source-storage=, the icebatt=/icecpu= drivers,
 * reset-after=, psci-panic-reset=, reenter-uboot=, outside-memtest=, pac-keys=, epoch=.
 *
 * The command line wins: name=0 there turns a switch off (vc-text=0), name=<value> changes it. A line that still
 * carries these arguments (the older args files) behaves exactly as before. After its version line the kernel prints
 * "boot-args: built in (<n> B, the line wins): <this string>; also on the line: <names>".
 */
#include <pexpert/pexpert.h>

const char PE_builtin_boot_args[] =   /* SIZE1 R13: const (read only) */
#if XNU_TARGET_OS_OSX
    /*
     * bsd/kern/kern_exec.c:2796, kern_exit.c:2406: an exec and an exit line per program (UniXNU exec-log; 1eab56b).
     * SIZE1 C3 (30 Nov, owner "A"): off by default, as every tablet line since install-6.2 had it (exec-log=0 there);
     * exec-log=1 on a line (the QEMU bars' q60-i685.sh line has it) turns the lines on.
     */
    "exec-log=0"
    /* bsd/kern/bsd_init.c:833: the owner root binding check before bsd_autoconf (offline-owner-root-binding-audit; a428336) */
    " offline-owner-root-check=1"
    /* bsd/kern/ubc_subr.c:6348 (TUNABLE): code signatures hashed per block at first use (q31e; sheng builds it in too) */
    " cs-lazy=1"
    /* bsd/kern/kern_exec.c:9191, 9860: the GPU add-on mounted over its system paths (zzy-native-gpu-addon-mount; 9045a25) */
    " gpu-addon=1"
    /* bsd/kern/kern_exec.c:9893: the owner apfs_boot_util shim shown over apfs.fs (apfs-boot-shim; 4df9b73) */
    " apfs-boot-shim=1"
    /* pexpert/arm/pe_init.c:589: the kernel console as text (verbose-text-console; 5158fb8) */
    " vc-text=1"
    /*
     * bsd/kern/sys_generic.c:677 (TUNABLE): writes to fd 1/2 and pid 1's writes copied to the log (D25, q35b). SIZE1 C3:
     * off by default (the tablet lines' stderr-log=0); stderr-log=2 on a line (the QEMU bars') turns it on.
     */
    " stderr-log=0"
    /* security/mac_process.c:926: launch constraints skipped (zzyc-owner-skip-launch-constraints; bec518b, q42b) */
    " no-lc=1"
    /* bsd/kern/kern_exec.c:7023 (TUNABLE_STR): PerfPowerServices is not started (q40; every kit since) */
    " exec_deny=PerfPowerServices"
    /*
     * merge6 (15 Nov): the display and performance switches proven on the tablet (vsync-7, vsync-8), on by default; the
     * touch run with them off stuttered in animations. Each is read with PE_parse_boot_argn() only, so name=0 (or
     * another value) on the line still wins.
     * iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp viewsOn(): kept views, each band cleaned right before its copy
     */
    " fb-view=2"
    /* NativeLegacyDisplay.cpp earlyOn(): a CPU-copied swap retires once its GPU fence is back */
    " fb-early=1"
    /* bsd/dev/hakios_iceland_gpu.c dcvs_start(): the GPU's clock follows its load (only with icegpu= and GMU 5.3.33), */
    /* and not under 726 MHz while the window server draws or a finger is down */
    " icegpu_dcvs=1"
    " icegpu_uifloor=726"
    /* bsd/dev/hakios_iceland_cpu.c: domain 0 not under level 20 while the window server draws (only with icecpu=) */
    " icecpu_floor0=20"
    /*
     * w4-scale (16 Nov): the owner made the 2x mode macOS's default, and WindowServer makes it the default only for a panel
     * that has a density. On the tablet the nub gets this panel's dot pitch from icedisp_scale=2 (3392 x 2400 on 13.2
     * inches: 315 dots per inch), so DisplayAttributes and the EDID carry a physical size; icedisp_dpi=<50..1000> is
     * another density, and gop-dpi=N, when on the line, is still the density itself. On the QEMU runs it is a density on
     * the bochs display and nothing else (a run that wants the older behaviour puts icedisp_scale=1 on its line).
     * iokit/Native/GopFramebuffer/NativeGopDisplayProbe.cpp worker(): the nub's dot-pitch under icedisp_scale=2
     */
    " icedisp_scale=2"
    /*
     * w4-perf (16 Nov), for merge7: bsd/dev/unix_startup.c bsd_startupearly() sizes the vnode table from
     * PE_get_default("kern.maxvnodes") and otherwise clips memory / 64 KB + 1024 to CONFIG_VNODES, which is 1024 in this
     * configuration (config/MASTER.arm64.MacOSX:120, the xsmall tier): the Pad ran with 1024 vnodes. UniXNU-sheng gives
     * its ADT /defaults kern.maxvnodes = 78848 (board.toml:143, 848cc2e: "the desktop keeps about 1950 vnodes live and
     * vnode jetsam then kills daemons several times a second"). Our loader's /defaults has no such property, so the
     * same number comes from here, through the def.NAME boot-arg of pexpert/gen/bootargs.c PE_get_default_bootarg():
     * a value in the device tree still wins, and def.kern.maxvnodes=N on the line changes it. It only raises a limit.
     * Line "icedflt: kern.maxvnodes = 78848 from boot-arg def.kern.maxvnodes".
     */
    " def.kern.maxvnodes=78848"
    /*
     * m8-tb24 (16 Nov): the owner built the 24 MHz Mach timebase in ("Yes build it in"): every Apple arm64 SoC's
     * timebase, which CoreAudio's host clock assumes (run B3, runs/w4-audio-r7-stock-rec-3: gap-free IO only with it).
     * pexpert/arm/pe_identify_machine.c pe_icetb24() reads it with PE_parse_boot_argn(), so the line wins: icetb24=0
     * there keeps the counter as the timebase, icetb24=<Hz> asks for another rate. The counter's own rate is what is
     * scaled: 5/4 over the tablet's 19.2 MHz, 48/125 over QEMU's 62.5 MHz. Lines "icetb24: timebase 24000000 Hz over a
     * 19200000 Hz counter" and "icetb24: a 5 s timer took ...".
     */
    " icetb24=1"
    /*
     * m9-thermal (proposed 16 Nov, built in only on the owner's yes): the thermal set of w5-thermal and core retention.
     * icethermal=2 (bsd/dev/hakios_iceland_tsens.c hakios_iceland_thermal_arg) = icecpu_trips, icegpu_thermal, icegpu_caps,
     * ice_floor_yield, thermal-level (mTPL to thermalmonitord), icecpu_ceil (the look-ahead ceiling from 75 C) and
     * icecpu_gears (stock's shell gears; inert without a battery reading, icebatt>=4); icecpu_tstat=0 keeps the 20 ms
     * peak instrument off (about half of icethermal=2's ~1.1 % of a core; icecpu_tstat=1 on a line for a measurement).
     * Runs w5-thermal-r3-ceil / -r4-noidle: run peak 88.8 / 88.4 C, 0 ms at or above 90 C, boot peak 82.6 / 84.1 C,
     * against 101.1 C, 919 ms and 101.1 C in w5-thermal-r2-base; the login screen no later (141.6 s against R1's 141.9 s).
     * iceidle=2 (osfmk/arm64/hakios_cpu_idle.c): PSCI core retention, 0 refusals in R3 (and p4-1), about 0.4-0.6 W less
     * than WFI in the R3 / R4 A/B (noisy). Each word is read with PE_parse_boot_argn(), so name=0 on a line turns it off.
     */
    " icethermal=2 icecpu_tstat=0 iceidle=2"
    /*
     * merge9 (17 Nov): the owner's "yes Bluetooth and wifi upload fix on by default".
     * icebt=4 (bsd/dev/hakios_iceland_bt.c hakios_iceland_bt_init): the WCN7860's Bluetooth handed to macOS's bluetoothd
     * over /dev/cu.BLTH (stage d; under QEMU the same stage against the file's stand-in controller); icebt_chipid=0x98
     * (the 0xfc79 answer: the BCM_4378 identity, without which bluetoothd stops at its controller check). icebt_trace
     * already defaults to 1. Runs w5-bt-2-btd and w5-bt-3-btd-wifi (state On, 6 devices; Wi-Fi up beside it).
     * bluetoothd also needs sbin/BlueTool from the GPU add-on (the standard add-on carries it since merge9). Known limit:
     * turning Bluetooth off in macOS meets the H4 pre-stop fault.
     * icewifi_txerr=1 (iokit/Native/NullEthernet/NativeNullEthernet.cpp): a frame en0 cannot send is refused with its
     * errno instead of kIOReturnOutputDropped (run w5-wifi-up-3: a 60 s upload at 23.1 Mbit/s with no zero second).
     * Read only when en0 is a carrier (icewifi_net=1 or 2), so inert without Wi-Fi.
     * Each word is read with PE_parse_boot_argn(), so icebt=0 or icewifi_txerr=0 on a line turns it off.
     */
    " icebt=4 icebt_chipid=0x98 icewifi_txerr=1"
    /*
     * m10-120hz (17 Nov): the owner's "Go for all, 120 Hz default". The panel refreshes at about 120 Hz as the boot loader
     * leaves it (run w2-vsync-1: 12 frames in IOSleep(100)), while WindowServer composed on its own 1/60 s timer: every
     * frame stayed up for two refreshes and the timer drifted against the panel (merge7 / m8-tb24: 57 fps, gaps of
     * 15 / 17.5 / 33.5 ms). The set proven on the tablet, "vsync=120 vsync-fixed=1 vsync-lock=1" on the boot line
     * (w6-perf):
     * vsync=120 (iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp native_legacy_refresh_hz(): the display's timing
     * element and the refresh tick at 120 Hz) publishes IOMFBDisplayRefresh at the panel's own rate, so the render server's
     * display timer paces at 120 Hz (w2-vsync). vsync-fixed=1 (getRefreshAttributes()) reports the maximum refresh
     * interval equal to the minimum: one fixed rate, since this panel has no variable refresh. vsync-lock=1 (the tick and
     * bsd/dev/hakios_iceland_dpu.c hakios_iceland_dpu_refresh()): the tick stops after a second without an accepted swap
     * and the next kick starts it again, and each tick is placed 250 us after the panel's own refresh (the tear check's
     * line counter in command mode, the video timing engine's in video mode) with the panel's measured period as the
     * swap info's period; the display report gets a "lock:" line. Off QEMU the timing engine reads are inert.
     * Each word is read with PE_parse_boot_argn(), so vsync=60 (or vsync=0, vsync-lock=0, vsync-fixed=0) on a line still wins.
     */
    " vsync=120 vsync-fixed=1 vsync-lock=1"
    /*
     * Not here: dpu-direct=1 and dpu-scale=1 (opt-in for now); agx-mac-profile=1 and ci-mps=0, which the GPU add-on's
     * user-space plugins read from kern.bootargs, and that shows the command line only (see above): they stay on the line.
     */
    /*
     * w4-audio: the audio kit's own settings on macOS, each read only once icedsp= / icesnd=1 / icemic=1 is on the
     * line (bsd/dev/hakios_iceland_adsp.c): no progress marks over macOS's screen; the sound service for the whole run
     * (it ends 12 s before reset-after); the capture service on level E's proven path (iPadOS 17r2d / 17s: the frame
     * sync generator, the codec powered, command 4). They keep the tablet's line under its 970 bytes.
     */
    " icedsp_marks=0 icesnd_secs=3600 icemic_fsgen=1 icemic_power=1 icemic_cmd=4 icemic_svc=1"
    /*
     * install6 (20 Nov): the touch doze return, built in the same way - the line has no room for it (the install-6.2
     * line is 960 of 969 bytes; icetouch_doze=3 there would be 976). icetouch_doze=3 (bsd/dev/hakios_iceland_touch.c
     * icetouch_thread) asks the NT36536 back into its doze mode after three idle seconds, the value
     * ShengNovatekTouch's device-verified return uses (0.38 s/s of touch CPU to none). The command on our chip's
     * running firmware is UNVERIFIED: a refusal is only counted and touch keeps working, and icetouch_doze=0 on a
     * line turns it off (the line wins, as every word here).
     * FINAL1 (30 Nov, SURV2): NO LONGER BUILT IN. Our NT36536 never takes the command: 375 "request N was not taken"
     * lines and 0 accepted across the run logs, so the built-in only cost one SPI command and one line per idle stretch.
     * Without it the touch thread behaves as icetouch_doze=0 (as before install 6); icetouch_doze=3 on a line asks again.
     */
    /*
     * gains1 (21 Nov): the all-gains kit's two diagnostics, built in (the line is 960 of 969 bytes); each is read with
     * PE_parse_boot_argn(), so name=0 on a line turns it off.
     * icemem=5 (osfmk/arm64/hakios_memtel.c): the memory telemetry every 5 s until icemem_for (900) seconds after boot --
     * pages, compressor, zones, kalloc large, IOKit, the GPU, the five largest zones and wired sites -- for the login
     * burst's wired spike (STATE 0z132). Reads only, three lines a round. install65 (23 Nov): NO LONGER BUILT IN (the
     * owner: the diagnostic loggers off on the installed system); the code stays, icemem=5 on a line turns it on again.
     * icebatt_reask=1 (bsd/dev/hakios_iceland_battery.c request_again): a battery read the SoCCP leaves unanswered is
     * sent once more and the answers counted (Reixo0 0285/0286's held-first-request ordering). Inert without icebatt>=4
     * on the line (the battery driver stays a line word).
     */
    " icebatt_reask=1"
    /*
     * gains1 (U1): iceiowl_active=1 (iokit/Kernel/IOWorkLoop.cpp eventSourcePerformsWork): an event source that
     * overrides checkForWork() goes on its work loop's ACTIVE chain again (IOServicePM's queues, interrupt sources,
     * command queues, Apple kexts' completers), decided by its own vtable slot because this toolchain's
     * OSMemberFunctionCast cannot tell; iceiowl_log=1 says the first 200 decisions. iceiowl_active=0 on a line is the
     * one-word way back to the old (all-passive) behaviour for an A/B. install65: iceiowl_log=1 (a diagnostic) no longer
     * built in; iceiowl_log=1 on a line says the decisions again.
     */
    " iceiowl_active=1"
    /*
     * gains1 (P1): icewake=1 (iokit/Kernel/IOPMrootDomain.cpp hakios_user_active): a touch or a key while the display
     * is dark (disp-sleep=1) asks powerd for the user with requestUserActive(), at most once per 2 s, each call said.
     * icewake=0 on a line turns it off.
     */
    " icewake=1"
    /*
     * gains2: icedtr=1 (bsd/dev/hakios_iceland_dpu.c, the direct path's presentation trace): the frame and line counters,
     * the pipes' current addresses and the underrun bits at each flip and latch, a summary every 5 s and one line per
     * anomaly (the first 200), for the whole-frame sideways jumps of 21 Nov. Reads only. install65 (23 Nov): NO LONGER
     * BUILT IN (the owner: the diagnostic loggers off on the installed system); icedtr=1 on a line turns it on again.
     */
    /*
     * render1 (21 Nov; the line is 944 of 952 usable bytes): icerender=10 (osfmk/arm64/hakios_memtel.c, with
     * AGXAccelerator.cpp agx_render_rows): every 10 s each CPU's busy share, the top processes and their busiest
     * threads, the GPU clients' submissions, page-attribute walks, fence waits and buffers. Reads only.
     * iceagx_wcscan=1 (AGXAccelerator.cpp, the submission's walk): only buffers with a CPU view are walked for their page
     * attribute, every 64th submission audits them all; all 3121 "write-combined again" lines of the runs counted only
     * viewed buffers. The r1 tablet run showed every WindowServer buffer viewed (~5.4 ms a submission still), so the
     * built-in is mode 2: per-buffer state, a buffer walked only from a view event until two quiet walks, the audit at
     * every 64th submission and at least once a second. icerender=0 / iceagx_wcscan=0 on a line turn them off.
     * install65 (23 Nov): icerender=10 NO LONGER BUILT IN (a logger; the owner: off on the installed system), icerender=10
     * on a line turns it on again; iceagx_wcscan=2 stays (it reads no icerender state: AGXAccelerator.cpp parses its own word).
     */
    " iceagx_wcscan=2"
    /*
     * render1 r6g: icenoaerial=1 (bsd/kern/kern_exec.c native_aerial_denied): the Aerial wallpaper's extension is refused
     * at exec (r5g: its decoder grew 641 -> 1681 MB during movement). icenoaerial=0 on a line lifts it.
     */
    " icenoaerial=1"
    /*
     * install64 (23 Nov): the installed line's room. install-6.4 = install-6.3's line (960 B) + r8g's aks_ext=1 and
     * metal-flow=2 + the Settings fix and the power key would be 1005 of the 969 bytes; the dead icess_ufswait=0 (no
     * reader left) leaves the line, and these three words, each read only by the kernel (PE_parse_boot_argn() or a
     * TUNABLE), come in here. name=0 (or another value) on a line still wins, as for every word here.
     * icewi_any=1 (bsd/kern/sys_work_interval.c, TUNABLE work_interval_any): an app the AMFI stand-in leaves without
     * PRIV_WORK_INTERVAL may still create its work interval (STATE 0z137/0z138: System Settings' touch-scroll SIGABRT
     * "Failed to create performance regulator work interval (error 1)", fixed on the tablet in g3 and every render1 kit).
     * icesched=1 (bsd/dev/hakios_iceland_cpu.c, osfmk/arm64/hakios_memtel.c): idle cpu6-7 preferred, cpu0-5 avoided while
     * they are idle, and domain 1's ui floor while drawing (r8g, STATE 0z173: move 46.1 / 44.8 fps). Without 8 cores in
     * one processor set it says so and leaves the masks alone.
     * icehid_power=2 (iokit/Native/IcelandHid/IcelandHidProbe.cpp, w3-keys): the power key as Apple's keyboard shortcuts,
     * a short press Control-Command-Q (lock the screen), a long one (1200 ms) the restart / sleep / shut down dialog; the
     * key event also wakes the dark display (STATE 0z97). Read only with icehid=1.
     */
    " icewi_any=1 icesched=1 icehid_power=2"
    /*
     * install65 (23 Nov): native brightness and the test line's room. name=0 on a line still wins, as for every word here.
     * icebl_ui=1 (iokit/Kernel/HakiosIcelandBacklightUI.cpp, w3-keys): our IcelandBacklight answers as Apple's
     * AppleARMBacklight with backlight-control, so macOS's own brightness (corebrightnessd: Control Center's slider, the
     * keyboards' brightness keys) reaches the two KTZ8869; published only once icebl>=2 has found the ICs (no level: nothing).
     * icebl_native=1 (the same file, bsd/kern/hvg_sysctl.c, iokit/Kernel/IOUserClient.cpp; UniXNU PR #319 dec0ac6a +
     * UniXNU-sheng PR #146 aef0a0e3 on the same 26C5035r, written here): kern.hv_vmm_present = 0 for corebrightnessd alone,
     * so it takes BLControl (mode 1) instead of VMBLControl (mode 3); force-brightness-control <01> on the service (macOS 27's
     * BrightnessControl refuses direct writes without it); and a sandbox refusal of setProperties on THIS service from
     * WindowServer or corebrightnessd is granted, each grant logged. Only with icebl_ui=1 and icebl>=2 on.
     * icefw_addon=1 icewl_hdr=1 (bsd/kern/kern_exec.c add-on staging gates, bsd/dev/redwood_image.c): kernel-only, on the
     * installed line since install-6.2 with these values; built in so the i65t test line has room for icebl=2 and aks_ext=1.
     */
    " icebl_ui=1 icebl_native=1 icefw_addon=1 icewl_hdr=1"
    /*
     * lane C (23 Nov, faster boot): icess_ufswait=0. hakios base/storage/SourceStorage.cpp (the ss-g1root archive 5946892c
     * of every kernel since install-6.2e still reads the word: "SourceStorage: icess_ufswait=" is in install65's c103c079)
     * waits up to 4000 ms for the UFS root windows' whole-disk IOMedia, which this board never publishes inside the window
     * (91 of 91 runs, BOOT-TIME-2026-11-16 section 2 #5). merge8's m10 line carried icess_ufswait=0 (-4.1 s, run boot1);
     * install-6.4 dropped it from the line as dead, and the wait came back: "iceufs: stage 4" -> "Waiting on ... IOMedia"
     * 0.64 s in install6-a3-4 (the word on the line) against 4.72 s in install6-a3-5 (the same kernel, the word off) and
     * in install65-test-1/-2. Built in, so the line needs no room; icess_ufswait=4000 on a line brings the wait back.
     */
    " icess_ufswait=0"
    /*
     * w0 (25 Nov, gains plan 0.2: the test line's room). The GOP display's seven settings that every current tablet line
     * (i65t's test line, the installed install-6.4 line, lane A a0..a5, lane D) and every QEMU bar line carry with these
     * values. iokit/Native/GopFramebuffer reads each with PE_parse_boot_argn() only (NativeLegacyDisplay.cpp,
     * NativeGopDisplayProbe.cpp), and only once offline-legacy-gop=1 started the display (NativeGopDisplayProbe.cpp
     * native_gop_display_probe()). offline-legacy-gop=1 stays on the line (install-s0/s1/tab-boot-s1.sh requires it), so a
     * route without it is unchanged. The line still wins: offline-legacy-phase=3 (or name=0) there changes one. Sheng
     * keeps its board policy out of its line the same way (research/refs/piano-macos-code002-2026-11-23
     * package/BootWatchdogPolicy.c:45-65). 178 B off the test line.
     */
    " offline-legacy-register=1 offline-legacy-validate=1 offline-legacy-transfer=1 offline-legacy-cpu-present=1"
    " offline-legacy-pm=1 offline-legacy-phase=4 offline-legacy-unit-scale=2"
    /*
     * kit1 (25 Nov, k1: "take reference from how sheng port did it"). Sheng's macOS built-ins, the same words with the
     * same values (UniXNU-sheng package/BootWatchdogPolicy.c:55-68, its macOS part; acm_fastsim=1 from UniXNU-sheng #144
     * 83d5dbf). The line wins, as for every word here (name=1 / name=0 there turns one back).
     * acm_fastsim=1: Apple's AppleCredentialManager takes its in-kernel software dispatcher (ACMKernelUtils::isFastSimTarget),
     * so ACMContextCreate works without a SEP. Read only by that kext: inert while the collection does not carry it (its
     * roots are the collection lane's, UniXNU #318). acm_fastsim=0 on a line turns it off.
     * sched_preemption_disable_debug_mode=0 interrupt-masked-debug-mode=0 (osfmk/arm/preemption_disable.c, arm_init.c, both
     * TUNABLE_DT_WRITEABLE: the boot-arg wins over the ADT): the DEVELOPMENT kernel's preemption-disabled and
     * interrupts-masked timeouts neither panic nor log. =1 / =2 on a line brings them back.
     * Sheng's validation_disables=0x11040 is NOT here: three of its bits flip static_if keys at boot (osfmk/kern/debug.c
     * kern_feature_override_apply: 0x10000 / 0x40 the sched hygiene keys), which hakios-macos base/corecrypto/
     * seal-source-crypto-kernel.py refuses to model (the source provider's POST HMAC covers __text as sealed). Its bit
     * 0x1000 (madvise zero-fill) is osfmk/vm/vm_object.c's default instead (the gains plan 1.2 way); its 0x10000 / 0x40
     * effect on the modes is the two words above; the keys themselves stay on (cost: the timestamps only).
     */
    " acm_fastsim=1 sched_preemption_disable_debug_mode=0 interrupt-masked-debug-mode=0"
    /*
     * kit2 (26 Nov): bsd/kern/ubc_subr.c (TUNABLE_STR cs_text_fixup_arg0): 26C5035r's dyld shared cache fix, the same
     * 61 bytes on every macOS route (the QEMU bars' line and every tablet line since install-6.2); only the kernel reads it.
     * Built in so the kit2 tablet line has room for the owner-decision words (STATE 0z255); a line that still carries it
     * behaves as before, and text-fixup0= (empty) or another value on the line wins. "text-fixup: ... applied" shows it.
     */
    " text-fixup0=dyld_shared_cache_arm64e.03,5de1134,08060037,1f2003d5"
    /*
     * STAB (C-S9, owner yes D, STATE 0z361): icepon=1 (bsd/dev/hakios_iceland_buttons.c icepon_thread, GAINS-28 D): the PMIC's
     * power-on log read once at start -- the reset cause after a hang. READ ONLY: SPMI observer-channel reads (the only
     * stores are the read commands, as every spmi_read), one ldr / str each; not on QEMU (PSCI over hvc: one line). icepon=0
     * on a line turns it off.
     */
    " icepon=1"
    /*
     * FINAL1 (30 Nov, orchestrator: a run froze with no watchdog and needed the owner's key press): the Gunyah watchdog
     * for every UNATTENDED run. icewdt=2 (osfmk/arm64/psci_halt.c icewdt_init) arms it only when reset-after= is armed
     * (the pings end at reset-after + 30 s, the bark's own PSCI reset at 20 s before the 30 s bite: icewdt_bark=20, the
     * code's default, written out). A boot without reset-after (the installed line) prints "icewdt=2: no reset-after
     * armed: off" and runs as before. icewdt=1 on a line arms it on any boot; icewdt=0 turns it off.
     */
    " icewdt=2 icewdt_bark=20"
    /*
     * kit2 APP2 (5 Dec, the owner's SURV6 gains list): one word per gain, each a TUNABLE (bool) read only by the kernel, on
     * by default here so the line pays nothing; name=0 on a line turns that one gain off (for bisecting). Readers:
     *   icevm_pobal     osfmk/vm/vm_pageout.c   #4 stock macOS pageout balance under CONFIG_JETSAM (UniXNU 5c6e178)
     *   icemem_iwarn    bsd/kern/kern_memorystatus.c   #8 idle-aging sysprocs warned above their inactive limit (06e5e42)
     *   icevm_idlec     osfmk/vm/vm_pageout.c   #5 4 KiB free-page ceilings x4 + VM_idle_compress (9f99f14 + 400dbbb)
     *   icegic_tmrpri   osfmk/arm64/gic_v3_irq.c   #10 the virtual timer PPI above the SGIs / PPIs (ArmCpu 60d4145)
     *   icepgsz_ro      bsd/kern/kern_newsysctl.c   #2 page-size reads not put to the MAC policies (sheng bring-up patch)
     *   iceddr_disp     bsd/dev/hakios_iceland_cpu.c   #11 MC0 (DDR) floor 2.5 GB/s while a display is lit (the governor's
     *                   word, read once like icecpu_ddr; jstockdale e60f57e facts)
     *   icesched_uitg   osfmk/kern/thread_group.c   #6 WindowServer's thread groups ui critical in the clutch
     *                   scheduler + pending-ageout fixes (UniXNU 06e5e42; coexists with icesched)
     */
    " icevm_pobal=1 icemem_iwarn=1 icevm_idlec=1 icegic_tmrpri=1 icepgsz_ro=1 iceddr_disp=1 icesched_uitg=1"
    /*
     * MSO (6 Dec, memory + storage lane): a TUNABLE (bool) read only by the kernel, on by default here (0 B on the line);
     * icemem_cwarn=0 on a line turns it off. Reader:
     *   icemem_cwarn    bsd/kern/kern_memorystatus.c   a daemon going clean at >= 80 % of its inactive memory limit is
     *                   warned then, before its idle demotion (method: UniXNU 400dbbb; written fresh, see the reader)
     */
    " icemem_cwarn=1"
    /*
     * GSR (6 Dec, shared-region lane): a TUNABLE (bool) read only by the kernel, on by default here (0 B on the line);
     * icesr_count=0 on a line turns it off. Reader:
     *   icesr_count     osfmk/vm/vm_map.c   counts the nested shared-region range each map pmap-unnests (vm.icesr_unnest)
     */
    " icesr_count=1"
    /*
     * kit2 APP3 (5 Dec, K3 = SURV7 plan §1, the owner's D9): one word per gain as APP2's, on by default here (0 B on the
     * line); name=0 on a line turns that one gain off. Readers:
     *   icewi_tgrel     osfmk/kern/work_interval.c   R3 a freed work interval releases its thread group (yzddmr6 983e447)
     *   icelid          bsd/dev/hakios_iceland_buttons.c   R4 lid hall on TLMM 98: level read and logged only (step 1)
     *   icegpu_dwb      bsd/dev/hakios_iceland_gpu.c   R5 DCVS holds 826 MHz 200 ms after a direct swap waited >= 8 ms
     *   icecpu_fpoll    bsd/dev/hakios_iceland_cpu.c   R6 8 ms raise-only polls between the 20 ms ticks while drawing
     *   icebat_hlth     bsd/dev/hakios_iceland_battery.c, iokit/Kernel/RedwoodBattery.cpp   R9 gauge health / cycles, checked
     *   icetsens_rr     bsd/dev/hakios_iceland_tsens.c   R10 a TSENS sample without its valid bit read again (up to 3)
     *   icebat_avg      bsd/dev/hakios_iceland_battery.c, iokit/Kernel/RedwoodBattery.cpp   R11 time left from a 60 s mean
     */
    " icewi_tgrel=1 icelid=1 icegpu_dwb=1 icecpu_fpoll=1 icebat_hlth=1 icetsens_rr=1 icebat_avg=1"
    /*
     * kit2 SAF2 (5 Dec): UniXNU core's union fixes (fdf81ea, BSD-2-Clause-Patent; the base under sheng's port), one word
     * each as APP2's, on by default here (0 B on the line); name=0 on a line turns that one off. bsd/vfs/vfs_lookup.c
     * prints each word's start line ("iceunion: <word>=1") and the rate-limited count lines. Readers:
     *   iceunion_lower  bsd/vfs/vfs_lookup.c   native-union-lower-directory: below a union directory only another
     *                   mount's directory (Safari.framework's symlink below gave getdirentries64 EINVAL)
     *   iceunion_rdeof  bsd/vfs/vfs_syscalls.c   native-union-readdir-eof: a union directory's end only after the one
     *                   below (+ the "union readdir:" lines of the first 48 switches)
     *   iceunion_bulk   bsd/vfs/vfs_attrlist.c   native-union-getattrlistbulk: bulk reads continue in the directory below
     */
    " iceunion_lower=1 iceunion_rdeof=1 iceunion_bulk=1"
    /*
     * kit2 APP3W (5 Dec, the ath12k object lane, SURV7 plan §1 R7): on by default here as APP3's; name=0 on a line turns it
     * off. Reader:
     *   iceath_pid0     bsd/dev/hakios_iceland_ath12k.c (asked by the Wi-Fi object, hakios app3w tools/ath12k-pid0.py)
     *                   R7 the data path's peer id 0 looked up (caihong a0c8c16 method)
     */
    " iceath_pid0=1"
    /*
     * kit2 WIFIRACE (5 Dec, the Wi-Fi join / leave race of runs saf2a and d5soak): on by default here; name=0 on a line
     * turns it off. Reader:
     *   icewifi_race    bsd/dev/hakios_iceland_ath12k.c   a join that ends after a leave is not handed to en0, and a
     *                   joined state with no association joins again (sheng c8f92b2 WifiNet.cpp method)
     */
    " icewifi_race=1"
    /*
     * kit2 WIFIRACE W1 (5 Dec, what the Wi-Fi link is): on by default here; name=0 on a line turns it off. Reader:
     *   icewifi_phy     bsd/dev/hakios_iceland_ath12k.c   the station's link (mode, width, streams, rate) answers Apple80211's
     *                   PHY_MODE and RATE (hakios_iceland_wifimenu.c); the radio's and the access point's capability logged
     */
    " icewifi_phy=1"
    /*
     * kit2 WIFIRACE loop fix (5 Dec, the Wi-Fi driver loop that span from the join / leave race on in runs d5soak and
     * saf2a): on by default here; name=0 on a line turns it off. Reader:
     *   icewifi_spin    bsd/dev/hakios_iceland_ath12k.c   the station takes en0's frames from its queue in every state, and
     *                   a loop that says "busy" with nothing moving waits for an interrupt (sheng c8f92b2 WifiProbe.cpp method)
     */
    " icewifi_spin=1"
    /*
     * kit2 WIFI3 (5 Dec, the Wi-Fi receive stall of install 7.5 at 20:23 and of runs cam3t, elda, g3dsp): on by default
     * here; name=0 on a line turns it off. Reader:
     *   icewifi_rxwd    bsd/dev/hakios_iceland_ath12k.c   joined with no frame received for 8 s is a lost link (the
     *                   station leaves and joins again, no radio restart), and the fallback join's 12 joins count from
     *                   the last DHCP lease (sheng c8f92b2 WifiNet.cpp check_input method)
     */
    " icewifi_rxwd=1"
    /*
     * kit2 WRJ C (6 Dec): icewifi_cc=XX (the regulatory country: asked of the firmware before the channel list, its
     * domain put on the radio's channels; bsd/dev/hakios_iceland_ath12k.c) is NOT in this list on purpose: a country
     * built in here would be a guess. It is a line word (13 B); without it nothing is sent, as before.
     */
    /*
     * kit2 NMR (5 Dec, the way back from NativeMetal): on by default here; agx-nmfb=0 on a line turns it off (strikes are
     * still counted and logged). Inert unless the line routes the render server with agx-nmv2=. Reader:
     *   agx-nmfb        iokit/Kernel/AGXAccelerator.cpp   two ends of WindowServer before its first swap turn agx-nmv2 off
     *                   for this boot (run wsnm1's abort loop; sheng's LegacyDisplayProbe.cpp fallback count, the method)
     */
    " agx-nmfb=1"
    /*
     * kit2 KFP (6 Dec, the GPU fast paths NativeMetal uses when Query offers them): on by default here; agx-kfp=0 on a line
     * turns both off (Query offers neither, methods 19 / 20 / 21 are unsupported as before). For an A/B in a RAM boot:
     * 2 the status page alone, 3 the manifest methods alone, 5 both and a manifest's untagged ranges cleaned too. Reader:
     *   agx-kfp         iokit/Kernel/AGXAccelerator.cpp   the read-only 'STAT' page (fences issued / retired, kept by
     *                   bsd/dev/hakios_iceland_gpu.c stat_write); SubmitManifest 19, GetSurfaceGen 20, SubmitManifestFlex
     *                   21 with the batched cleaning of a manifest's tagged import ranges (sheng's publishSharedStatus /
     *                   publishMappedScoped, caihong's PadA750CacheRanges batches: the methods)
     */
    " agx-kfp=1"
    /*
     * M16 (6 Dec, 16 KiB placement for user space on the 4 KiB kernel): on by default here; icevm16=0 on a line is
     * 7d51a24 exactly (only mmap() places on 16 KiB). Reader:
     *   icevm16         osfmk/vm/vm_map.c (TUNABLE)       every non-fixed placement in a 64-bit user map (Mach VM,
     *                   MAP_JIT and its random placement, mmap) and the executable's and dyld's slides in 16 KiB steps
     *                   (yzddmr6 15621aeb local/0107: the method)
     */
    " icevm16=1"
    /*
     * STOR (6 Dec, the storage transfer shape): on by default here; icestor=0 on a line turns all of it off, and each part
     * has a word of its own that wins over it (name=0 / name=1). Inert without iceufs_native=1. THE PATH CARRIES THE DATA
     * STORE'S WRITES TOO. Readers:
     *   icestor         bsd/dev/hakios_iceland_ufs.c   the default of iceufs_wave (256 KiB commands in waves of 4),
     *                   iceufs_tmo (10 s read / 30 s write deadlines), iceufs_aspin (no spin while the queue is busy),
     *                   iceufs_wkeep (a write's data stay in the cache); the storage archive reads it for icestor_lim (the
     *                   published transfer limits) and icestor_wave (1 MiB window chunks and Data stages)
     */
    " icestor=1"
    /*
     * K4T (8 Dec, the owner: "include all pre proven gains such as ... storage"; run trim1 PASS 7 Dec: 9.11 M pages unmapped in
     * 14.3 s, 0 failed): on by default here; iceufs_trim=0 on a line turns it off (the readers take anything but 1 as off).
     * STORAGE WRITE ON EVERY BOOT WITH THE DATA STORE READ-WRITE: SBC UNMAP of the blocks APFS frees, APFS's mount-time scan
     * of all free space included. Inert without iceufs_native=1, iceufs_write=1, the armed windows and a direct read-write
     * Data store. Readers (method: yzddmr6/onepluspad-2pro-macos c7c8bc3, its data-store-unmap on by default):
     *   iceufs_trim     bsd/dev/hakios_iceland_ufs.c   hakios_iceland_ufs_win_unmap_open: the store's page area inside
     *                   [W_DATA + 2, W_LOG) of LUN 0, after LUN 0 reports UNMAP (LBPME, VPD B0h, VPD B2h); the storage
     *                   archive (RamBlock ice3) reads it to advertise unmap and to unmap the whole pages of freed extents
     */
    " iceufs_trim=1"
    /*
     * DUMP (7 Dec, the end-of-run reset that landed in crash-dump mode, runs kinv0 / kgst1 / wb1): on by default here;
     * icepcie_stopsafe=0 on a line turns it off. Reader:
     *   icepcie_stopsafe  bsd/dev/hakios_iceland_pcie.c   the run's end waits 12 s for the Wi-Fi driver thread, and one
     *                     that has not ended keeps PCIe0 up for the quiesce after the other processors are off
     */
    " icepcie_stopsafe=1"
#endif /* XNU_TARGET_OS_OSX */
    "";

#if XNU_TARGET_OS_OSX
/*
 * ALL1 (29 Nov 2026): the word sets of the integration kernel kit2-all1 (pexpert/gen/bootargs.c PE_iceset_parse). NOT built
 * in: a set acts only when the line has iceset=<bits> (bit 0 set 1, bit 1 set 2, bit 2 set 3), and a word on the line
 * still wins. The lanes' words keep their own defaults; the sets only stand in for words the 970-byte tablet line has no
 * room for. "_user" words are read by user space too (kern.bootargs shows them after the line's), "_kern" words by the
 * kernel only. Tablet lines (build/runs/all1/lines): all1 (unattended) iceset=3, all1o (owner present) iceset=5.
 *   set 1, both lines: the GPU add-on's words (GPUADD agx-usecount=cb agx-present-sync=1 agx-bindcache=1, GPU2
 *          agx-cbsched=1; inert without their add-on) + log-gpu=1 (their unified-log lines). agx-usecount=cb is GPU2's alias
 *          of m2v-surface-use-cmdbuf=1 (the same code in addon-kit2-gpu2-1; GPUADD's PR #76 form in addon-kit2-cam3-1), so
 *          it stands for both. agx-scan-deadline= is left out: inert on this kernel (no fb-gpu hand-off), and kern.bootargs
 *          (1024 B) has no room for it on the owner-present line. STAB icepcie_force=1 icegpu_eco25=1 (icedsp_stopfirst=1
 *          is OUT: on the tablet the stop was not acknowledged; a line word brings it back); CAM3 icecam_cam3=63 (bcm=2 phyrst=1 trace=1
 *          catchup=1 bufs=6 rearm=70); GAINS-LD icedpu_ssip=1 (read only) icewifi_scanprio=1; K2's unattended set (k2 line)
 *          icebcopy_bounce=1 icecpu_keyboost=1 icepmap_batch=1 (two of them TUNABLEs, which read these sets too;
 *          icefb_finfo=1 is OUT: in QEMU it puts WindowServer in a crash loop, bars all1nu vs all1nf on 642f4b8 and K2's
 *          own k2on on 48c768c; a line word brings it back); PUD's (pud line) icecpufeat=1 icertc_pub=1 icecpu_shed=1 icegpu_tlbkeep=1 icegpu_subchk=1; CHK's umbrella
 *          icechk=0x7ff (= its three unattended lines chka 0x1c + chkb 0x60 + chkc 0x783; a CHK word on the line still wins);
 *          CHX's iceagx_ccprobe=1 (the GPU coherence probe, log only; iceagx_cc=2, iceagx_rosnoop and icesched_2pl stay out).
 *   set 2, unattended only: CAM3 icecam_test=1 (the camera-setup job's root 150-picture probe + JPEG, as cam3t / i688t).
 *          MERGE (kit2-all, 01 Dec): set 2 is now the merged kernel's gains set (below); icecam_test=1 is a line word again.
 *   set 3, owner present only: GAINS-LD iceiris_seek=1 iceiris_buf=1 (the seek test); CAM3's agx-surface64=1 (i689s); UH10's iceusbh_ma=2000
 *          keep_words=iceusbh (the line itself carries iceusbh=, which the base line has); K2's k2g gpu-bundle-system=1
 *          (with D1's bindfs union) agx-glbundle=1. Not in any set: K2's icekdp_usb=1 (its own k2d line: KDP needs the USB
 *          device console, which all1o gives to the host role, and with KDP a panic waits for lldb); STAB's icegpu_restart=2
 *          icegpu_hangtest=60 (OUT: the tablet's stabhr run failed "restart 1 FAILED at step 5 (secure mode)").
 */
const char PE_iceset1_user[] = "agx-usecount=cb agx-present-sync=1 agx-bindcache=1 agx-cbsched=1 log-gpu=1";
const char PE_iceset1_kern[] = "icepcie_force=1 icegpu_eco25=1 icecam_cam3=63 icedpu_ssip=1 icewifi_scanprio=1"
    " icebcopy_bounce=1 icecpu_keyboost=1 icepmap_batch=1"
    " icecpufeat=1 icertc_pub=1 icecpu_shed=1 icegpu_tlbkeep=1 icegpu_subchk=1"
    " icechk=0x7ff iceagx_ccprobe=1";
/*
 * MERGE (kit2-all, 01 Dec 2026; the owner: "merge and test all possible on tablet"): set 2 (iceset bit 1, so the lines say
 * iceset=10 with the install set) is now THE GAINS SET of the merged kernel: every word the lanes proved on the tablet, which
 * the main line (base 871 B + these 141 B) has no room for. ALL1's set 2 (CAM3's icecam_test=1, its unattended camera-test
 * job) leaves it: no kit2-final1-based line names set 2, and icecam_test=1 on a line brings it back. Kernel words only (each
 * read with PE_parse_boot_argn() by the kernel or the linked video object), so kern.bootargs gains nothing; a word on the line
 * still wins (name=0 turns one gain off for an A/B). Proofs (build/runs/auto/LOG.md JUDGE lines, 01 Dec):
 *   icedsp_irq=1                  DSP1 dsp1b: the DSP / battery threads on the IPCC interrupt (SPI 246)
 *   icewifi_irq=1                 WIFI1 wifi1: the Wi-Fi pump on PCIe0's iMSI (INTID 173)
 *   iceusb_tiers=1 iceusb_irq=1   USB1 usb1: piano's wait tiers and the DWC3 interrupt (INTID 165)
 *   icebt_irq=1                   BTT1 btt1: the BT pump on UART18 + the RX-wake pin
 *   icetherm_irq=1                PMT1 pmt1: the CPU governor's long rest on the TSENS thresholds
 *   icevideo_park=1 icevideo_irq=1 icegpu_dcvs_park=1   IRQA irqa1: the video poll parked, the Iris line, the DCVS park
 *   iceramp=1                     WS1 ws1 (the owner kept the ramp only): both governors' tick at an animation's start
 * NOT here (off unless a line names them): icetouch_irq (proven idle only: a tap test is pending), icebtn_irq / icebuttons
 * (an owner press test is pending), icep2 / icegl4_log, iceft / icefps_pipe / icegesture_wait /
 * icegesture_hz, icegpu_uifloor / icecpu_floor0 / icecpu_keyboost beyond the built-ins (dropped by the owner), icecallout
 * (a probe), the DP words (owner-present lines carry them).
 */
const char PE_iceset2_user[] = "";
const char PE_iceset2_kern[] = "icedsp_irq=1 icewifi_irq=1 iceusb_tiers=1 iceusb_irq=1 icebt_irq=1 icetherm_irq=1"
    " icevideo_park=1 icevideo_irq=1 icegpu_dcvs_park=1 iceramp=1";
const char PE_iceset3_user[] = "agx-surface64=1";
const char PE_iceset3_kern[] = "iceiris_seek=1 iceiris_buf=1 iceusbh_ma=2000 keep_words=iceusbh"
    " gpu-bundle-system=1 agx-glbundle=1";
/*
 * SIZE1 C1 (30 Nov 2026, owner "A" = OD-SZ4): set 4, iceset=8 (bit 3), the INSTALL SET: install-6.9's line
 * (build/install-s0/install6-9/install-6.9-args-tablet.toml, 68 words, 947 B; every word tablet-PASS) less what stays on
 * the line: the words user space reads from kern.bootargs (the GPU add-on's agx-mac-profile ci-mps metal-flow ca-free-wakeup
 * ca-triple-buffer and agx-usecount / agx-set; icessh, the sshd enabler's gate; icewl_root iceautofix iceidle_lock, which no
 * kernel code reads), the words the tablet tools check on the line itself (offline-legacy-gop=1, rtc-wait=1, icehid=1 and
 * icetouch=3 for tab-boot-s1.sh; launchd-disable=2 for the payload), and exec-log=0 stderr-log=0 gpu-addon=1 (built in
 * above). Each word here is read only by the kernel through PE_parse_boot_argn() / PE_parse_boot_arg_str() / a TUNABLE
 * (runs/size1/logs/line-readers.txt; the storage archive libsourcestorage.a reads native-source-storage / native-ufs-root /
 * data-persist through PE_parse_boot_argn too). Looked up after sets 3, 2, 1 and before the built-ins: a word on the line
 * (or in a test set) still wins. Cost: changing an install word needs a kernel; kern.bootargs and the panic log show only
 * the short line ("boot-args: iceset: set 4" at boot lists these). No user-space words, so kern.bootargs gains nothing.
 */
const char PE_iceset4_user[] = "";
const char PE_iceset4_kern[] =
    "debug=0x8 lowdma=0xf4800000 lowdma_mb=128 cpus=8 native-source-storage=1"
    " exec_deny=locationd,remotemanagementd icecpu=5 psci-panic-reset=20 iceufs=4 native-ufs-root=1"
    " iceufs_smmu=1 iceufs_write=1 data-persist=2 iceusb=1 icegpu=6 icegpu_persist=1 icegpu_metal=1"
    " iceagx_client=1 gpu-addon-daemons=1 vm-swapin-io=1 icewl=20 icetouch_dig=1 dpu-direct=1 icedsp=10"
    " iceaudio=1 icesmmu=1 icesnd=1 icesnddev=2 icesnd_loud=1 icepcie_lx=1 icewifi_net=1 disp-sleep=1"
    " icebl=2 icebt_tenc=3 aks_ext=1 iceld=12345 icebatt=6 iceufs_part=userdata iceufs_native=1"
    " iceusbh=469237687 iceusbh_ma=2000 icesdam=1 iceidle_panel=10 icewk_vt=1 icewk_map=1"
    " icecam=5 icepcie_force=1 icegpu_eco25=1 icecam_cam3=63";
#endif /* XNU_TARGET_OS_OSX */

/*
 * laneD (23 Nov): the lane's umbrella word, NOT built in. iceld=<ids> on a test line turns on the lane's gains whose one-
 * character id it holds (iceld=1: the Bluetooth kit; iceld=12: that and the next), so a test line needs 8 bytes for any one
 * gain (the i65t base leaves exactly that). Each gain also has its own word, which wins when it is on the line:
 *   1  icebt4=1         bt2..bt4 Bluetooth kit (hakios_iceland_bt.c, kern_exec.c icebt_t0)
 *   2  iceadsp_share=1  the sensor hub beside the audio kit on one ADSP (hakios_iceland_adsp.c, _sensors.c)
 *   3  icevideo=1       QcomIris (hakios_iceland_video.c; the object's own log-video= is NOT implied)
 *   4  icetone=1        the speakers' sound service again (hakios_iceland_adsp.c; with the line's icesnd=1 iceaudio=1 icesmmu=1)
 *   5  aks_peruser=1    per-user keybag handles answered kIOReturnNotFound (iokit/Kernel/MiniAppleKeyStore.cpp)
 * Without iceld= (and without the gain's own word) every gain is off: install65's behaviour.
 */
int PE_iceland_laned(char id);

/*
 * CHK (29 Nov, wave CH1): each caihong gain of the CHK lane has its own word (name=1, default 0, NOT built in); the tablet
 * line has room for ~90 B more only, so icechk=<mask> on a test line turns on the words that are not on it, as iceld= does
 * for laneD. A word on the line wins either way (name=0 turns it off under the mask). Bits: 0x1 iceshut_log, 0x2
 * icedk_nodock, 0x4 icefb_wcview, 0x8 icegop_latch2, 0x10 icegop_fencewait, 0x20 icewifi_idle, 0x40 icewifi_lqm,
 * 0x80 icebl_verify, 0x100 icecam_awb, 0x200 icetherm_stale, 0x400 icebatt_health.
 */
int hakios_chk_word(const char *name, unsigned int bit);
int
hakios_chk_word(const char *name, unsigned int bit)
{
	unsigned int v = 0, mask = 0;

	if (PE_parse_boot_argn(name, &v, sizeof(v))) {
		return v == 1;
	}
	return PE_parse_boot_argn("icechk", &mask, sizeof(mask)) && (mask & bit) != 0;
}

int
PE_iceland_laned(char id)
{
	char ids[16];

	if (!PE_parse_boot_arg_str("iceld", ids, sizeof(ids))) {
		return 0;
	}
	for (unsigned i = 0; i < sizeof(ids) && ids[i] != 0; i++) {
		if (ids[i] == id) {
			return 1;
		}
	}
	return 0;
}
