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
     * w4-audio: the audio kit's own settings on macOS, each read only once icedsp= / icesnd=1 is on the line
     * (bsd/dev/hakios_iceland_adsp.c): no progress marks over macOS's screen. They keep the tablet's line under its 970 bytes.
     * P123-95 (22 Dec 2026): icesnd_secs=0: the sound service has no time limit (with reset-after= it ends 12 s before the
     * restart); until then it was 3600 and all sound ended one hour after every start; icesnd_secs=3600 on a line = that.
     * icesnd_retry=3: after a failure (never after an amplifier alarm) the service starts again, 3 times at most, after 2,
     * 10 and 60 s (adsp.c snd_again); icesnd_retry=0 = never, as before.
     * P123-97: icesnd_tone=1: the built-in speakers' tone curve, compressor and limiter as in the owner's Linux, the ceiling
     * unchanged at -8 dBFS (adsp.c TONE97); icesnd_tone=0 = the flat path as before. THE OWNER HEARS IT BEFORE AN INSTALL.
     * P123-96: icemic_od=1: the bottom microphone is macOS's "Mic", opened beside the speakers while macOS records (adsp.c
     * mic_main); icemic_od=0 = "Mic" gives silence, as before. It replaces the test routes' icemic, icerec, icemic_then_snd,
     * icemic_at, icemic_secs, icemic_cmd, icemic_power, icemic_fsgen and icemic_svc (the last four were built in here).
     * P123-T3: iceamp_khz=400: the amplifiers' two buses, driven by hand, at the owner's Linux's 400 kHz (adsp.c amp_clock);
     * iceamp_khz=100 = as until then. (icesnd_rest=S, P123-T6, the DSP at rest while nothing plays, is 0 = off without a word.)
     */
    " icedsp_marks=0 icesnd_secs=0 icesnd_retry=3 icesnd_tone=1 icemic_od=1 iceamp_khz=400"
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
     * metal-flow=2 + the Settings fix and the power key would be 1005 of the 969 bytes; icess_ufswait=0 leaves the
     * line (it is built in below instead: kern-clean11 corrected the old "dead, no reader left" here -- its reader is
     * the SourceStorage archive object, and dropping it brought the 4 s UFS wait back, see lane C below), and these
     * three words, each read only by the kernel (PE_parse_boot_argn() or a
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
     * INST17R8 N-11 (17 Dec): =5 since, a MacBook's key (a tap sleeps the display, the next wakes it through the root
     * domain; a long press only logged); icehid_power=2 on a line goes back.
     * P123-105 (22 Dec): icehid_power_lock=0, the tap only darkens the screen and no longer types Control-Command-Q (the lock
     * screen cannot be left without a keyboard); icehid_power_lock=1 on a line types it again.
     */
    " icewi_any=1 icesched=1 icehid_power=5 icehid_power_lock=0"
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
     * S16 K4 CL-09 (15 Dec 2026): icepon=1 is no longer built in (STAB C-S9's PMIC power-on log is finished: it was read at
     * every boot, it gave its answer, nothing reads it any more). The reader (hakios_iceland_buttons.c icepon_thread) stays:
     * icepon=1 on a line still logs it. Saves 8 B of the built-in line.
     */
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
     *   icepm_lpm       iokit/Kernel/HakiosIcelandThermalLevel.cpp   G3 (surv10 rank 3): macOS Low Power Mode from
     *                   IOPMrootDomain ceilings the CPU domains (2227.2 / 2246.4 MHz) and the GPU DCVS (the ui floor's
     *                   level); Sheng PR #183 ShengPowerPolicy method, BSD-2-Clause-Patent, written there
     */
    " icevm_pobal=1 icemem_iwarn=1 icevm_idlec=2 iceid_mock=1 icegic_tmrpri=1 icepgsz_ro=1 iceddr_disp=1 icesched_uitg=1 icepm_lpm=1"
    /*
     * MSO (6 Dec, memory + storage lane): a TUNABLE (bool) read only by the kernel, on by default here (0 B on the line);
     * icemem_cwarn=0 on a line turns it off. Reader:
     *   icemem_cwarn    bsd/kern/kern_memorystatus.c   a daemon going clean at >= 80 % of its inactive memory limit is
     *                   warned then, before its idle demotion (method: UniXNU 400dbbb; written fresh, see the reader)
     */
    " icemem_cwarn=1"
    /*
     * S16 K4 CL-09 (15 Dec 2026): icesr_count=1 is no longer built in (GSR's counter of the nested shared-region range each map
     * pmap-unnests answered its question in 6 Dec's runs; it costs an atomic add on every unnest). The reader (osfmk/vm/vm_map.c,
     * TUNABLE icesr_count, default false) stays: icesr_count=1 on a line counts again (vm.icesr_unnest).
     */
    /*
     * kit2 APP3 (5 Dec, K3 = SURV7 plan §1, the owner's D9): one word per gain as APP2's, on by default here (0 B on the
     * line); name=0 on a line turns that one gain off. Readers:
     *   icewi_tgrel     osfmk/kern/work_interval.c   R3 a freed work interval releases its thread group (yzddmr6 983e447)
     *   (icelid, R4: the 10 Hz lid poll thread, its word and its table entry were removed 14 Dec 2026, CL-04; the folio lid will be an IRQ, not a poll)
     *   icegpu_dwb      bsd/dev/hakios_iceland_gpu.c   R5 DCVS holds 826 MHz 200 ms after a direct swap waited >= 8 ms
     *   icecpu_fpoll    bsd/dev/hakios_iceland_cpu.c   R6 8 ms raise-only polls between the 20 ms ticks while drawing;
     *                   PEER1 2.1 (8 Dec): =257 here (bit 256 of the same word, +2 B): QUANTUM_EXPIRY stamps also enter
     *                   the subdivision (yzddmr6 PR #146, BSD-2-Clause-Patent); =1..19 on a line = R6 exactly (no
     *                   stamps), =0 off, =256 alone masks to 0 = off
     *   icebat_hlth     bsd/dev/hakios_iceland_battery.c, iokit/Kernel/RedwoodBattery.cpp   R9 gauge health / cycles, checked
     *   icetsens_rr     bsd/dev/hakios_iceland_tsens.c   R10 a TSENS sample without its valid bit read again (up to 3)
     *   icebat_avg      bsd/dev/hakios_iceland_battery.c, iokit/Kernel/RedwoodBattery.cpp   R11 time left from a 60 s mean
     */
    " icewi_tgrel=1 icegpu_dwb=1 icecpu_fpoll=257 icebat_hlth=1 icetsens_rr=1 icebat_avg=1"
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
     * gain W1 (13 Dec, the flaky wake / boot auto-join: every on-air scan covered all channels): on by default here;
     * icewifi_fj=0 on a line turns it off. Readers:
     *   icewifi_fj      bsd/dev/hakios_iceland_ath12k.c hakios_iceland_wifi_fj()   bit 1: a named join scans the
     *                   network's held 2.4 / 5 GHz channel(s) first, a full scan only if it was not heard there
     *                   (itlwm #44 method, GPL: written fresh; bsd/dev/hakios_iceland_wifimenu.c wm_scan);
     *                   bit 2: scans are held while the firmware recovers (the driver object only)
     */
    " icewifi_fj=3"
    /*
     * gain W2 (13 Dec, an access point's information elements were cut at 384 bytes): on by default here;
     * icewifi_ie=384 on a line turns it off (as before). Reader:
     *   icewifi_ie      bsd/dev/hakios_iceland_ath12k.c hakios_iceland_wifi_ie()   bytes of an AP's information
     *                   elements the station keeps (384..1536; the shared record grew in
     *                   hakios_iceland_wifimenu.c / hakios_iceland_ath12k.c / hakios_iceland_wlan.c)
     */
    " icewifi_ie=1536"
    /*
     * kit2 WIFI3 (5 Dec, the Wi-Fi receive stall of install 7.5 at 20:23 and of runs cam3t, elda, g3dsp): on by default
     * here; name=0 on a line turns it off. Reader:
     *   icewifi_rxwd    bsd/dev/hakios_iceland_ath12k.c   joined with no frame received for 8 s is a lost link (the
     *                   station leaves and joins again, no radio restart), and the fallback join's 12 joins count from
     *                   the last DHCP lease (sheng c8f92b2 WifiNet.cpp check_input method)
     */
    " icewifi_rxwd=1"
    /*
     * P123-101: joined 15 s with 4 DHCP questions out and no answer in = the station leaves and joins again (3 times per start at
     * most); icewifi_dhcpfix=0 on a line = as before, =2 a test (the first join's DHCP answers are thrown away). Reader:
     *   icewifi_dhcpfix bsd/dev/hakios_iceland_ath12k.c   w2_dhfix()
     */
    " icewifi_dhcpfix=1"
    /*
     * P123-102: the radio gets one fixed address made from the unit's id (wifi_mac= and md1 fw/wlan_mac.bin first) instead of a
     * random one at every start; icewifi_mac=0 on a line = as before. Reader:
     *   icewifi_mac     bsd/dev/hakios_iceland_wlan.c   wlan_mac_fix(), given to the driver as wlan_mac.bin
     */
    " icewifi_mac=1"
    /*
     * P123-5G: off (=0) until one RAM start has shown 5 GHz, so the radio calls are exactly as before; icewifi_5g=1 on a line (or here)
     * lets the join take 5 GHz when the private network is heard there at -72 dBm or better (stays down to -76, 30 s hold, within
     * 20 dB of 2.4 GHz, not on radar channels), else 2.4 GHz; a failed or lost 5 GHz link = 2.4 GHz for the rest of the start.
     * icewifi_band= on a line still decides alone. Reader:
     *   icewifi_5g      bsd/dev/hakios_iceland_ath12k.c   w2_b5_word(), ice_b5_pick()
     */
    " icewifi_5g=0"
    /*
     * P123-WPA3 (7.21): built in at =2 (owner-approved): join WPA3-only networks by SAE and try SAE first on mixed networks
     * (WPA2 as fallback in the same join); icewifi_sae=0 on a line turns it off. Reader:
     *   icewifi_sae     bsd/dev/hakios_iceland_wifimenu.c   hakios_iceland_wifimenu_init(); the station: hakios base/tools/ath12k-sae.py
     */
    " icewifi_sae=2"
    /*
     * WIFI8 (8 Dec, the WCN7860 firmware hang of runs cam3t, elda and i76g): on by default here; name=0 on a line turns
     * it off. Reader:
     *   icewifi_wmiwd   bsd/dev/hakios_iceland_ath12k.c   WMI credits 0 for 5 s after a WMI command timed out: the device
     *                   is put in its RAM dump state and ath12k's recovery restarts the firmware (ath10k's method; the
     *                   driver object's tools/ath12k-wmiwd.py)
     */
    " icewifi_wmiwd=1"
    /*
     * WIFI8 (8 Dec): on by default here; name=0 on a line turns it off. Reader:
     *   icewifi_he      bsd/dev/hakios_iceland_ath12k.c   an access point that announces HE (802.11ax) is joined as HE
     *                   (the driver object's tools/ath12k-he.py); others as before
     */
    " icewifi_he=1"
    /*
     * WIFI8 (8 Dec): on by default here; name=0 on a line turns it off. Reader:
     *   icewifi_twt     bsd/dev/hakios_iceland_ath12k.c   with a TWT-responding HE access point the station is a TWT
     *                   requester and the firmware negotiates the wake times (tools/ath12k-twt.py; needs icewifi_he)
     */
    " icewifi_twt=1"
    /*
     * WIFI8 (8 Dec): on by default here; name=0 on a line turns it off. Reader:
     *   icewifi_eht     bsd/dev/hakios_iceland_ath12k.c   an access point that announces EHT (802.11be) is joined as EHT
     *                   on one link, no MLO / 6 GHz (tools/ath12k-eht.py; needs icewifi_he; untested: no Wi-Fi 7 AP)
     */
    " icewifi_eht=1"
    /*
     * WIFI9 W1 (8 Dec, the unanswered ADDBA requests of every run): on by default here; name=0 on a line turns it off.
     * Reader:
     *   icewifi_ba      bsd/dev/hakios_iceland_ath12k.c   dadawifi_grp 0x100 set: the access point's ADDBA requests are
     *                   answered, receive block-ack agreements (piano e108b9a's default; sheng answers none)
     */
    " icewifi_ba=1"
    /*
     * WIFI9 W2 (8 Dec): on by default here; name=0 on a line turns it off. Reader:
     *   icewifi_txlen   bsd/dev/hakios_iceland_ath12k.c   the station's transmit queue holds 512 frames, not 128
     *                   (tools/ath12k-txlen.py; Ath12kWifi a42666a / yzddmr6 e4a9b69 method; sheng keeps the queue)
     */
    " icewifi_txlen=1"
    /*
     * WIFI9 W3 (8 Dec): on by default here; name=0 on a line turns it off. Reader:
     *   icewifi_dmacache bsd/dev/hakios_iceland_ath12k.c  freed small DMA blocks (1..4 alignment units) kept on a stack
     *                   per size and taken back first, emptied before a request would fail (Ath12kWifi a42666a method)
     */
    " icewifi_dmacache=1"
    /*
     * WIFI9 W4 (8 Dec): on by default here; name=0 on a line turns it off (icewifi_rxring=2048 on a line: 2048). Reader:
     *   icewifi_rxring  bsd/dev/hakios_iceland_ath12k.c   the RX refill ring holds 1024 buffers, not 512 (tools/ath12k-rxring.py;
     *                   2048 does not fit the arena's high-water with margin; Ath12kWifi a42666a / yzddmr6 8e98fdf method)
     */
    " icewifi_rxring=1"
    /*
     * WIFI9 W5 (8 Dec): on by default here; name=0 on a line turns it off. Reader:
     *   icewifi_ba256   bsd/dev/hakios_iceland_ath12k.c   block-ack windows up to 256 on an HE link, 64 on HT / VHT
     *                   (tools/ath12k-ba256.py; yzddmr6 994c2e8 method; inert without an HE access point)
     */
    " icewifi_ba256=1"
    /*
     * WIFI9 W6 (8 Dec): on by default here; name=0 on a line turns it off. Reader:
     *   icewifi_csum    bsd/dev/hakios_iceland_net.c      TCP / UDP checksums by the radio both ways on en0, only with
     *                   icewifi_net=1 (sheng's way, huanmeng d789c90 wifi-hw-csum; the driver object's tools/ath12k-csum.py)
     */
    " icewifi_csum=1"
    /*
     * kit2 WRJ C (6 Dec): icewifi_cc=XX (the regulatory country: asked of the firmware before the channel list, its
     * domain put on the radio's channels; bsd/dev/hakios_iceland_ath12k.c) is NOT in this list on purpose: a country
     * built in here would be a guess. It is a line word (13 B); without it nothing is sent, as before.
     */
    /*
     * kit2 NMR (5 Dec, the way back from NativeMetal): on by default here; agx-nmfb=0 on a line turns it off (strikes are
     * still counted and logged). KERNB Task1 (9 Dec): armed under agx-nmone too (not only agx-nmv2). Readers:
     *   agx-nmfb        iokit/Kernel/AGXAccelerator.cpp   two ends of WindowServer before its first swap turn the routing
     *                   off for this boot (nmone cleared to AdrenoMetal, or agx-nmv2 off; run wsnm1's abort loop;
     *                   sheng's LegacyDisplayProbe.cpp fallback count, the method)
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
     * P123-90 (22 Dec 2026, survey delta-2026-12-22 B2): on by default here; iceufs_startwait=3000 on a line is the old fixed
     * 3 s wait (any N > 0 is N ms). Started by the root's wait, the storage thread looks every 20 ms for U-Boot's controller
     * and list (3 s at most) instead of sleeping 3 s. Reader:
     *   iceufs_startwait  bsd/dev/hakios_iceland_ufs.c   iceufs_run (the line "iceufs: start: the controller is ready after N ms")
     */
    " iceufs_startwait=0"
    /*
     * P123-90 D1 (23 Dec 2026, the confirm review of 22 Dec, CONFIRM-REPAIRS-2026-12-22.json storagestart/data D1; RC
     * agreed): on by default here, bit 1 only (bit 2, D3, is not in this kernel); iceufs_late=0 on a line is 4e84e4c8's
     * start. Acts only on the root's start route above (iceufs_startwait=0; iceufs_startwait=3000 leaves it out). Reader:
     *   iceufs_late     bsd/dev/hakios_iceland_ufs.c   iceufs_run (the line "iceufs: start: iceufs_late=1: a command may
     *                   take 5 s ..."), run() (slot 0 waits 5 s until TEST UNIT READY is answered) and probe() (READ
     *                   CAPACITY(16) gets TEST UNIT READY's 150 tries)
     */
    " iceufs_late=1"
    /*
     * DUMP (7 Dec, the end-of-run reset that landed in crash-dump mode, runs kinv0 / kgst1 / wb1): on by default here;
     * icepcie_stopsafe=0 on a line turns it off. Reader:
     *   icepcie_stopsafe  bsd/dev/hakios_iceland_pcie.c   the run's end waits 12 s for the Wi-Fi driver thread, and one
     *                     that has not ended keeps PCIe0 up for the quiesce after the other processors are off
     */
    " icepcie_stopsafe=1"
    /*
     * DEVS U2 (7 Dec, owner yes: the host role may follow a powered dock while it powers us): on by default here;
     * iceusbh_dock=0 on a line keeps the host role to "we source VBUS". Inert without the host stack's gate (iceusbh 0x80 +
     * 0x10 + 0x01). Reader:
     *   iceusbh_dock    bsd/dev/hakios_iceland_usbcon.c   the gate opens for a UFP partner while we sink (no VBUS, charger or PD
     *                   write; sheng QcomDwc3 cableChanged: the role from the partner type alone; yzddmr6 0aacd48: the
     *                   method); DOCK1: with DisplayPort on the plug (PAN, hakios_iceland_battery.c) the host stays USB 2,
     *                   the QMP PHY left to icedp
     */
    " iceusbh_dock=1"
    /*
     * PERF1 (8 Dec, the owner: "work from 1, 2, 3 for a new build"; runs/lxgain/REPORT.md): on by default here; name=0 on a
     * line turns that one off. Readers:
     *   icegpu_depfull  bsd/dev/hakios_iceland_gpu.c tables_build   item 1: the GX dependency votes set all of bits 31:14
     *                   (0x3ffff << 14, KGSL / Linux 3957fe87; sheng has none); =0 = 0x3fff << 14 as before
     *   iceddr_cpu      bsd/dev/hakios_iceland_cpu.c governor   item 2: MC0 (DDR) ONLY follows the CPUs' clocks (sheng
     *                   6b3365a's governor vote, kaanapali memlat map, bwmon 3-window step down); no SH0 / LLCC; =0 = as
     *                   before (iceddr_disp's floor alone). icecpu_ddr (SH0 + MC0) stays opt-in, off
     *   icegpu_fboost   bsd/dev/hakios_iceland_gpu.c dcvs_tick, NativeLegacyDisplay.cpp gpuWrote   item 3: a take-up still
     *                   waiting on its GPU fence 3 ms in holds DCVS's top level until the fence is back (<= 50 ms), and a
     *                   plain icegpu_dwb=1 holds the top level, not 826 MHz (sheng 875bfbd; Linux msm fence deadline;
     *                   yzddmr6 f442736); =0 = as before
     */
    " icegpu_depfull=1 iceddr_cpu=1 icegpu_fboost=1"
    /*
     * PERF1 item 4 (8 Dec, the owner: "Include all"; runs/portq/REPORT.md F3): the two ELD1 GPU words that were only behind
     * iceeld bits 0x400 / 0x1000, on by default here (the line's iceeld=511 never had them); a word on the line still
     * wins, so icegpu_dcvs8=0 / icegpu_wake=0 turn each off as before. Readers (bsd/dev/hakios_iceland_gpu.c dcvs_start):
     *   icegpu_dcvs8    the DCVS window 8 ms instead of 16 (one refresh of our 120 Hz panel; elden A830Dcvs.cpp windowMs 8,
     *                   iceland018 5489362 the 8 ms tick on SM8850, facts only); sheng's window stays 16 ms (its way, noted)
     *   icegpu_wake     the first work window after > 50 ms idle holds max(2 x clock, 578 MHz) for 50 ms (sheng
     *                   GpuPowerProbe.cpp:1996-1999 wake boost, BSD-2-Clause-Patent; iceland018 5489362)
     */
    " icegpu_dcvs8=1 icegpu_wake=1"
    /*
     * P123-108 (22 Dec 2026, the owner: packs 1 to 3): less power with small animations. icesw_run=0 on a line = as before.
     *   icesw_run       bsd/dev/hakios_iceland_cpu.c hakios_ui_slow() (the rule and its reasons), read by hakios_iceland_gpu.c
     *                   dcvs_tick() and the governor: after 4 pictures in a row 50 ms to 1.5 s apart, with no finger, pen or key for
     *                   1 s, the GPU's clock and the deep core rest come back when a picture's work is done, not 200 ms after it
     * P123-118: two of macOS's own programs see the graphics chip (iokit/Kernel/AGXAccelerator.cpp); =0 on a line = as before.
     *   iceagx_sgx      agx_name_sgx(): the names System Information > Graphics/Displays looks for; an off word of its own, because
     *                   other programs of Apple's may look for them too
     *   iceagx_stats    agx_perf_stats(): the GPU's load for Activity Monitor, made when it is read
     */
    " icesw_run=1 iceagx_sgx=1 iceagx_stats=1"
    /*
     * PERF1 item 5 (8 Dec, PORTQ O1): the boot boost instead of the boot cap; icecpu_boost=0 on a line = the boot as before.
     *   icecpu_boost    bsd/dev/hakios_iceland_cpu.c governor (hw1)   every domain at its thermal cap until 45 s of uptime
     *                   (lenzhang 085c4b4 piano-cpufreq-boost, BSD at that commit; iceland018 4b85b1e's 45 s, facts; sheng
     *                   has none); while it is on, iceeld's bit 0x80 no longer turns icecpu_storm (the 2227 / 2246 MHz boot
     *                   cap) on -- only icecpu_storm=1 named on a line. Thermal caps, icecpu_rise, TSENS checks still rule
     */
    " icecpu_boost=45"
    /*
     * P123-55 (23 Dec 2026): OFF by default here until a start has shown that it costs no time; icecpu_startcap=2219 on a line turns it on.
     *   icecpu_startcap bsd/dev/hakios_iceland_cpu.c governor   AABB: while the boost runs, domain 0 at most at level AA, domain 1 at BB
     * icecpu_ceil=2 (the same file: the ceiling looks 50 ms ahead instead of 100) needs no word here: icethermal=2 above means 1.
     */
    " icecpu_startcap=0"
    /*
     * P123-51 (7.21): built in at =4 (owner-approved); icecpu_gearoff=0 on a line turns it off. Inert without icethermal=2.
     *   icecpu_gearoff  bsd/dev/hakios_iceland_cpu.c gears_eff()   the CPU caps of the maker's shell gears come 4 gears (6 to 8 C) later, as in
     *                   his own high-performance mode: the first at a battery of 38 C, not 31; his safety gears and every chip trip as before
     */
    " icecpu_gearoff=4"
    /*
     * PERF1 item 6 (8 Dec, PORTQ O2): launchd's override merge in mode 3 by default (bsd/kern/kern_exec.c
     * native_owner_macos_launchd_disable, render1's mode 3: sheng 2061710 BootWatchdogPolicy.c's measured label list, each
     * label merged on its own -- 25 labels, mode 2 merges ~1 because of its pointer bug). A DATA-VOLUME WRITE as modes 1-2
     * (disabled.plist merged, never replaced; kept across boots, the way back is one boot with launchd-disable=4).
     * launchd-disable=2 on a line still wins and gives the old mode: THE INSTALL LINES CARRY launchd-disable=2 (and the
     * install payload refuses a line without it), so on an install line this default acts only once the line drops it.
     */
    " launchd-disable=3"
    /*
     * PERF1 item 7 (8 Dec, PORTQ O3): on by default here; icecpu_bootddr=0 on a line = as before. Reader:
     *   icecpu_bootddr  bsd/dev/hakios_iceland_cpu.c governor   while the boot boost (icecpu_boost) runs, MC0 (DDR) ONLY at
     *                   our 16500000 kB/s step from the APPS RSC; no SH0 / ACV / LLCC; the DDR paths take over at its end
     *                   (sheng 6b3365a governor BCM vote; iceland018 4b85b1e, piano boot-time: methods)
     */
    " icecpu_bootddr=1"
    /*
     * PERF1 item 8 (8 Dec, PORTQ O4): on by default here; iceufs_qos=0 on a line = as before. Inert without iceufs_native.
     * Reader:
     *   iceufs_qos      bsd/dev/hakios_iceland_ufs.c nat_qos_hold   no core retention (every idle WFI, idle hold bit 0x2,
     *                   osfmk/arm64/hakios_cpu_idle.c) while the native UFS queue has commands in flight (lenzhang 9646151
     *                   CpuQos.h, BSD at that commit: the method; sheng has none)
     */
    " iceufs_qos=1"
    /*
     * DPX item 1 (8 Dec, the owner: "Go for all four"; runs/lxgain/REPORT.md row 4): on by default here; icedp_hbr3=0 on a
     * line = S3 tops at HBR2 as before. Reader:
     *   icedp_hbr3      bsd/dev/hakios_iceland_dp.c s3_up / s3_link   HBR3 (8100 Mbit/s a lane) for a sink that offers it:
     *                   the QMP v8 serdes / VCO_DIV / swing values, MSA x3, audio ACR 3, MMCX nominal voted once (Linux
     *                   673a9c28 facts; sheng and piano have no HBR3); a failed HBR3 training falls back to HBR2
     */
    " icedp_hbr3=1"
    /*
     * DPX item 2 (8 Dec, owner yes to the LM pair + MERGE_3D write kind): on by default here; icedpo_4k=0 on a line = DP-out
     * at most 2560 wide on one mixer as before (anything but 1 is off). Inert without icedp_out. Readers:
     *   icedpo_4k       bsd/dev/hakios_iceland_dpu.c hakios_iceland_dpout_max_width / dpo_start   a mode wider than 2560 runs
     *                   on LM_4 + LM_5 (DMA pipe pair, each half the frame) into MERGE_3D_2, CTL_1 MERGE_3D_ACTIVE / FLUSH;
     *                   bsd/dev/hakios_iceland_dp.c s3_stream / mwhy: such a mode on the wide bus (pclk / 2), the
     *                   NativeLegacyDisplay DP-out list follows the width (Linux ca263e6f / f739c596 / 20206399 facts;
     *                   sheng has no DP-out)
     */
    " icedpo_4k=1"
    /*
     * DPX item 3 (8 Dec, the owner: "Go for all four"): on by default here; iceusbh_ss_dp=0 on a line = DOCK1 as before
     * (USB 2 beside any DP). Inert without the host stack's USB3 bit (iceusbh 0x800) and icedp. Readers:
     *   iceusbh_ss_dp   bsd/dev/hakios_iceland_dp.c s2_phy / s2_phy_undo   PAN mux 3 (pin D / F): Linux's USB3DP com_init
     *                   (DP_COM mode 3, the DP and USB3 resets released), the PHY's common part handed over at the undo
     *                   bsd/dev/hakios_iceland_usbcon.c ss_up / ss_down   the USB3 PCS beside DP's two lanes (Linux
     *                   usb_power_on); a failure = the PCS off, USB 2; 4-lane DP (mux 2) stays USB 2 (Linux f8180b17 /
     *                   c4a7027a / c52b0c08 / 4d79e018 / 4053889d facts; sheng has none)
     */
    " iceusbh_ss_dp=1"
    /*
     * DPX item 4 (8 Dec): on by default here; iceusbh_ddr=0 on a line = no USB DDR vote, as before. Inert without the
     * macOS host stack (iceusbh 0x80). Readers:
     *   iceusbh_ddr     bsd/dev/hakios_iceland_usbcon.c enter_host / leave_host   the host role's usb-ddr vote, AB 1000000 /
     *                   IB 2500000 kB/s (Linux dwc3-qcom USB_MEMORY_*_SS_BW), held through idle / U3 (Linux af09c5e2,
     *                   2c804d6f default); bsd/dev/hakios_iceland_cpu.c ddr_cpu_tick / ddr_disp_tick fold it into
     *                   MC0's one APPS vote. MC0 (DDR) ONLY: no SH0, no LLCC (sheng has no USB DDR vote)
     */
    " iceusbh_ddr=1"
    /*
     * APPS1 item 1 (8 Dec, the owner approved the Data write): on by default here; iceaplib=0 on a line = nothing done, Data's
     * Library/Apple stays the seed's link to the read-only template. Reader:
     *   iceaplib        bsd/kern/kern_exec.c native_owner_macos_aplib   once, before launchd: the template's Library/Apple copied
     *                   into a real directory of the owner Data volume (owners and modes kept), the link replaced by it, every
     *                   entry SF_RESTRICTED as in the template; later boots only look (Droid-VM/macOS-DroidVM 59ba19d
     *                   k27/TODO.md:449-450, facts: PackageKit's EROFS / Code=100 for Apple packages; sheng has none)
     */
    " iceaplib=1"
    /*
     * APPS1 item 2 (8 Dec, the owner: Spotlight / Dock Apps grid fix): on by default here; icevolgrp=0 on a line = none of it,
     * every reader as before. Readers:
     *   icevolgrp       bsd/kern/kern_exec.c native_owner_macos_volgroup   Data MNTK_SYSTEM|SYSTEMDATA, the root union and the
     *                   OS volume below MNTK_SYSTEM, the pair's volfs ids registered; bsd/vfs/vfs_attrlist.c getvolattrlist
     *                   MNT_ROOTFS + VOL_CAP_FMT_VOL_GROUPS for the pair; bsd/vfs/vfs_lookup.c / vfs_syscalls.c volfs and
     *                   openbyid: the union fallback, Data's ID 2 = "/", a peer-namespace ID to the peer once;
     *                   iokit/bsddev/IOKitBSDInit.cpp AppleAPFSVolume RoleValue / Role / VolGroupUUID where missing
     *                   (yzddmr6 PR #135 + f1a4b8e, APSL-2.0; sheng has none)
     */
    " icevolgrp=1"
    /*
     * SURV11 HM-06 (14 Dec, owner "all huanmeng gains"): on by default here; icepwbreach=0 on a line = PasswordBreachAgent is
     * started as before. Reader:
     *   icepwbreach     bsd/kern/kern_exec.c exec_denied   PasswordBreachAgent refused like an exec_deny name (EPERM); on sheng
     *                   it burns ~42 s of one core on every boot (aks_ref_key unsupported); huanmeng 0a1655c HANDOFF.md:49-58
     */
    " icepwbreach=1"
    /*
     * GAIN8 item 1 (8 Dec, SURV8 rank 2): on by default here; icebt_pawr=0 on a line = as before (anything but 1 is off).
     * Inert without icebt. Reader:
     *   icebt_pawr      bsd/dev/hakios_iceland_bt.c h2c command path   LE_Set_Event_Mask bit 40 (Enhanced Connection
     *                   Complete v2 / PAwR) cleared unless the chip's 0x2003 answer says PAwR: on the WCN7860 it stops all
     *                   LE ACL RX (yzddmr6 05415ef, BSD-2-Clause-Patent; sheng's QcaBluetooth #6 mask never sets it)
     */
    " icebt_pawr=1"
    /*
     * GAIN8 item 2 (8 Dec, SURV8 rank 3): on by default here; icewifi_rekey=0 on a line = as before. Inert with a Wi-Fi
     * object older than hakios wifi-gain8 (it never asks). Reader:
     *   icewifi_rekey   bsd/dev/hakios_iceland_ath12k.c   GTK / PTK rekeys kept while up: EAPOL encrypted after the PTK,
     *                   DISABLE_KEY before a replaced key, message 1 replay guard, PTK rekey installed while up (tools/
     *                   ath12k-rekey.py; GIT-LINCC 131f7de42e facts, no licence; sheng none)
     */
    " icewifi_rekey=1"
    /*
     * GAIN8 item 3 (8 Dec, SURV8 rank 4): on by default here; icesched_gpu=0 on a line = as before. Inert without icesched
     * (built in =1 above). Readers:
     *   icesched_gpu    osfmk/arm64/hakios_memtel.c (the word), osfmk/kern/sched_prim.c iceland_gpu_masks (choose_processor),
     *                   iokit/Kernel/AGXAccelerator.cpp (the note after a submission): the last non-WindowServer GPU
     *                   submitter prefers cpu7 for 100 ms, other threads avoid cpu7 meanwhile (sheng #177 BSD-2-Clause-
     *                   Patent, Adreno740 1b48524 MIT; idle-core choice, nothing bound)
     */
    " icesched_gpu=1"
    /*
     * GAIN8 item 4 (8 Dec, SURV8 rank 6): on by default here; iceagx_invul=0 on a line = as before. Inert with
     * iceagx_impinval=0. Reader:
     *   iceagx_invul    iokit/Kernel/AGXAccelerator.cpp invRetireOut / invGate   WaitFence's DC CIVAC walk of the listed
     *                   writable imports runs with the connection's lock dropped (descriptors retained, every other user
     *                   of the buffers and Submit gated meanwhile; Adreno740 #37 daaee62 / 7632809 / 44bedf0, MIT)
     * PEER1 item 1.4 (8 Dec): built in stays =1 (GAIN8's behaviour above); iceagx_invul=2 on a line (A/B first) adds Submit's own KINV walk in two phases (only when iceagx_impclean=0; KFIX's publish clean stays
     * locked, as #37 never unlocks its publish), the Query flags 128 (RW imports coherent: only when the cc
     * probe's write half passed with iceagx_rwsnoop=1, a line word) and 256 (BoMap's reserved==1 uncached probe),
     * and BoMap's refusal of a write-back writable import it cannot map coherently (Adreno740 #37 daaee62 Fix A /
     * a7bcaaa, MIT).
     */
    " iceagx_invul=1"
    /*
     * GAIN8 item 5 (8 Dec, SURV8 rank 9): on by default here; icerb_swap=0 on a line = as before. Reader:
     *   icerb_swap      bsd/kern/kern_shutdown.c reboot_kernel   the swapfile wait bounded to 10 x 1 s (watchdog pinged,
     *                   counters printed at the bound), a line on a second restart's EBUSY (xifan k27 0089 e5ba74fa40
     *                   facts, re-implemented; sheng none)
     */
    " icerb_swap=1"
    /*
     * GAIN8 item 6a (8 Dec, SURV8 rank 1): on by default here; iceabi27=0 on a line = as before. Reader:
     *   iceabi27        bsd/kern/kern_descrip.c sys_fcntl_nocancel   close-on-fork in fcntl: F_GETFD answers FD_CLOFORK,
     *                   F_SETFD sets / clears it (kept on guarded fds, kqueue, necp, Skywalk), F_DUPFD_CLOFORK (115)
     *                   (yzddmr6 d46d254 facts, APSL / BSD-2-Clause-Patent, re-implemented; probe 81a2e7b staged)
     */
    " iceabi27=1"
    /*
     * GAIN8 item 6b (8 Dec, SURV8 rank 1): on by default here; iceabi_chflg=0 on a line = as before. Reader:
     *   iceabi_chflg    bsd/vfs/vfs_syscalls.c fchflagsat   AT_UNIQUE refused with EINVAL (yzddmr6 d46d254 facts: the 27.3
     *                   kernel binary's mask; re-implemented)
     */
    " iceabi_chflg=1"
    /*
     * GAIN8 item 6c (8 Dec, SURV8 rank 1): on by default here; iceabi_fsctl=0 on a line = as before. Reader:
     *   iceabi_fsctl    bsd/vfs/vfs_syscalls.c fsctlat_internal   FSOPT_RESOLVE_BENEATH honoured (the lookup stays under
     *                   the fd) (yzddmr6 d46d254 facts, re-implemented)
     */
    " iceabi_fsctl=1"
    /*
     * GAIN8 item 7 (8 Dec, SURV8 rank 13): icegpu_slumber=<DDR MHz> is NOT built in: its code default 0 keeps today's
     * behaviour until the GAIN8 measurement step (runs/gain8/stage) has found OUR underrun-free host DDR floor; then
     * " icegpu_slumber=<that MHz>" goes here. Readers: bsd/dev/hakios_iceland_gpu.c slumber_arm (MINBW's zero GPU bus vote
     * at idle) and bsd/dev/hakios_iceland_cpu.c ddr_gpu_floor (the MC0 floor while lit; yzddmr6 eb1b431, BSD-2-Clause-Patent).
     * iceabi_pipe2 (GAIN8 item 6d, bsd/kern/sys_pipe.c) needs no entry here since INST18W12 K01: its code default is 1
     * (copyout + retval[0..1], UniXNU #381's method); iceabi_pipe2=0 on a line = copyout only.
     */
    /*
     * GAIN8 item 8 (8 Dec, SURV8 rank 20, owner-approved): on by default here; iceufs_q31=0 on a line = as before. A STORAGE
     * PATH change (the windows' writes ride this queue). Inert without iceufs_native=1. Reader:
     *   iceufs_q31      bsd/dev/hakios_iceland_ufs.c nat_start / win_sync / close_now   tags 1..31, the sync a flush
     *                   barrier, the queue's writes flushed at the close (yzddmr6 fa7326e + ecd21f9, BSD-2-Clause-Patent,
     *                   re-implemented); win_armed / win_inside / the whitelist untouched
     */
    " iceufs_q31=1"
    /*
     * S2 (13 Dec, survey surv10 storage-apps rank 3): on by default here; iceufs_reset=0 on a line turns it off and
     * restores the dead-on-stuck-slot behaviour. Inert without iceufs_native=1. Readers:
     *   iceufs_reset    bsd/dev/hakios_iceland_ufs.c nat_start (parse), nat_recover (host reset + requeue on a fatal
     *                   IS bit, a stuck slot, a write's missed deadline, a failed Hibern8 exit; yzddmr6 94a0e4a5
     *                   UfsReset.h over lenzhang db63836a RootRecover.h, BSD-2-Clause-Patent; see
     *                   bsd/dev/hakios_iceland_ufs_reset.h)
     *   iceufs_rtest    bsd/dev/hakios_iceland_ufs.c rst_test_sysctl: NOT built in; =1 on a line registers
     *                   machdep.iceufs_reset_test (write 1: drain, then the same reset; EBUSY unless idle)
     */
    " iceufs_reset=1"
    /*
     * DISP3 kit 1 (8 Dec, owner: Mirror Displays): on by default here; icedpo_mirror=0 on a line = DP-out takes full-size
     * swaps only, as before. Inert without icedp_out. Readers:
     *   icedpo_mirror   iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp validateSwap / kickOnce / publishDisplayAttributes
     *                   the DP-out display (icedpfake=4) takes scaled / letterboxed swaps (a mirror set's slave frames), the
     *                   copy scales them into the target, the bars black once per geometry (what the display claims
     *                   to macOS is icedpo_scale, code default 11, since P123-88A)
     *                   (Linux software mirror, facts; our w6-disp2 scaler; sheng has no second display)
     */
    " icedpo_mirror=1"
    /*
     * DISP3 kit 2 (8 Dec): on by default here; icedisp_mirror=0 on a line = the panel takes full-size swaps only (or
     * icedisp_scaler's, with that word), as before. Readers:
     *   icedisp_mirror  iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp validateSwap / kickOnce   the panel takes scaled
     *                   and letterboxed swaps (Mirror with the external display as master), copied into the panel's memory;
     *                   the direct pipes keep the unscaled frames (same method as icedpo_mirror)
     */
    " icedisp_mirror=1"
    /*
     * DISP3 kit 3 (8 Dec, owner yes: ~33 MB more wired RAM at 4K): on by default here; icedpo_dbuf=0 on a line = one DP-out
     * buffer, rewritten while scanned, as before; icedpo_dbuf=2 = the back buffer released one frame after the latch. Readers:
     *   icedpo_dbuf     bsd/dev/hakios_iceland_dpu.c hakios_iceland_dpout_target / _present / dpo_back_on   the back buffer in
     *                   window half 0, flips (SRC0 + CTL_1 flush) latched at INTF_0's vblank, the buffer on the screen never
     *                   written; NativeLegacyDisplay.cpp dpoPrep / dpoBegin / dpoClean (copies and blank frames to the
     *                   buffer not on the screen) (piano PianoDpu 3b3262a / 7eb5378 method, GPL; jstockdale b4be056 fact)
     */
    " icedpo_dbuf=1"
    /*
     * DISP3 kit 4 (8 Dec): on by default here; icedpo_wc=0 on a line = DP-out's buffers cached, each frame cleaned after its
     * copy, as before. Readers:
     *   icedpo_wc       iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp dpoSurface / dpoPrep / dpoClean   DP-out's
     *                   buffers write-combined (Normal non-cacheable, VM_WIMG_WCOMB), no clean after the copy (caihong
     *                   opd2404-scanout-memory.patch / tb710fu 0002 method, APSL; sheng copies cached + flush)
     */
    " icedpo_wc=1"
    /*
     * DISP3 kit 5 (8 Dec): on by default here; icedpo_vsync=0 on a line = DP-out's present tick a free 60 Hz timer, as before.
     * Readers:
     *   icedpo_vsync    iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp dpoTick / getRefreshAttributes; bsd/dev/
     *                   hakios_iceland_dpu.c hakios_iceland_dpout_refresh   the tick placed by INTF_0's frame counter and
     *                   line (read only), the link mode's rate reported (sheng GopFramebuffer d0848aa method, GPL-derived)
     */
    " icedpo_vsync=1"
    /*
     * DISP3 kit 6 (8 Dec, owner's yes 8 Dec: the DP bandwidth vote): on by default here; icedpo_bw=0 on a line = no MM0
     * vote, as before. Readers:
     *   icedpo_bw       bsd/dev/hakios_iceland_dpu.c dpo_bw (dpo_start / dpo_off); hakios_iceland_adsp.c
     *                   hakios_iceland_rpmh_bcm_aux   MM0 (mdp0-mem) voted from the APPS RSC for the panel + the DP
     *                   head before INTF_0 starts, the panel's share at the link's end (Linux dpu_core_perf, fact)
     */
    " icedpo_bw=1"
    /*
     * CAIHONG1 (8 Dec): timed present, on by default here; icedisp_tp=0 on a line = every validated swap taken at the first
     * kick, as before. Readers:
     *   icedisp_tp      iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp tpHold / tpFired (kickOnce)   a swap stamped for a
     *                   later refresh waits for it, by the panel's measured period and phase (vsync-lock); no register write
     *                   (breezeczz/UniXNU-caihong ff3f7ef PadDpuTimedPresent.inc method, itself from ios-on-switch-lmao,
     *                   GPL: re-implemented; sheng GopFramebuffer d0848aa timed present)
     */
    " icedisp_tp=1"
    /*
     * PEER1 (8 Dec, lane a items 3.1-3.4): on by default here; name=0 on a line = as before, each gain separately.
     * Readers:
     *   icepm_all      iokit/Kernel/IOServicePM.cpp iceland_pm_overrides   the D8 own-vtable override check for
     *                  every class, not only the USB host stack (UniXNU #350 b920e3a, BSD-2-Clause-Patent)
     *   icebat_acsync  iokit/Kernel/RedwoodBattery.cpp acSync / report    IOPMrootDomain AC state synced on the
     *                  first reading and on debounced edges (2 x 500 ms for 1->0), ChargerData published
     *                  (sheng #174 160a0ae, BSD-2-Clause-Patent; its SM8550 bypass not taken)
     *   icebatpack     iokit/Kernel/RedwoodBattery.cpp publishPack   the AppleSmartBatteryPack (ID=0) child +
     *                  BatteryData, design 13380 mAh from our DT (Allenwdk/UniXNU-uke PR #11 3e6e056,
     *                  BSD-2-Clause-Patent)
     *   icetouch_drain bsd/dev/hakios_iceland_touch.c icetouch_thread   stale edge reads: drain at 8, mask +
     *                  re-doze + 16->32 ms back-off at 16+, IRQ mode kept (sheng 0b165bd via huanmeng 22e2e6d,
     *                  BSD-2-Clause-Patent)
     *   icetouch_noise bsd/dev/hakios_iceland_touch.c read_report   widespread new-contact frames (7+ fingers out
     *                  of <= 3) isolated, one clean lift, 4 clean frames to resume (method of
     *                  ShengNovatekTouch c5987b8, Apache-2.0); icetouch_noise=0 on a line turns it off
     *   icetouch_mtp   iokit/Native/IcelandHid/IcelandHidProbe.cpp  2+ finger touch frames to a built-in Apple
     *                  multitouch trackpad device (MTCompactV7 0x31, HM-15; UniXNU-sheng f8e027fa,
     *                  BSD-2-Clause-Patent); icetouch_mtp=0 on a line turns it off
     *   icetouch_short bsd/dev/hakios_iceland_touch.c read_report   S12-015: 19-byte head read, the 42-byte tail only
     *                  when slot 2 has a finger or as a 1-in-16 check (yz abbf51fc method, BSD-2-Clause-Patent);
     *                  icetouch_short=0 on a line = every read 61 bytes
     *   icetouchrl     bsd/dev/hakios_iceland_touch.c icetouch_thread   S12-017: firmware info checked ~30 ms after a
     *                  display wake, a broken one reset + downloaded again (sheng 18528b1930 method); =2 forces one
     *                  recovery at the first wake (test); icetouchrl=0 on a line = off
     */
    " icepm_all=1 icebat_acsync=1 icebatpack=1 icetouch_drain=1 icetouch_noise=1 icetouch_mtp=1 icetouch_short=1 icetouchrl=1"
    /*
     * S18-PEN (16 Dec, owner's pen request): the stylus, built in OFF from INST17R5D (the owner has no pen; untested): the code stays,
     * icepen=1 icepen_palm=1 on a line = on (needs icetouch_dig=1, which is built in below). Readers:
     *   icepen         bsd/dev/hakios_iceland_touch.c read_report / pen_frame; iokit/Native/IcelandHid/IcelandHidProbe.cpp
     *                  startPen   the NT36536's pen block (report bytes 66..79, our Linux nt36xxx.c's layout) decoded and
     *                  published as a HID stylus (product 5): in range, tip, barrel buttons, x, y, pressure 0..16384, tilt
     *                  (method: yzddmr6/onepluspad-2pro-macos 7cd482ef03, BSD-2-Clause-Patent; values from our Linux/DT)
     *   icepen_palm    bsd/dev/hakios_iceland_touch.c touch_frame   no finger frame reaches macOS while the pen's tip is on the glass (+300 ms);
     *                  icepen_palm=0 on a line = fingers always pass
     * Not built in (default 0): icepen_scan=1..6 (pen scan host command, UNVERIFIED on this chip), icepen_flip=B (chip frame
     * mirror 1 x, 2 y), icepen_csum=0 (block checksum unchecked), icehid_pen_test=N (stylus self-test strokes, RAM test).
     */
    " icepen=0 icepen_palm=0"
    /*
     * PEER1 item 4.1 (8 Dec, SURV8 rank 18): on by default here; icewifi_msisl=0 on a line = as before (IOSleep).
     * Reader:
     *   icewifi_msisl   bsd/dev/hakios_iceland_ath12k.c   lx_sleep_ms in wifi_msisl_wait   the driver object's runtime
     *                   sleeps (lx_idle / completion waits inside a step) end on PCIe0's iMSI through WIFI1's iceirq
     *                   instead of a blind IOSleep; needs icewifi_irq=1 live (set 2), else as before (sheng c59b0a2,
     *                   PR #178, BSD-2-Clause-Patent: pSleep -> msiWait when an MSI is attached)
     */
    " icewifi_msisl=1"
    /*
     * PEER1 item 4.2 (8 Dec, SURV8 rank 24): on by default here; icenet_txst=0 on a line = as before. Reader:
     *   icenet_txst     bsd/dev/hakios_iceland_net.c   net_txst_count   outbound packets on en0 counted while en0
     *                   carries IFCAP_SKYWALK (macOS 27's compatibility nexus stops the legacy accounting; bytes stay
     *                   the family's dequeue count), so netstat / Activity Monitor see en0's sends (yzddmr6 813422a,
     *                   BSD-2-Clause-Patent; sheng counts RX only, as our icewifi_rx2 already measures)
     */
    " icenet_txst=1"
    /*
     * S16-K1 (15 Dec 2026, SURV14 C2-M12): the DPU's VSYNC interrupt on by default here; icedpu_vblirq=0 on a line = off (the poll as
     * before); =1 counts it only. cinst16's late-frame lane read "latch irq 915/915" only because its RAM line carried the word; the
     * install line did not. Reader:
     *   icedpu_vblirq   bsd/dev/hakios_iceland_dpu.c (INTF_0's vsync is TOP bit 25 on the panel's SPI 115)   iokit/Native/GopFramebuffer/
     *                   NativeLegacyDisplay.cpp startVbl: the display's tick and the latch are made at the vblank interrupt, the timer 50 ms
     *                   back-up.
     * The other K1 words (icefence_own, icefps_stage, icedisp_qorder, icedisp_retfix, icedisp_tpcal; iceagx_irqdone) are code default 1
     * in NativeLegacyDisplay.cpp, so they need no word here; =0 on a line turns each off.
     */
    " icedpu_vblirq=2"
    /*
     * P123-106 (22 Dec 2026): on by default here; iceidle_busy=0 on a line = only a finger and the side keys keep the panel's light on, as
     * before. Inert without iceidle_panel (set 4: 10 minutes). Reader:
     *   iceidle_busy    bsd/dev/hakios_iceland_backlight.c idle_tick: 150 or more new pictures in 10 s, two looks in a row (a film), and a
     *                   Bluetooth or USB keyboard or mouse in use restart the ten minutes; kern.icebl_idle says what the last look found
     */
    " iceidle_busy=1"
    /*
     * P123-64 (7.21): built in at =60 (owner-approved); icevrr=0 on a line turns it off. Reader:
     *   icevrr          bsd/dev/hakios_iceland_dpu.c (its last block): the panel at 60 Hz (=30: 30 Hz) once nothing was drawn, touched or pressed
     *                   for 1 s, full rate again with the first sign of a picture; checked by the panel's own counters; kern.icevrr
     */
    " icevrr=60"
    /*
     * P123-65 (7.21): built in at =144 (owner-approved); icepanel_hz=0 on a line turns it off. Reader:
     *   icepanel_hz     bsd/dev/hakios_iceland_dpu.c (the same block): the panel at 144 Hz from the display's start on, macOS is told so; 120 Hz
     *                   while a monitor runs, and for the rest of the boot after the first sign of trouble; kern.icevrr (panel=, full_mhz=)
     */
    " icepanel_hz=144"
    /*
     * KERNEL C c and item 19 (22 Dec 2026, reviewer's list for kernel C): tested words on by default here; each keeps its off word on a
     * line (the line wins, then an iceset, then this string: pexpert/gen/bootargs.c PE_parse_boot_argn). Readers:
     *   icegop_fencewait=1  iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp fenceWait() through hakios_chk_word: a late GPU
     *                       fence is waited for up to 1 s, not taken for done at 50 ms; icegop_fencewait=0 = 50 ms as before
     *                       (with the word here, icechk bit 0x10 no longer matters)
     *   icewifi_rxfill=3    bsd/dev/hakios_iceland_ath12k.c ice_rxfill_init (TUNABLES): bit 1 RX refill retry + bit 2 send limit
     *                       (bit 4, the level check, stays off); icewifi_rxfill=0 = as before; kern.icewifi_rxfill still changes it
     *   icewifi_wmm=1       hakios_iceland_wifi_wmm(): the WMM element and the router's queue settings; icewifi_wmm=0 = as before
     *   icewifi_rts=1       hakios_iceland_wifi_rts(): RTS threshold off ((u32)-1); icewifi_rts=0 = threshold 0 as before
     *   icessbs=1           osfmk/arm/commpage/commpage.c (item 16): user threads start with PSTATE.SSBS set where the cores have
     *                       FEAT_SSBS, the kernel keeps its guard (it7a's value; it7b was its control without the word);
     *                       icessbs=0 = clear as before
     *   kern.compressor_pool_multiplier=4  osfmk/vm/vm_compressor.c vm_compressor_set_size (item 19 step 1; until now a word on
     *                       svd1's line only): the compressor's page limit 46260 segments x 16 pages x 4 = 2960640 (was the
     *                       786432 floor of max_mem / 4 KiB); the pool itself is unchanged. Any value on a line wins
     *                       (=1 = as before; below 1 is taken as 1). Step 2 (a larger pool) is not here.
     * NOT here: winid (a line word only: on a sealed volume it panics) and icewifi_rxfail (a test: nothing without its word).
     */
    " icegop_fencewait=1 icewifi_rxfill=3 icewifi_wmm=1 icewifi_rts=1 icessbs=1 kern.compressor_pool_multiplier=4"
    /*
     * 7.21 built-in defaults (24 Dec 2026, owner-approved); each keeps its =0 off word on a line:
     *   icecsync_addr=1     osfmk/arm/caches.c: cache sync of pages adopted outside the window by VA instead of set/way
     *   icecpu_ceil=2       bsd/dev/hakios_iceland_cpu.c: look-ahead ceiling looks 50 ms ahead instead of 100 ms
     *   icedpo_direct=1     bsd/dev/hakios_iceland_dpu.c: external monitor pipe reads WindowServer's own picture
     *   icebatt_weak=1      bsd/dev/hakios_iceland_battery.c: report battery power when a weak source cannot keep up
     *   icebatt_halt=1      bsd/dev/hakios_iceland_battery.c: halt cleanly at critical low battery
     *   icebatt_haltthr=1   bsd/dev/hakios_iceland_battery.c: current critical low-battery halt threshold rule
     *   iceram_more=1       osfmk/arm64/arm_vm_init.c: reclaim validated outside RAM runs
     * Kept off/absent here: iceusbh_t8 (line test in Boot B), icevideo (line word: 0 Boot A / 1 Boot B), iceubwc_look (absent).
     */
    " icecsync_addr=1 icecpu_ceil=2 icedpo_direct=1 icebatt_weak=1 icebatt_halt=1 icebatt_haltthr=1 iceram_more=1"
    /*
     * 7.25 built-in defaults (25 Dec 2026, proven across 7.23+7.24 RAM boots and installed on 7.24);
     * each is read via PE_parse_boot_argn() only so =0 (or another value) on the boot line still wins:
     *   icedpu_ubwc=1       bsd/dev/hakios_iceland_dpu.c: hardware UBWC 6.0 decompression on DPU
     *   icebatt_slppoll=30000 bsd/dev/hakios_iceland_battery.c: 30s dark-wake battery poll
     *   iceagx_gl=1         iokit/Kernel/AGXAccelerator.cpp: OpenGL AGXSharedUserClient + AccelSurface
     *   icetouch_geni=1     bsd/dev/hakios_iceland_touch.c: 8 MHz QUP4 SE0 GENI SPI (with auto bit-bang fallback)
     *   icetouch_coal=8     bsd/dev/hakios_iceland_touch.c: TouchCoalesce stationary deadband (UniXNU #441)
     *   sched-daemon-ecore=1 osfmk/kern/sched_clutch.c: steer background daemons onto E-cores (UniXNU #442)
     *   icesns=1            bsd/dev/hakios_iceland_sensors.c: live ADSP QSH accel + lux ring
     *   iceappleid=1        kern_exec/hvg_sysctl/wlan/NativeAES: Apple ID / App Store auth support
     *   icehvvt=1           bsd/kern/hvg_sysctl.c: WindowServer vmm=1 under vmm-present=0 ADT
     */
    " icedpu_ubwc=1 icebatt_slppoll=30000 iceagx_gl=1 icetouch_geni=1 icetouch_coal=8 sched-daemon-ecore=1 icesns=1 iceappleid=1 icehvvt=1"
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
/*
 * INST18W3 (18 Dec 2026): set 1 carries the W3 RAM tests' diagnostics (no line had iceset bit 0 since S12-CLN CL-08), so a
 * W3-style case keeps w12h's line byte for byte apart from iceset=. No install line has bit 0 (install lines say iceset=10),
 * so set 1 never acts on an install.
 *   set 1 (bit 0), diagnostics, read only: iceswap=1 + iceswap_stat=15 (the swap / jetsam lines), iceufs_coh=1 (the
 *          read-only snoop probe, K12), iceufs_sha= LUN 0's GPT, userdata's inner GPT, the backup GPT and 512 MiB of
 *          userdata's image area (36684032+131072: below the Data window, written only by an install).
 * INST18W4: set 3 emptied again with the last W3 word: K02 icecprot, K04 iceswap_pol and K11 iceufs_pipe (and its
 * iceufs_rdstat diagnostic) left with their reverts (no gain on the tablet; no dead words).
 * INST18W5: set 3 emptied again: W4's icedtr=3 disp-sleep-test=430 (90799258) served the W4 A/B (census 0 tears on and off,
 * the display returned) and leave with it.
 */
const char PE_iceset1_user[] = "";
const char PE_iceset1_kern[] = "iceswap=1 iceswap_stat=15 iceufs_coh=1"
    " iceufs_sha=0:6,36683776:6,61853691:5,36684032:131072";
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
const char PE_iceset3_user[] = "";   /* S12-CLN CL-08: set 3 emptied (no line has iceset bit 2); INST18W5: again (set 1's note) */
const char PE_iceset3_kern[] = "";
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
    " iceagx_client=1 gpu-addon-daemons=1 vm-swapin-io=1 icetouch_dig=1 dpu-direct=1 icedsp=10"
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
 * icedk_nodock, 0x4 icefb_wcview, 0x8 icegop_latch2, 0x10 icegop_fencewait, 0x20 icewifi_idle, 0x40 icewifi_lqm
 * (KERNWA #3: flipped default-on in hakios_iceland_net.c, icewifi_lqm=0 off; this bit no longer gates it),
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
