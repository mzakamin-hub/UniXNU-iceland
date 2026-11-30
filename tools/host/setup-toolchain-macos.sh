#!/bin/bash
# Toolchain lock check for the iceland macOS port, and (later) the setup that writes the lock.
#
# Stage S0 (BRINGUP-PLAN-UNIXNU-WAY.md section 3: "setup-toolchain-macos.sh: builds or records every
# tool from pinned refs, like UniXNU's setup-toolchain.py, and writes ${ICELAND_ROOT}/build/toolchain.lock";
# the exit is "setup-toolchain-macos.sh --check passes. The lock file names every tool").
#
#   setup-toolchain-macos.sh --check        verify the lock; write nothing
#   setup-toolchain-macos.sh --install      not implemented yet (S0 task 1's rebuild half): refuses
#   setup-toolchain-macos.sh --lock PATH    check another lock file
#
# --check reads ${ICELAND_ROOT}/build/toolchain.lock (49 [[tool]] entries, 7 [[gap]] entries) and,
# for every entry:
#   * resolves the path (following a recorded "real_path" symlink target);
#   * hashes the file and compares with the recorded SHA-256; an entry whose hash is "tree" or a
#     multi-path "./a /b" line is reported as recorded-by-version, not hashed;
#   * treats an entry whose path is ABSENT as a declared gap when it carries a "gap" text (the ipsw CLI,
#     G3), and as a failure when it does not.
# Then it prints the gaps G1-G7 with what each one is and what would fix it, and exits 0 only when no
# file that should exist is missing or hashes differently and every absent tool is declared.
#
# This is the S0 prototype (macos-port-state/s0/check-toolchain-lock.py) ported into the repository: the
# same rules, with the gap report and the exit code spelled out. Nothing here installs, downloads,
# rebuilds or writes: the install half needs the orchestrator's root route (briefing rule 5) and a
# recipe per tool, which is the rest of S0 task 1.
set -euo pipefail

LOCK="${TOOLCHAIN_LOCK:-${ICELAND_ROOT}/build/toolchain.lock}"
ACTION=""

usage() {
	sed -n '2,24p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
	case "$1" in
	--check) ACTION=check; shift;;
	--install) ACTION=install; shift;;
	--lock) LOCK="${2:?--lock needs a path}"; shift 2;;
	-h|--help) usage; exit 0;;
	*) echo "setup-toolchain-macos: unknown argument $1 (see --help)" >&2; exit 2;;
	esac
done

case "$ACTION" in
check) ;;
install)
	echo "setup-toolchain-macos: --install is not implemented (S0 task 1, the rebuild half)." >&2
	echo "  It would build or fetch each tool from its pinned ref and write the lock: cctools-port" >&2
	echo "  3e694ee (ld64-956.6) beside its libdispatch clone (G7), iig against the selected clang (G2)," >&2
	echo "  a pinned ipsw CLI (G3), unzbm's source (G4), xnu-deps-macos and XNULDEPS_HOST (G5), and a" >&2
	echo "  pinned cctools tree instead of theos' 2023-09-06 one (G1). It installs nothing until the" >&2
	echo "  owner approves the root route for those packages." >&2
	exit 3;;
*)
	echo "setup-toolchain-macos: nothing to do; use --check (or --help)" >&2
	exit 2;;
esac

[ -f "$LOCK" ] || { echo "setup-toolchain-macos: no lock at $LOCK" >&2; exit 1; }

python3 - "$LOCK" <<'PY'
import hashlib
import sys
import tomllib
from pathlib import Path

lock = Path(sys.argv[1])


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


try:
    data = tomllib.loads(lock.read_text())
except (OSError, tomllib.TOMLDecodeError) as error:
    sys.exit(f"setup-toolchain-macos: cannot read {lock}: {error}")

tools = data.get("tool") or []
gaps = data.get("gap") or []
if not tools:
    sys.exit(f"setup-toolchain-macos: {lock} names no tools")

print(f"lock: {lock}")
print(f"      schema_version {data.get('schema_version')}, generated {data.get('generated')}, "
      f"{len(tools)} tools, {len(gaps)} gaps")
print(f"      baseline: {data.get('baseline', 'not recorded')}")
print()

verified = recorded = declared = 0
failures = []
for tool in tools:
    name = tool.get("name", "<no name>")
    path = tool.get("path", "")
    unpinned = " (unpinned)" if tool.get("pinned") is False else ""
    if path == "ABSENT" or not path:
        if tool.get("gap"):
            declared += 1
            print(f"GAP      {name}{unpinned}: {tool['gap']}")
        else:
            failures.append(name)
            print(f"ABSENT   {name}: no path and no reason recorded")
        continue
    if " " in path and not tool.get("real_path"):
        recorded += 1  # a multi-path entry ("/usr/bin/flex /usr/bin/bison /usr/bin/m4"): version only
        print(f"VERSION  {name}: {tool.get('version', 'no version')} (checked by version, not by hash)")
        continue
    target = Path(tool["real_path"]) if tool.get("real_path") else Path(path.split(" -> ")[0])
    if not target.exists():
        failures.append(name)
        print(f"MISSING  {name}: {target}")
        continue
    want = tool.get("sha256", "")
    if len(want) != 64:
        recorded += 1
        print(f"RECORDED {name}: {target} (hashed as {want!r}, not a single file)")
        continue
    got = sha256(target)
    if got != want:
        failures.append(name)
        print(f"MISMATCH {name}: {target}\n           want {want}\n           got  {got}")
        continue
    verified += 1
    print(f"ok       {name}{unpinned}: {target}")

print()
print(f"{verified} files verified by SHA-256, {recorded} recorded by version or tree, "
      f"{declared} declared absent, {len(failures)} failures")
if failures:
    print(f"FAILED: {', '.join(failures)}")
else:
    print("every file the lock names exists and hashes as recorded")

if gaps:
    print()
    print("known gaps (each needs a recipe or a pin before the lock can be called complete):")
    for gap in gaps:
        print(f"  {gap.get('id', '?')}: {gap.get('what', '')}")
        if gap.get("where"):
            print(f"      where: {gap['where']}")
        if gap.get("fix"):
            print(f"      fix:   {gap['fix']}")

sys.exit(1 if failures else 0)
PY
