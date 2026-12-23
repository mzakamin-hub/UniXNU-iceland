/*
 * lane E (24 Nov 2026): the USB switches, one boot-arg word, iceusbh=<bits>. Every bit is off unless written on the
 * line; iceusbh=0 or no word: nothing of lane E runs, maps, allocates, writes or logs (the kernel is install-6.7's).
 *   0x01 TC    Type-C: the OPM side of UCSI over the SoCCP's GLINK channel (needs icebatt>=3, which opens it): PPM reset,
 *              notifications on, the connector status at every change (connected, partner, power direction, mode).
 *              Writes: GLINK messages to the charger firmware's UCSI owner only (no register, no bus).
 *   0x02 DP    DP alt mode, observed: PAN enable, every port notification decoded (mux, orientation, SVID, pin
 *              assignment, HPD) and acknowledged as Linux does. No display output (not in this lane).
 *   0x04 HOST  the DWC3 in the host role (iceusb=1 needed): the gadget is stopped, core soft reset, host port capability,
 *              the VBUS/session override off, the eUSB2 repeater's 19.2 MHz host clock forced (SPMI), and our own polled
 *              xHCI: reset, rings, ports, one device enumerated and named. Back to the device role (the console) after
 *              iceusbh_back s (default 120) or when the cable says so (0x10). Entered only while no computer holds the
 *              console (not configured for 15 s) and never in the first 60 s of the USB thread.
 *   0x08 HID   a boot-protocol keyboard (and a mouse, when IcelandHid has a pointer device) on the host port feeds
 *              iokit/Native/IcelandHid as its "K" / "A" lines (icehid=1 needed).
 *   0x10 OTG   the role follows the cable (needs 0x01 and 0x04): a peripheral (UCSI partner UFP) -> host; a computer
 *              (DFP) or nothing -> device. Without it only the time rule of 0x04 switches.
 *   0x20 VBUS  the OTG boost through the charger firmware, as the owner's Linux does it (qcom_battmgr OPLUS): only after
 *              the firmware's own OTG-enable notification, only with a cable in and NO charger or computer (USB online
 *              0, UCSI partner not DFP), never under 3600 mV / 15 % / outside 0..45 C, at most iceusbh_ma mA (default
 *              500, at most 2000) and iceusbh_vbus_s s (default 0 = no time limit, P123-98; 1200 = the old 20 minutes) per
 *              attach; off at once on any of the other limits.
 *   0x40 QEMU  (QEMU only; refused on a Qualcomm CPU) the host code of 0x04 on QEMU's qemu-xhci (PCI ECAM, BAR0).
 * With 0x04: iceusbh_at=S forces the host role ONCE, S s after the device start, whatever holds the console (sheng's
 * usb-host=<s>: the unattended test; no VBUS is made by it), and iceusbh_back=S (default 120) is the time in the host
 * role before the device role (the console) comes back, for the forced and the time rule (not the cable rule).
 * VBUS: iceusbh_ma=MA (100 .. 2000, default 500) the boost current limit, iceusbh_vbus_s=S (default 0 = no time limit,
 * at most 3600) the boost time an attach may have.
 * Lines start "iceusbh: ".
 *
 * USBH-B (27 Nov 2026), one more bit, default off like the rest:
 *   0x80 APPLE macOS's own USB host stack in the host role (needs 0x04): instead of our polled xHCI, the controller's xHCI
 *              registers become an IcelandUsbHostNub (iokit/Native/IcelandUsbHost/IcelandXhciHost.cpp) and Apple's
 *              AppleUSBXHCI runs on it as our three-override subclass IcelandXhciHost (sheng QcomDwc3Xhci, piano
 *              PianoXhciHost): IOUSBHostFamily, AppleUSBHub, IOUSBHostHIDDevice (keyboards, mice), IOUSBMassStorageDriver
 *              (sticks in Finder) on top, as on a Mac. The core interrupt (SPI 133) is the nub's; stream 0x40 gets an
 *              identity stage-1 context for coherent DMA (hakios_iceland_usbh_smmu.h); 0x08 HID is not used with it.
 *              With 0x10 OTG the role follows piano's host gate (PortRole.h hostGate, 8fa81796): a fresh UCSI status, a
 *              cable in, the partner a UFP (or cable + UFP) and we are the power source (CONNECTOR_STATUS bit 20);
 *              Debounce 1 s;
 *              a failed attempt is not repeated until the cable's generation changes (piano RoleSwitch).
 *              Own-bus guard (piano 8fa81796 PianoPower ownBus, needs this bit and 0x01): while UCSI says we source
 *              VBUS, the battery thread reports no external power and makes no charger write (our own VBUS is no charger).
 *              No VBUS write of any kind comes with this bit (0x20 is its own, separate owner decision).
 *
 * USBH-C (27 Nov 2026): with 0x80 (and 0x04) the kernel's power management also tells the USB host stack's own classes
 * about their own power changes, as Apple's kernel does (iokit/Kernel/IOServicePM.cpp iceland_pm_overrides: deviation D8);
 * without it AppleUSBXHCI never made its root ports. iceusbh_qback=S (QEMU only, with 0x40) takes the stack down S s
 * after its start, the tablet's way out, to test the leave path with ports and devices.
 * AppleUSBXHCI runs 3 interrupters and puts the transfers' events on interrupters 1 (I/O) and 2 (isochronous); our one
 * line is interrupter 0's, so the nub serves 1 and 2 after 0 on that line and by a poll every 4 ms
 * with interrupts off (IcelandXhciHost.cpp IcelandUsbHostNub).
 *
 * USBH-D (28 Nov 2026): Fedora's host-mode steps that our host path lacked, each its own bit, default off like the rest.
 * The reference is the owner's Fedora kernel 7.4.0-rc4-iceland-00833-g9045ca65b252 (build/wf/q92e/linux at 9045ca65, GPL-2.0:
 * facts only, file:line in each block), where OTG works with this adapter and a USB 3 stick.
 *   0x100 VBUSNOW  (with 0x20) the VBUS rule runs when the firmware speaks, as qcom_battmgr's cid_work: at once on the OTG
 *              enable notification 0x50, 500 ms after 0x51 / 0x53 (qcom_battmgr.c:2012-2035), every 2 s while a cable is in
 *              (OPLUS_CID_POLL_MS, :170-176, :3133-3161), the attach retry (AP enable) 3 s apart (:3142-3147); not only on the
 *              5 s tick. Plus reads: the USB bus voltage and current (0x32 / 1, 3: the props behind Fedora's voltage_now
 *              5079000 while hosting) 1 s after the boost and on every vbus line. No new kind of write.
 *   0x200 RPTRTUNE (with 0x04) the eUSB2 repeater's init as Fedora's at every host entry: EN_CTL1 0x46 = 0x80, TUNE_IUSB2 0x51 = 14,
 *              TUNE_HSDISC 0x53 = 7, TUNE_SQUELCH_U 0x54 = 4, TUNE_USB2_SLEW 0x55 = 2, TUNE_USB2_PREEM 0x57 = 3 (phy-qcom-eusb2-
 *              repeater.c:77-81, 141-194 with pmih0108-kaanapali.dtsi:94-97 "pm8550b" and kaanapali-oneplus-iceland.dts:1901-1915),
 *              each read back, the as-found values said first; then FORCE_EN_5 / FORCE_VAL_5 as before (:197-228).
 *              The same SPMI peripheral (PMIH0108 0xfd00, PPID 0x7fd) and channel as the 0x04 clock write; nothing else.
 *   0x400 DWC3HOST (with 0x04) the DWC3 bits Fedora's core gives the host role: GUCTL1.RESUME_OPMODE_HS_HOST (bit 10, DT
 *              snps,resume-hs-terminations; core.c:1449-1462), GUSB3PIPECTL.UX_EXIT_PX cleared (:663-708), GUCTL3.
 *              USB20_RETRY_DISABLE (bit 16) only on DWC_usb31 1.70a..1.80a (:1517-1535, GVERNUMBER read and said), and with
 *              0x800 the USB3 PHY's suspend allowed once the xHCI runs (host.c:65-77; dis_u2_susphy keeps USB 2's off).
 *   0x800 SS       (with 0x04) the QMP USB3 PHY in the host role, as Fedora's qmp-combo for kaanapali (= sm8750's USB3 tables,
 *              v8 offsets; phy-qcom-qmp-combo.c:2086-2217, 2735-2750, 3349-3392, 4138-4282, 4432-4517): GCC_USB3_PHY_GDSC on,
 *              the "phy" and "common" BCRs pulsed, aux / TCSR USB3 ref / com_aux / pipe clocks on (gcc-kaanapali.c:329-343,
 *              3046-3100, 3196-3206, 3419-3424; tcsrcc-kaanapali.c:36-48), DP_COM in USB3 mode with the plug's orientation
 *              (TLMM GPIO 60 = pmic-glink orientation-gpios, high = reverse: ucsi_glink.c:221-236, iceland dts:211), the
 *              serdes / TX / RX (both lanes) / PCS / PCS_USB tables, PCS started and ready; then QSCRATCH back to the PHY's
 *              PIPE clock (dwc3-qcom.c:700-720). Leaving: QSCRATCH to the UTMI clock again, the PHY stopped and powered down,
 *              its resets asserted and its clocks off. Every write read back where the register reads back.
 * Sheng (UniXNU sheng drivers/QcomDwc3 d4e96f32, BSD-2-Clause-Patent), the hardware reference, first: 0x200 = its repeater(init,
 * host) (QcomDwc3.cpp:176-203: enable + tuning table + the host clock), 0x800 = its superSpeedInit / qmpInit / selectUtmiClock
 * (:307-343, :216-221, :584; the generated QcomQmpUsb3.h); 0x400: sheng's setCoreRole (:666-684) has no GUCTL1 / GUCTL3 step (Fedora
 * alone); 0x100: sheng sources no VBUS (host only with a powered hub), so the owner's Linux is the only reference.
 * Lines start "iceusbh: " as before.
 *
 * UH8 (28 Nov 2026): uh7's first exchange failed at every speed (USB 2 Address Device cc 4, USB 3 GET_DESCRIPTOR transaction
 * error x5, no LS/FS connect; DWC_usb31 2.00a). Four more bits, default off, each with 0x04 (stripped without it), each one
 * line when it acts. Facts (GPL-2.0, values and order only) from the owner's Linux 9045ca65 (build/wf/q92e/linux).
 *   0x1000 M31HSD  the M31 eUSB2 PHY's XCFGI_199_192 (0x1bc) bit 4 HS_DISCONNECT_EN_TX = 1 (phy-qcom-m31-eusb2.c:62-63, the reset
 *              table :110-128, owner pick d4a1c8f7aa0f): in our reset table after COMMON0 SIDDQ = 0 and before UTMI_CTRL5 POR = 0,
 *              written and read back (both roles: the PHY's one init), and at each host entry set if found clear, said before /
 *              after. Sheng: SNPS eUSB2 PHY (SM8550), no such register; piano: no 0x1bc.
 *   0x2000 CLKGT   GCTL bit 0 DSBLCLKGTNG in the host role (STAR 4846132: CSR read timeouts against RAM clock-gating entry;
 *              drivers/usb/dwc3/core.c:1068-1082, core.h:1336 DWC31 2.00a = 0x3230302a): set after the host role reset when
 *              GHWPARAMS1 PWROPT (bits 25:24) is not 0, GVERNUMBER is 2.00a, the core is DWC_usb31 and not gadget-only.
 *              Linux sets it in both roles of a DRD core; this kit leaves the device role (the console) as it was: core_init
 *              clears it again on the way back. Stock Qualcomm UEFI host sets it too (piano usb-host.md:86, :157, BSD); sheng's
 *              setCoreRole (QcomDwc3.cpp:665-684) does not. GHWPARAMS1 / PWROPT are said once at the first host entry with 0x04.
 *   0x4000         (H3, no GCTL soft reset on a role switch): NOT in this kit (UH9 below has it).
 *   0x8000 AON     (with 0x800) READ ONLY: the QMP PCS_AON words (PHY + 0x2000 clamp, 0x2008 USB3 / 0x2010 DP AON toggle;
 *              offsets_v8 :2735, pcs-aon-v8.h:10-14) with PCS STATUS1, DP_COM TYPEC / MODE / RESET_OVRD and TLMM GPIO 60, once
 *              the PHY is started. Not the clear first planned: com_init's clear (qmp-combo.c:4205-4208) needs regs[]
 *              AON_TOGGLE entries, which kaanapali's qmp_v8_usb3phy_regs_layout lacks (only the n3 usb43 layout has them), and
 *              the owner's Arch, hosting a USB 3 stick, reads 01010101 in all three (28 Nov regdump). Sheng's QMP v6: none.
 *   0x10000 LOOK   read only: the root ports' PORTSC every 5 s in the host role (what a direct LS/FS keyboard does), with GCTL
 *              M31 0x1bc, the M31's status bytes 0x20 / 0x2c / 0x30 / 0x38 and QSCRATCH 0x58 on the tablet (raw hex; Arch's
 *              FS keyboard: root port 1 PORTSC 00000603); at the first look GUCTL / GUCTL1 / GUCTL2 / GFLADJ / GUSB3PIPECTL /
 *              LLUCTL0 / GCTL beside the Arch regdump's. The WCD9395 USB-SS switch (i2c3 0x0e) is NOT read: this kernel has
 *              no I2C path on i2c3 (QUP SE 0xa8c000); a line says so at the first host entry, with Arch's USB-mode values
 *              (020=09 403=98 404=14 405=00 413=01 415=c0 419=0d; reverse plug 403=f8 404=94). No WCD9395 write of any kind.
 * In QEMU (0x40) the M31 / GCTL / QMP / WCD9395 steps are the tablet's: one line says they are skipped; PORTSC is logged.
 *
 * UH9 (28 Nov 2026): uh8b's first transfer failed on both buses (USB 3: GET_DESCRIPTOR transaction error, 0 bytes; FS keyboard:
 * GET_DESCRIPTOR never completes, then Stop Endpoint gets no event) while Address Device's own SET_ADDRESS (no data stage)
 * worked on both. Seven more bits, default off, each needs 0x04 (stripped without it), each one line when it acts. Facts from
 * the owner's Linux 9045ca65 (GPL-2.0, values and order only) and piano e76e8079 (BSD-2-Clause-Patent); sheng first where it
 * has the step (UniXNU-sheng QcomDwc3 45f5ed4, BSD-2-Clause-Patent).
 *   0x4000 NOGRST  into the host role, no GCTL.CoreSoftReset when the core is DWC_usb31 1.90a or later (ours 2.00a): Linux
 *              __dwc3_set_mode pulses it only for DWC_usb3 or DWC_usb31 before 1.90a (core.c:212-234); piano hostSwitch's
 *              default policy is the same rule (package/PianoUsbHost/XhciHost.h:70-77, :212-216). Sheng's setCoreRole
 *              (QcomDwc3.cpp:665-675) always pulses it (SM8550's older core). The way back to the device role is unchanged.
 *   0x20000 DRST   into the host role, after the USB3 PHY's PIPE clock is the controller's: DCTL.CSFTRST (device role, RUN_STOP
 *              and the link-state request cleared), polled 20 ms x 10, then 50 ms -- Linux's core init resets the core with
 *              its PHYs up (core.c:1376-1384, dwc3_core_soft_reset :322-371); piano hostSwitch does it at every switch into
 *              host (XhciHost.h:140-211). Ours did its only DCTL reset at boot, with the UTMI clock as the PIPE clock.
 *   0x40000 GUCTL1 GUCTL1 bits 31 (DEV_DECOUPLE_L1L2_EVT) and 24 (DEV_L1_EXIT_BY_HW) as Linux's core init sets them on any
 *              role of a DWC_usb31 (core.c:1464-1500, core.h:279-282): Arch reads 81001c08, ours 00001c08. Device-side by
 *              name; here only to match Arch. Sheng / piano: no such step.
 *   0x80000 DPCOM  (with 0x800) DP_COM as Arch's working SuperSpeed stick session (03030303 mode, 00000000 reset override:
 *              qmp_combo_com_init's USB3DP case, qmp-combo.c:4225-4231, the probe default :5690), not USB3-only (:4242-4247,
 *              which only Arch's keyboard session used). qmp_combo_usb_power_on (:4440-4520) is the same in both modes.
 *   0x100000 BUSLK read only, with every 5 s PORTSC line: GSTS (b4 bus error address valid, b5 CSR timeout), GBUSERRADDR,
 *              GDBGLTSSM, MFINDEX, CRCR; slots 1-2 from DCBAAP: slot state, EP0 state + dequeue pointer, the 4 TRBs around
 *              it and the first 8 bytes of a Data Stage TRB's buffer (Apple's memory, read through the kernel's own map,
 *              only where pmap_valid_address says RAM). Once: GSBUSCFG0/1, GTXTHRCFG, GRXTHRCFG, QSCRATCH GENERAL_CFG, the
 *              first TX / RX FIFO sizes beside Arch's. Sheng logs GSBUSCFG0/1, GUCTL1, GDBGLTSSM the same way (QcomDwc3.cpp:
 *              28-36, :835).
 *   0x200000 TRACE read only: each root port's PORTSC change for the first 30 s of a host entry (every pass of the USB
 *              thread, 4 ms), at most 64 lines an entry, with ms since the entry: who moves a port to U3 and when.
 *   0x400000 IDLE  while in the host role every CPU idle is WFI, no PSCI CPU_SUSPEND core retention (the kernel's built-in
 *              iceidle=2 turns it on at 20 s; uh8b's iceidle lines count ~10^4 retentions a core per 30 s through both host
 *              sessions). Linux holds a 2 us CPU latency request while the controller hosts, after inbound transfers hung
 *              SM8850 with the CPUs allowed to idle deeper (dwc3-qcom.c:60-70, :186-205, :1093); no DT idle state meets 2 us
 *              (retention exit 129 / 130 us, kaanapali.dtsi:252-270). osfmk/arm64/hakios_cpu_idle.c hakios_iceland_idle_hold;
 *              released when the host role ends. No hardware register: the idle path's choice only.
 * In QEMU 0x4000 / 0x20000 / 0x40000 / 0x80000 and BUSLK's DWC3 words are the tablet's; BUSLK's xHCI part and TRACE run;
 * IDLE holds and logs (QEMU's PSCI is over HVC: iceidle never turns retention on there, so it changes nothing).
 *
 * UH10 (29 Nov 2026): uh9's trace put the root port in U3 (PORTSC PLS 3) 5-13 ms after its reset ended, on both buses, as
 * the new IOUSBHostDevice joined power management and before its first transfer completed. Only software writes PLS (with
 * LWS), and in the host role with 0x80 only Apple's AppleUSBXHCI writes PORTSC. Three more bits, default off, each needs
 * 0x80 + 0x04 (or 0x80 + 0x40 in QEMU), each one line when it acts:
 *   0x800000 WLOOK read only: AppleUSBXHCI's own 32-bit register writes go through IcelandXhciHost's override of its slot
 *              420 (__ZN12AppleUSBXHCI10regWrite32Eyjj by piano e76e8079 data/usb-xhci/abi-26C5035r-mac17j.json; the
 *              original still does the write): each write to a root port's PORTSC ("uh10 ps P: <before> Apple <value>"),
 *              to the command doorbell and to an EP0 doorbell ("uh10 db S: <value>"); at most 128 lines a host entry,
 *              none from interrupt context; the counts when the host role ends.
 *   0x1000000 NOU3 Apple's PORTSC write that asks for U3 (LWS, bit 16, with PLS 3) is written without LWS, so the port
 *              stays in U0 (xHCI 1.2 5.4.8: PLS is written only with LWS); every other bit as Apple wrote it. One line
 *              each. A workaround in our glue, not the cause: Apple's stack then believes a port suspended that is not.
 *   0x2000000 PMLOOK read only (iokit/Kernel/IOServicePM.cpp): each power change of a USB host stack service (the classes
 *              of iceland_pm_usb) as it starts: from -> to, the change flags, the driver / children / device desires and
 *              the temporary clamp; changes of state only (from != to), at most 128 lines a boot. Who asks a port or a
 *              device to go down.
 *   0x4000000 RESUME DIAGNOSTIC, A NEW KIND OF WRITE (ours, to PORTSC and a doorbell, while Apple's driver owns the
 *              controller): the USB thread (every 4 ms) finds an enabled root port in U3 within 3000 ms
 *              of the host entry or of that port's last reset, and takes it back to U0 by the xHCI rule as Linux does
 *              (9045ca65 drivers/usb/host/xhci-hub.c xhci_set_link_state :794-805 with xhci_port_state_to_neutral :444-448:
 *              RO + RWS bits kept, PLS replaced, LWS; USB 2 port: Resume, 40 ms (USB_RESUME_TIMEOUT include/linux/usb.h:338),
 *              U0 and the device's doorbell rung, :1546-1572; USB 3 port: U0, :1412-1428), then rings EP0 of the live slot on
 *              that port (target 1). One line each, at most 32 an entry. Apple is not told; it is a test of whether U0 lets
 *              the first transfer through, not a fix.
 * The first QEMU bar of this kit (uh10on, 29 Nov) showed Apple's regWrite32 carrying the doorbells but no PORTSC write, so
 * WLOOK / NOU3 also take slots 422 / 424 (regOr32 / regAnd32, the same piano data).
 *   0x8000000 PORTON a power-state floor in our glue (iokit/Kernel/IOServicePM.cpp computeDesiredState): a root port of
 *              Apple's stack (an AppleUSBHostPort of iceland_pm_usb's classes) always desires its highest power state, so
 *              it never takes itself down (the QEMU bar: each port went 3 -> 2 on its own "device" desire around its first
 *              enumeration, the U3 following). One line each, at most 32 a boot. A fix candidate in our glue: what Apple's
 *              port does in state 2 is not known from outside; if U3 still comes, it is not the port's power state.
 * And in UH9's bits: 0x200000 TRACE logs up to 8 ports, in QEMU every 4 ms for the first 31 s (was once a second: uh9's
 * QEMU "U3 at +1004 ms" was only its second sample); 0x100000 BUSLK finds the live slots in the DCBAA (Apple's slot IDs grow
 * with its retries; uh9 read slots 1 and 2 only), shows their slot / EP0 context words and the TRBs at dequeue - 1 .. + 2,
 * and with TRACE also looks at once when an enabled port enters U3.
 *
 * UH11 (29 Nov 2026): caihong (breezeczz/UniXNU-caihong, BSD-2-Clause-Patent; OnePlus Pad Pro OPD2404 / SM8650 on the same
 * 26C5035r collection) package/PadUsbDwc3.cpp:889-891 says its IOPMrootDomain stays at CurrentPowerState 0, so IOPM never
 * powers its root ports or devices, and powers them by hand (ensureHostTreePower :892-924: ports to 3, devices to 2) at host
 * entry after a 150 ms grace (:951-959) and on every poll (hostStats :1000-1001). Its run had nothing attached: the device
 * half was never exercised there. With the QEMU bars of 37ea873 (uh10c: PORTON alone, no U3 on any port; uh10b: U3 1.5 s after the first
 * EP0 doorbell) the port half is PORTON; these add the device half, a look, and two of caihong's DWC3 facts we lacked. Each
 * needs 0x80 + 0x04 (or 0x80 + 0x40 in QEMU), off by default, one line when it acts:
 *   0x10000000 DEVON  (iokit/Native/IcelandUsbHost/IcelandXhciHost.cpp iceland_xhci_devon): each IOUSBHostDevice below one
 *              of Apple's root ports whose power state is under 2 is told its port is on and set to 2 the way caihong does
 *              (:906-919: powerStateDidChangeTo(kIOPMPowerOn, 3, port) :913, then setPowerState(2) :914), once a
 *              device an entry, at most 8; at the host entry, at +150 ms, then every pass of the USB thread (4 ms) for 31 s
 *              and every 5 s after. Calls Apple's driver; no register of ours. "uh11 devon" lines.
 *   0x2000000 PMLOOK (above) also gives, read only, "uh11 pm" lines at the host entry, at +150 ms and at the first EP0
 *              doorbell (WLOOK's slot 420 view, any of 0x800000 / 0x1000000 / 0x2000000 / 0x10000000 learns it): IOPMrootDomain's
 *              power state (its CurrentPowerState), the host's, and each root port's with its device's ("-" none). Named
 *              objects' getPowerState() only, no dump.
 *   0x20000000 U3SPHY (this file's enter_host): GUSB3PIPECTL.SUSPHY (bit 17) stays cleared in the host role, as sheng
 *              (QcomDwc3.cpp:677-679, setCoreRole: cleared for both roles, never set again) and caihong (:855-856, its DTS
 *              snps,dis_u3_susphy) keep it; without the bit USBH-D (0x400 + 0x800) sets it after Apple's start as Linux does
 *              (9045ca65 drivers/usb/dwc3/host.c:76 dwc3_enable_susphy, core.c:111-128; kaanapali.dtsi:5052-5053 has
 *              dis_u2_susphy + dis_enblslpm, no dis_u3_susphy; the Arch regdump hosting a stick reads u3pipe 030e1002, bit
 *              17 set). A/B only.
 *   0x40000000 NOGRSTB (this file's core_role): with 0x4000 on a DWC_usb31 >= 1.90a, no GCTL.CoreSoftReset on the way back to
 *              the device role either (Linux core.c:212-234 __dwc3_set_mode applies its rule to every role switch; caihong
 *              setCoreRole :838-850 the same); not at a quiesce (the loader gets the port as before).
 */
