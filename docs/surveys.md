# Survey conclusions

Read-only surveys of other ports and upstream repositories, condensed to what they changed for this port. Each
survey cited sources by repository, commit and line; GPL sources gave facts only.

| Survey (date) | Scope | Conclusion |
| --- | --- | --- |
| Bluetooth (27 Nov) | QcaBluetooth and its forks, sheng, piano, xiaomi17u, other SM8x50 ports | Bring the controller up before bluetoothd's first launch (sheng's worker waits for the Wi-Fi stage, capped at 15 s); ranked smaller gains for LE set-up and retries |
| UniXNU latest (27 Nov) | 11 UniXNU repositories, every branch | One merged macOS PR batch; nothing new for USB, camera or the A8xx GPU; gains came from piano and the keystore PRs |
| Unmerged work (27 Nov) | open and closed-unmerged PRs, fork-only branches | macOS code-signing defaults differ from the iPhone base config (kept as an owner decision); a backlight curve |
| xiaomi17u / piano (27 Nov) | u0er/unixnu-xiaomi17u, lenzhang/UniXNU-xiaomipad8pro | xiaomi17u has no licence (facts only); piano is BSD-2-Clause-Patent, portable with attribution |
| Linux delta (28 Nov) | the tablet's mainline Linux since the reference commit (facts only) | USB host power and PHY order, used for the USB host lanes that later passed |
| pudding (28-30 Nov) | SiLeDeAnSha/hakios-xnu-kernel-pudding (SM8850, iOS 27.2) | a second Adreno 840 driver; its warning on GPU reset after secure mode matched our failed restart variant; ECO bit differences tested (STAB3) |
| caihong (29 Nov) | breezeczz/UniXNU-caihong (SM8650) | NVRAM bank size and a SysCfg header (both adopted: CHK), the GPU texture usage answer behind the Photo Booth fix |
| Parked items (29 Nov) | NativeMetal for the A840 | worth it only if the cheaper GPU route leaves movement well below ~90 fps |
| NativeMetal (30 Nov) | the NativeMetal stack after the 29 Nov merges | needs a gen8 emitter and our GetStatus answer (next-kernel lane NMK); host spike first |
| DVFS (30 Nov) | CPU / GPU scaling: stock, Linux, ours, other ports | speed scaling is not what limits the UI today (GPU 4-9 % busy in the gesture test); smaller governor fixes listed |
| Size (30 Nov) | kernel and boot-line room | both walls are slots in Apple's prebuilt kernel collection plus the 970-byte rule; linked firmware moves to `__BOOTDATA`, dead code goes (SIZE1, the next-kernel series) |
| Final (30 Nov) | one last pass over every repository | the audio DSP stop-first failures are a DSP already fatal; the GPU restart skips one secure-world call; Apple ID sign-in is likely to work with the FairPlay helpers on, FaceTime likely refused |
