# AUTO: automated tablet testing (29 Nov 2026, orchestrator)

Owner (29 Nov): "Build all kits and testing and results to be automated as much as possible you would be the only judge".

## Loop
The orchestrator launches `pwsh -File auto-next.ps1` as a background task. Each launch runs ONE queued case end to end
and exits; the completion wakes the orchestrator, who reads results/<case>/VERDICT.txt plus the evidence, gives the final
verdict (in LOG.md and STATE), and launches the next. Steps per case:
1. `apply-inserts.sh`: staged cases inserts/*.cases go into q7-oc.sh before gld1) (only while no q7 runs; backup in
   q7-backups/; bash -n or restore; applied files move to inserts/applied/).
2. `auto-collect.sh <case> <min>`: waits for macOS (last-ip), then read-only SSH pulls at +2 / +5 / +(min-2) min: the
   kernel log mirror (kmsg.txt), unified-log native-metal / OUT_OF_DEVICE_MEMORY lines (ulog.txt), crash-report names
   (crashes.txt), and the Core Image probe for GPU cases (probe-ci.txt). A pull is skipped if macOS is gone.
3. `run-one.ps1` (gate: SDP, battery >= 25 %, QEMU lane) -> q7 boot -> reset-after back to Arch.
4. Kit / go failure before the reboot -> KIT-FAIL and a STOP file (systemic; the orchestrator clears it).
5. `auto-judge.sh <case>`: generic (macOS up, kernel log pulled, no panic / esr 0x96000010 / SMMU fault) + rules/<case>.rules
   (MUST / MUSTNOT / INFO / EMPTY). First-pass verdict PASS / FAIL / INCOMPLETE -> done.txt.

## Files
queue.txt (unattended cases only), done.txt, LOG.md, results/<case>/, rules/, inserts/, lines/ (short copies),
mk-short.py, ci-one.sh (dispatch one reviewed branch, poll until really completed, download).

## Known constraint
Boot line: len(kernel_args joined) + 18 <= 970 (lead5 / lead6 checks), i.e. at most 952 B. gpa1 (976 B) failed at go.
Over-long held lines get short copies (mk-short.py) that drop only words the test does not judge.