#ifndef HAKIOS_ICELAND_USBH_H
#define HAKIOS_ICELAND_USBH_H

#define ICEUSBH_TC      0x01u
#define ICEUSBH_DP      0x02u
#define ICEUSBH_HOST    0x04u
#define ICEUSBH_HID     0x08u
#define ICEUSBH_OTG     0x10u
#define ICEUSBH_VBUS    0x20u
#define ICEUSBH_QEMU    0x40u
#define ICEUSBH_APPLE   0x80u
#define ICEUSBH_VBUSNOW 0x100u                  /* USBH-D */
#define ICEUSBH_RPTR    0x200u
#define ICEUSBH_DWC3    0x400u
#define ICEUSBH_SS      0x800u
#define ICEUSBH_M31HSD  0x1000u                 /* UH8 */
#define ICEUSBH_CLKGT   0x2000u
#define ICEUSBH_AON     0x8000u
#define ICEUSBH_LOOK    0x10000u
#define ICEUSBH_UH8     (ICEUSBH_M31HSD | ICEUSBH_CLKGT | ICEUSBH_AON | ICEUSBH_LOOK)
#define ICEUSBH_NOGRST  0x4000u                 /* UH9 */
#define ICEUSBH_DRST    0x20000u
#define ICEUSBH_GUCTL1  0x40000u
#define ICEUSBH_DPCOM   0x80000u
#define ICEUSBH_BUSLK   0x100000u
#define ICEUSBH_TRACE   0x200000u
#define ICEUSBH_IDLE    0x400000u
#define ICEUSBH_UH9     (ICEUSBH_NOGRST | ICEUSBH_DRST | ICEUSBH_GUCTL1 | ICEUSBH_DPCOM | ICEUSBH_BUSLK | ICEUSBH_TRACE | \
	                 ICEUSBH_IDLE)
