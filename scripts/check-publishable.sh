#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
#
# Look for anything this repository must never hold, in the working tree (default) or in every commit (--history).
# Generic patterns only; maintainers keep a private list of their own literals (serials, network names, host names)
# outside the repository and pass it with --literals FILE.
#
# usage: scripts/check-publishable.sh [--history] [--literals FILE]
# Exit status 1 when anything is found that scripts/publishable-allow.txt does not allow.
set -u
cd "$(dirname "$(readlink -f "$0")")/.."
HIST=0; LIT=""
while [ $# -gt 0 ]; do case $1 in --history) HIST=1;; --literals) LIT=$2; shift;; *) echo "unknown $1" >&2; exit 2;; esac; shift; done
ALLOW=scripts/publishable-allow.txt
FAILF=$(mktemp); trap 'rm -f "$FAILF"' EXIT

PATTERNS=$(cat <<'EOF'
email|[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}
ipv4-private|\b(192\.168|10\.[0-9]{1,3}|172\.(1[6-9]|2[0-9]|3[01]))\.[0-9]{1,3}\.[0-9]{1,3}\b
ipv4-cgnat|\b100\.(6[4-9]|[7-9][0-9]|1[01][0-9]|12[0-7])\.[0-9]{1,3}\.[0-9]{1,3}\b
tailscale|\.ts\.net\b|\btail[0-9a-f]{4,}\b
mac-address|\b([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}\b
user-path|/home/[a-z_][a-z0-9_-]*/|/Users/[A-Za-z][A-Za-z0-9_-]*/|[A-Za-z]:\\Users\\|/mnt/[a-z]/Users/|\\\\wsl\$
private-key|BEGIN [A-Z ]*PRIVATE KEY|ssh-(rsa|ed25519) AAAA
token|gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{30,}|AKIA[0-9A-Z]{16}|xox[baprs]-[A-Za-z0-9-]{10,}
credential-assignment|(password|passwd|passphrase|psk|wpa_psk)[[:space:]]*[:=][[:space:]]*["'][^"'$ ]{4,}
gpl-source|SPDX-License-Identifier:[[:space:]]*(GPL|LGPL|AGPL)|GNU (Lesser )?General Public License as published
apple-kernel-fixture|\.set[[:space:]]+__Z[A-Za-z0-9_]+(\.original)?,[[:space:]]*0xfffffff0
EOF
)

scan_text() {  # $1 = label, stdin = "path:line:text"
  local label=$1 hits
  hits=$(grep -v -F -f <(grep -v -E '^(#|$)' "$ALLOW" 2>/dev/null || true) || true)
  if [ -n "$hits" ]; then echo "== $label"; echo "$hits" | head -40; echo "$label" >> "$FAILF"; fi
}

files() { git ls-files -z 2>/dev/null || find . -path ./.git -prune -o -type f -print0; }

echo "-- patterns"
while IFS='|' read -r name re; do
  files | xargs -0 grep -I -n -H -E "$re" 2>/dev/null | scan_text "$name"
done <<< "$PATTERNS"

if [ -n "$LIT" ]; then
  echo "-- private literals ($(grep -c . "$LIT") entries)"
  files | xargs -0 grep -I -n -H -F -f "$LIT" 2>/dev/null | sed 's/:.*$/: (literal hit, text withheld)/' | scan_text literals
fi

echo "-- binary census"
bins=$(files | xargs -0 -I{} sh -c 'grep -I -q . "{}" 2>/dev/null || [ ! -s "{}" ] || echo "{}"')
[ -n "$bins" ] && { echo "binary files:"; echo "$bins"; echo binary >> "$FAILF"; }

echo "-- forbidden file kinds"
files | tr '\0' '\n' | grep -i -E '\.(bin|fw|mbn|elf|img|ipsw|dmg|kc|macho|metallib|dylib|tbd|o|a|zst|p12|pem|key)$|kernelcache|dyld_shared_cache' | scan_text forbidden-files

if [ $HIST = 1 ] && git rev-parse -q --verify HEAD >/dev/null; then
  echo "-- every commit"
  for c in $(git rev-list --all); do
    git log -1 --format='%an <%ae>|%cn <%ce>' $c | grep -v -x -F 'mzakamin-hub <mzakamin-hub@users.noreply.github.com>|mzakamin-hub <mzakamin-hub@users.noreply.github.com>' | sed "s/^/$c identity: /" | scan_text identities
    while IFS='|' read -r name re; do
      git grep -I -n -E "$re" $c 2>/dev/null | scan_text "$name@${c:0:12}"
    done <<< "$PATTERNS"
    [ -n "$LIT" ] && git grep -I -n -F -f "$LIT" $c 2>/dev/null | sed 's/:[0-9]*:.*$/: (literal hit, text withheld)/' | scan_text "literals@${c:0:12}"
    git diff-tree --root -r --numstat $c | awk '$1=="-"' | sed "s/^/$c binary: /" | scan_text "binary@${c:0:12}"
  done
fi
if [ -s "$FAILF" ]; then echo "FOUND: $(sort -u "$FAILF" | tr '\n' ' ')"; exit 1; fi
echo "CLEAN"
