# AUTO loop (orchestrator, 30 Nov; owner: "minimize the time"): runs auto-next.ps1 case after case with no gap; while
# runs/auto/P69-ACTIVE exists it also waits for cases that p69.sh queues later. Ends on STOP, or on an empty queue with no P69.
$A = '${ICELAND_ROOT_WIN}\build\runs\auto'
function Note($m) { "{0:dd MMM HH:mm:ss} {1}" -f (Get-Date), $m | Out-File "$A\LOG.md" -Append -Encoding utf8 }
# never two runners: wait for an auto-next already running
while (Get-CimInstance Win32_Process -Filter "Name='pwsh.exe'" | Where-Object { $_.CommandLine -match 'auto-next\.ps1' }) { Start-Sleep 20 }
Note "auto-loop: start"
while ($true) {
  if (Test-Path "$A\STOP") { Note "auto-loop: STOP present: end"; break }
  $done = @(); if (Test-Path "$A\done.txt") { $done = Get-Content "$A\done.txt" | ForEach-Object { ($_ -split ' ')[0] } }
  $left = Get-Content "$A\queue.txt" | Where-Object { $_ -match '^\s*[a-z]' } | Where-Object { $done -notcontains (($_ -split '\s+')[0]) }
  if ($left) { & pwsh -NoProfile -File "$A\auto-next.ps1"; if ($LASTEXITCODE -eq 5) { Start-Sleep 120 }; continue }   # 5 = left in the queue: no tight retry loop
  if (Get-ChildItem "$A" -Filter 'P*-ACTIVE' -ErrorAction SilentlyContinue) { Start-Sleep 60; continue }
  Note "auto-loop: queue empty, no P*-ACTIVE pipeline: end"; break
}