#define ICEUSBH_WLOOK   0x800000u               /* UH10: iokit/Native/IcelandUsbHost/IcelandXhciHost.cpp */
#define ICEUSBH_NOU3    0x1000000u
#define ICEUSBH_PMLOOK  0x2000000u              /* UH10: iokit/Kernel/IOServicePM.cpp */
#define ICEUSBH_RESUME  0x4000000u              /* UH10: this file's USB thread */
#define ICEUSBH_PORTON  0x8000000u              /* UH10: iokit/Kernel/IOServicePM.cpp */
#define ICEUSBH_UH10    (ICEUSBH_WLOOK | ICEUSBH_NOU3 | ICEUSBH_PMLOOK | ICEUSBH_RESUME | ICEUSBH_PORTON)
#define ICEUSBH_DEVON   0x10000000u             /* UH11: iokit/Native/IcelandUsbHost/IcelandXhciHost.cpp */
#define ICEUSBH_U3SPHY  0x20000000u             /* UH11: this file's enter_host */
#define ICEUSBH_NOGRSTB 0x40000000u             /* UH11: this file's core_role */
#define ICEUSBH_UH11    (ICEUSBH_DEVON | ICEUSBH_U3SPHY | ICEUSBH_NOGRSTB)

/* the cable as UCSI tells it (battery thread -> USB thread): wants_host 1 / 0 / -1 (unknown), partner type, generation,
 * source: the power direction (1 we source, 0 we sink, -1 unknown) */
