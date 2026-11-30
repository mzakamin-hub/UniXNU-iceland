#!/bin/bash
# AUTO (29 Nov, orchestrator): first-pass verdict for one case from rules/<case>.rules. The orchestrator reviews it.
# Rule lines:  MUST <file> <ERE>  |  MUSTNOT <file> <ERE>  |  INFO <file> <ERE>  |  EMPTY <file>   (files in results/<case>/)
# Plus the generic rules for every case: macOS came up, a kernel log was pulled, no panic / esr 0x96000010 / SMMU fault.
C=${1:?case}
A=${ICELAND_ROOT}/build/runs/auto
O=$A/results/$C; R=$A/rules/$C.rules
# prefer the merged kernel log (boot.txt head + last.txt tail) when the collector made one
K=kmsg.txt; [ -s "$O/kmsg-all.txt" ] && K=kmsg-all.txt
mask() { sed -E 's/([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}/<mac>/g' | cut -c1-220; }
fail=0; inc=0; out="$O/VERDICT.txt"; : > "$out"
say() { echo "$*" >> "$out"; }
say "case $C judged $(date '+%d %b %H:%M')"
if ! grep -q '^UP' "$O/boot.txt" 2>/dev/null; then say "INCOMPLETE: macOS never came up on Wi-Fi"; inc=1; fi
if [ ! -s "$O/$K" ]; then say "INCOMPLETE: no kernel log pulled"; inc=1; fi
if [ -s "$O/$K" ]; then
  n=$(grep -acE 'panic\(|esr 0x96000010|smmu[^ ]* FAULT|SMMU FAULT' "$O/$K")
  if [ "$n" -gt 0 ]; then say "FAIL generic: $n panic / esr / SMMU-fault lines"; grep -aE 'panic\(|esr 0x96000010|smmu[^ ]* FAULT|SMMU FAULT' "$O/$K" | head -3 | mask | sed 's/^/    /' >> "$out"; fail=1
  else say "ok   generic: no panic / esr 0x96000010 / SMMU fault ($(wc -l < "$O/$K") kernel lines)"; fi
fi
[ -f "$R" ] || { say "INCOMPLETE: no rules file $R"; inc=1; }
[ -f "$R" ] && while read -r kind file re; do
  case "$kind" in ''|\#*) continue;; esac
  [ "$file" = kmsg.txt ] && file=$K
  f="$O/$file"
  case "$kind" in
    EMPTY) if [ -s "$f" ] && grep -qv '^$' "$f"; then say "FAIL EMPTY $file: $(grep -cv '^$' "$f") entries"; head -3 "$f" | mask | sed 's/^/    /' >> "$out"; fail=1; else say "ok   EMPTY $file"; fi;;
    MUST) if [ ! -s "$f" ]; then say "INCOMPLETE MUST $file (no file): $re"; inc=1
          elif m=$(grep -aE -m1 -- "$re" "$f"); then say "ok   MUST $re"; echo "$m" | mask | sed 's/^/    /' >> "$out"
          else say "FAIL MUST $file: $re"; fail=1; fi;;
    MUSTNOT) if [ -s "$f" ] && m=$(grep -aE -m1 -- "$re" "$f"); then say "FAIL MUSTNOT $file: $re ($(grep -acE -- "$re" "$f") lines)"; echo "$m" | mask | sed 's/^/    /' >> "$out"; fail=1
          else say "ok   MUSTNOT $re"; fi;;
    INFO) say "info $file: $re: $( [ -s "$f" ] && grep -acE -- "$re" "$f" || echo 0) lines"; [ -s "$f" ] && grep -aE -m2 -- "$re" "$f" | mask | sed 's/^/    /' >> "$out";;
  esac
done < "$R"
if [ $fail = 1 ]; then v=FAIL; elif [ $inc = 1 ]; then v=INCOMPLETE; else v=PASS; fi
sed -i "1a VERDICT (first pass): $v" "$out"
echo "$v"
