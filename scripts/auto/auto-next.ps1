# AUTO (29 Nov, orchestrator; owner: "Build all kits and testing and results to be automated as much as possible you would
# be the only judge"). Runs the NEXT queued unattended case end to end, then exits so the orchestrator judges it:
#   staged q7 inserts -> collector -> run-one (gate: SDP, battery >= 25 %, QEMU lane) -> kit-failure check -> auto-judge.
# queue.txt: "<case> <watch-min>" per line; done.txt: "<case> <verdict> <time>". STOP file = do nothing.
$A = '${ICELAND_ROOT_WIN}\build\runs\auto'
$L = '${ICELAND_ROOT}/build/runs/auto'
$go = '${LEAD_DIR_WIN}\lead7'
function Note($m) { $s = "{0:dd MMM HH:mm:ss} {1}" -f (Get-Date), $m; $s | Out-File "$A\LOG.md" -Append -Encoding utf8; $s }
function Release-Lane($why) { if (Test-Path "$A\TABLET-FIRST") { Remove-Item "$A\TABLET-FIRST" -Force; Note "TABLET-FIRST cleared ($why): QEMU jobs may run" } }
if (Test-Path "$A\STOP") { Release-Lane 'STOP'; Note "STOP present: nothing run"; exit 10 }
$done = @(); if (Test-Path "$A\done.txt") { $done = Get-Content "$A\done.txt" | ForEach-Object { ($_ -split ' ')[0] } }
$next = Get-Content "$A\queue.txt" | Where-Object { $_ -match '^\s*[a-z]' } | Where-Object { $done -notcontains (($_ -split '\s+')[0]) } | Select-Object -First 1
if (-not $next) { Release-Lane 'queue empty'; Note "queue empty"; exit 0 }
$c = ($next -split '\s+')[0]; $w = [int](($next -split '\s+')[1]); if ($w -lt 8) { $w = 12 }
Note "next: $c (watch $w min)"
Note ("inserts: " + ((wsl -d Ubuntu-24.04 -- bash "$L/apply-inserts.sh") -join ' | '))
$has = ((wsl -d Ubuntu-24.04 -- bash "$L/has-case.sh" $c) -join '').Trim()
if ($has -ne '1') { "$c SKIP-no-case $(Get-Date -f HH:mm)" | Out-File "$A\done.txt" -Append -Encoding utf8; Note "${c}: no q7 case: skipped"; exit 4 }
$t0 = Get-Date
$col = Start-Process wsl -ArgumentList '-d','Ubuntu-24.04','bash',"$L/auto-collect.sh",$c,"$w" -WindowStyle Hidden -PassThru
Start-Process wsl -ArgumentList '-d','Ubuntu-24.04','bash',"$L/mem-probe.sh",$c -WindowStyle Hidden | Out-Null
& pwsh -File '${ICELAND_ROOT_WIN}\build\runs\k1\run-one.ps1' -Case $c -WatchMin $w
$r1 = (Get-Content "${ICELAND_ROOT_WIN}\build\runs\k1\run-$c.out" -Tail 1)
Note "${c}: run-one: $r1"
# 30 Nov: a boot that never started must not leave its collector waiting for the NEXT case's macOS (it pulled stab3 into sizet1)
function Stop-Collect { if (-not $col.HasExited) { Stop-Process -Id $col.Id -ErrorAction SilentlyContinue }; wsl -d Ubuntu-24.04 -- bash "$L/stop-collect.sh" $c | ForEach-Object { Note "${c}: collector $_" } }
if ($r1 -match 'not started') { Stop-Collect; Note "${c}: gate not met: left in the queue"; exit 5 }
$g = "$go\go-$c.out"
if ((Test-Path $g) -and ((Get-Item $g).LastWriteTime -gt $t0) -and (Select-String -Path $g -Pattern 'kit incomplete|go failed' -Quiet)) {
  Stop-Collect
  "$c KIT-FAIL $(Get-Date -f HH:mm)" | Out-File "$A\done.txt" -Append -Encoding utf8; Note "${c}: KIT FAILED before the reboot: STOP set"; New-Item "$A\STOP" -ItemType File | Out-Null; Release-Lane 'kit failure'; exit 6
}
if ($r1 -match 'go refused') { Stop-Collect; Note "${c}: go refused before the boot (not a kit failure): left in the queue"; exit 5 }
$col.WaitForExit(($w + 35) * 60000) | Out-Null
# the PC's own capture of the tablet's USB console has the whole boot (the macOS kmsg mirror keeps only the newest 1 MiB)
# pick by the console file's own time (a folder's time does not change when a file inside it grows)
$uc = Get-ChildItem '${LEAD_DIR_WIN}\usbcon-win' -Filter console.txt -Recurse -Depth 1 | Where-Object { $_.LastWriteTime -gt $t0 } | Sort-Object LastWriteTime -Descending | Select-Object -First 1
if ($uc) { Copy-Item $uc.FullName "$A\results\$c\console.txt" -Force; Note "${c}: USB console capture copied ($($uc.Directory.Name), $($uc.Length) B)" } else { Note "${c}: no USB console capture newer than the run's start" }
wsl -d Ubuntu-24.04 -- bash "$L/merge-kmsg.sh" $c | Out-Null
$v = ((wsl -d Ubuntu-24.04 -- bash "$L/auto-judge.sh" $c) -join '').Trim()
"$c $v $(Get-Date -f HH:mm)" | Out-File "$A\done.txt" -Append -Encoding utf8
Note "${c}: first-pass verdict $v (results/$c/VERDICT.txt)"
# 30 Nov: release the QEMU lane as soon as the queue is empty (it stayed held 01:37-03:15 when nothing re-launched this)
$done2 = Get-Content "$A\done.txt" | ForEach-Object { ($_ -split ' ')[0] }
$left = Get-Content "$A\queue.txt" | Where-Object { $_ -match '^\s*[a-z]' } | Where-Object { $done2 -notcontains (($_ -split '\s+')[0]) }
if (-not $left) { Release-Lane 'queue empty after the run' }
exit 0