void hakios_iceland_usbh_cable(int wants_host, int partner, uint32_t generation, int source);

/*
 * USBH-B: the host gate, pure (piano lenzhang/UniXNU-xiaomipad8pro 8fa81796 package/PianoUsbHost/PortRole.h hostGate and
 * RoleSwitch::step / done, BSD-2-Clause-Patent; rewritten for our UCSI words). open: fresh (UCSI status valid), a cable in,
 * the partner a UFP (2) or cable + UFP (4), and we source VBUS, or (sinkhost: DEVS U2 iceusbh_dock=1, built in) the partner
 * does - a powered dock. A DFP (a computer) never.
 */
static inline int
iceusbh_gate_open(int fresh, int connected, int partner, int source, int sinkhost)
{
	if (!fresh || !connected || (partner != 2 && partner != 4)) {
		return 0;
	}
	return source == 1 || (sinkhost && source == 0);
}

struct iceusbh_gate {
	int wanted;                     /* the gate's last answer */
	uint32_t gen;                   /* the cable generation it was given for (a new one debounces again) */
	uint64_t since_ms;              /* since when it gives that answer */
	uint32_t failed_gen;            /* the cable generation + 1 of a failed host attempt; 0: none */
};

/* 1 go to the host role, -1 leave it, 0 stay. A host attempt that failed is not repeated on the same plug. */
static inline int
iceusbh_gate_step(struct iceusbh_gate *g, int open, int connected, uint32_t gen, int in_host, uint64_t now_ms,
    uint32_t debounce_ms)
{
	int want;

	if (!connected) {
		g->failed_gen = 0;
	}
	want = open && !(g->failed_gen != 0 && g->failed_gen == gen + 1);
	if (want != g->wanted || gen != g->gen) {
		g->wanted = want;
		g->gen = gen;
		g->since_ms = now_ms;
	}
	if (in_host && !want) {
		return -1;
	}
	if (!in_host && want && now_ms - g->since_ms >= debounce_ms) {
		return 1;
	}
	return 0;
}

static inline void
iceusbh_gate_failed(struct iceusbh_gate *g, uint32_t gen)
{
	g->failed_gen = gen + 1;
}

/*
 * U1-usb (iceusb_ucsi, built in on; =0 off): a host session ends only on a FRESH UCSI connector status (Linux ucsi.c's rule; yz
 * 6414644e / 3a7ddf24, BSD-2-Clause-Patent). A snapshot that is not fresh (the OPM restarted: status_valid 0, or UCSI failed)
 * leaves a standing session standing, for at most limit_ms; and it never gives the gate's recovery budget back (yz 9a47cd20:
 * the budget comes back at the unplug a fresh status reports).
 */
#define ICEUSB_UCSI_STALE_MS    30000u
static inline int
iceusbh_ucsi_hold(int rule, int fresh, int in_host, uint64_t stale_ms)
{
	return rule && !fresh && in_host && stale_ms < ICEUSB_UCSI_STALE_MS;
}

/* USBH-B, piano 8fa81796's own-bus guard: our own VBUS (UCSI: connected, we are the source) is no external power */
static inline int
iceusbh_own_bus(int apple, int fresh, int connected, int source)
{
	return apple && fresh && connected && source == 1;
}

/*
 * The VBUS rule, pure (the kernel and runs/laneE/tests/t-usbh.c use this one function): VBUS out only when every reading
 * was answered, a cable is in (OPLUS CID 1), USB online is 0 (no charger, no computer), the firmware has said OTG enable
 * (0x50) since the attach, UCSI does not say DFP, the battery is >= 3600 mV, >= 15 %, 0 .. 45 C, this attach's boost time
 * is under its limit (limit_s 0 = no time limit, P123-98) and the firmware has not refused a boost write.
 */
#define ICEUSBH_VBUS_MIN_MV     3600
#define ICEUSBH_VBUS_MIN_SOC    15
#define ICEUSBH_VBUS_MAX_C      45
struct iceusbh_vbus_in {
	int have, cid, online, sourcing, partner_dfp, refused;
	int mv, soc, deg_c;
	unsigned on_s, limit_s;
};

static inline int
iceusbh_vbus_ok(const struct iceusbh_vbus_in *v)
{
	return v->have && v->cid == 1 && v->online == 0 && v->sourcing && !v->partner_dfp && !v->refused &&
	       v->mv >= ICEUSBH_VBUS_MIN_MV && v->soc >= ICEUSBH_VBUS_MIN_SOC && v->deg_c >= 0 &&
	       v->deg_c <= ICEUSBH_VBUS_MAX_C && (v->limit_s == 0 || v->on_s < v->limit_s);
}

/*
 * The role rule, pure: 1 go to the host role, -1 leave it, 0 stay. Times in seconds since the USB thread's run, its last
 * configured moment and the last leave. otg: the cable decides (cable 1 host, 0 device, -1 unknown: stay).
 */
static inline int
iceusbh_role(int in_host, int otg, int cable, int partner, int failed, unsigned since_run_s, unsigned unconf_s,
    unsigned since_left_s, unsigned in_host_s, unsigned back_s)
{
	if (!in_host) {
		if (otg) {
			return cable == 1 ? 1 : 0;
		}
		return unconf_s > 15 && since_run_s > 60 && since_left_s > 30 && !(cable == 0 && partner == 1) ? 1 : 0;
	}
	if (failed) {
		return -1;
	}
	if (otg) {
		return cable == 0 ? -1 : 0;
	}
	return in_host_s > back_s ? -1 : 0;
}

#endif /* HAKIOS_ICELAND_USBH_H */
