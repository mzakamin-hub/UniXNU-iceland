#!/bin/bash
# Promote a prelink candidate into the iceland collection, with UniXNU's regression policy.
#
# Stage S3 (BRINGUP-PLAN-UNIXNU-WAY.md section 3: "candidate-then-promote with its regression policy:
# fail on any new unresolved or stubbed symbol, and on any change to the closure; keep the previous
# version under prelink/<tag>/; write a prelink.record.json"). The policy itself is UniXNU's
# scripts/unixnu/kernel.py check_prelink_regressions()/prelink() at 848a97b: a run produces a candidate,
# the candidate is checked, and only then does it become the collection. The code here is ours.
#
#   prelink-promote.sh --check                 audit the collection in place, promote nothing
#   prelink-promote.sh --check --candidate DIR  audit DIR against the collection; say what would happen
#   prelink-promote.sh --candidate DIR --tag T  check, then promote
#   prelink-promote.sh --tag T                 audit the collection and record what it is (no move)
#
# A candidate is the directory m2-prelink.sh leaves behind: kernel.macho, kernel.json and
# kernel.map.json. That is the interface between the two tools, because m2-prelink.sh has its paths
# hard-coded (${ICELAND_ROOT}/build/xnuprelink/m2-prelink.sh:7-10): run it, then promote its output.
#
# What is checked (nothing is promoted when any of it fails):
#   format MH_FILESET; candidate_written true; allow_missing false
#   mapping_complete true
#   missing {} and stubbed {} (empty tables: no new unresolved or stubbed symbol)
#   the closure count equal to the current collection's, or to --expect-closure N
#   candidate_sha256 equal to the SHA-256 of the bytes
#   the native kernel the report names equal to --kernel (its SHA-256), or to --expect-kernel-sha
#   the candidate's bytes different from the current collection's (unless --allow-identical)
#
# Promotion is two moves and one record: the current kernel.macho/.json/.map.json go to
# <collection>/<tag>-pre/ (or --keep-current TAG), the candidate's three files are copied into
# <collection>/, and prelink.record.json says what was checked and what the SHA-256s are. Nothing is
# written anywhere else: the collection lives outside every repository (${IPSW_DIR} by default),
# because it is Apple-derived.
#
# usage: prelink-promote.sh [--check] [--candidate DIR] [--tag TAG] [--collection DIR]
#                           [--keep-current TAG] [--kernel PATH] [--expect-kernel-sha SHA]
#                           [--expect-closure N] [--allow-identical]
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
COLLECTION="${COLLECTION:-${IPSW_DIR}/macos-27.3-26C5035r/prelink}"
KERNEL="${KERNEL:-${ICELAND_ROOT}/research/xnu-macos/BUILD/obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837.unstripped.noctf}"
CANDIDATE=""
TAG=""
KEEP_CURRENT=""
EXPECT_KERNEL_SHA=""
EXPECT_CLOSURE=""
CHECK=0
ALLOW_IDENTICAL=0

die() { echo "prelink-promote: $*" >&2; exit 1; }
note() { echo "prelink-promote: $*"; }

while [ $# -gt 0 ]; do
	case "$1" in
	--check) CHECK=1; shift;;
	--candidate) CANDIDATE="${2:?--candidate needs a directory}"; shift 2;;
	--collection) COLLECTION="${2:?--collection needs a directory}"; shift 2;;
	--tag) TAG="${2:?--tag needs a name}"; shift 2;;
	--keep-current) KEEP_CURRENT="${2:?--keep-current needs a name}"; shift 2;;
	--kernel) KERNEL="${2:?--kernel needs a path}"; shift 2;;
	--expect-kernel-sha) EXPECT_KERNEL_SHA="${2:?--expect-kernel-sha needs a SHA-256}"; shift 2;;
	--expect-closure) EXPECT_CLOSURE="${2:?--expect-closure needs a count}"; shift 2;;
	--allow-identical) ALLOW_IDENTICAL=1; shift;;
	-h|--help) sed -n '2,40p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0;;
	*) die "unknown argument $1 (see --help)";;
	esac
done

[ -d "$COLLECTION" ] || die "no collection at $COLLECTION"
for f in kernel.macho kernel.json; do
	[ -f "$COLLECTION/$f" ] || die "the collection has no $f ($COLLECTION)"
done

if [ -n "$TAG" ] && ! [[ "$TAG" =~ ^[a-z0-9][a-z0-9._-]*$ ]]; then
	die "--tag must be [a-z0-9][a-z0-9._-]* (got '$TAG')"
fi
if [ -n "$CANDIDATE" ] && [ ! -d "$CANDIDATE" ]; then
	die "no candidate directory at $CANDIDATE"
fi

MODE=candidate
[ -z "$CANDIDATE" ] && MODE=audit
if [ "$MODE" = candidate ] && [ "$CHECK" = 0 ]; then
	[ -n "$TAG" ] || die "promotion needs --tag (the previous collection is kept under <collection>/<tag>-pre)"
fi

# ------------------------------------------------------------------ check, and describe the outcome
REPORT="$(python3 - "$MODE" "$COLLECTION" "$CANDIDATE" "$KERNEL" "$EXPECT_KERNEL_SHA" \
	"$EXPECT_CLOSURE" "$ALLOW_IDENTICAL" <<'PY'
import hashlib, json, sys
from pathlib import Path

mode, collection, candidate, kernel, expect_kernel_sha, expect_closure, allow_identical = sys.argv[1:8]
collection = Path(collection)
candidate = Path(candidate) if candidate else None
allow_identical = allow_identical == "1"


def fail(message):
    print(f"FAIL {message}", file=sys.stderr)
    sys.exit(1)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def sites(table):
    return sum(sum(targets.values()) for targets in (table or {}).values())


def load(directory, role):
    macho, report = directory / "kernel.macho", directory / "kernel.json"
    for path in (macho, report):
        if not path.is_file():
            fail(f"the {role} has no {path.name} ({directory})")
    info = json.loads(report.read_text())
    digest = sha256(macho)
    if info.get("candidate_sha256") not in (None, digest):
        fail(f"the {role} report records {info['candidate_sha256']}, its bytes hash {digest}")
    return {
        "dir": str(directory),
        "macho": str(macho),
        "sha256": digest,
        "bytes": macho.stat().st_size,
        "closure": len(info.get("closure") or []),
        "mapping_complete": info.get("mapping_complete") is True,
        "missing": sites(info.get("missing")),
        "stubbed": sites(info.get("stubbed")),
        "format": info.get("format"),
        "candidate_written": info.get("candidate_written"),
        "allow_missing": info.get("allow_missing"),
        "native": info.get("native"),
        "native_sha256": (info.get("inputs") or {}).get("native_sha256"),
        "kernelcache": info.get("kernelcache"),
        "kernelcache_sha256": (info.get("inputs") or {}).get("kernelcache_sha256"),
        "early_security_init": info.get("early_security_init"),
    }


def audit(state, role):
    if state["format"] != "MH_FILESET":
        fail(f"the {role} is {state['format']!r}, not MH_FILESET")
    if role == "candidate":
        if state["candidate_written"] is not True:
            fail("the candidate report does not say candidate_written")
        if state["allow_missing"]:
            fail("the candidate was made with allow-missing: its gaps are not the collection's")
        if not state["mapping_complete"]:
            fail("the candidate does not map completely")
        if state["missing"]:
            fail(f"the candidate has {state['missing']} missing symbol sites")
        if state["stubbed"]:
            fail(f"the candidate has {state['stubbed']} stubbed symbol sites")
    else:
        if not state["mapping_complete"]:
            fail("the collection does not map completely")
        if state["missing"] or state["stubbed"]:
            fail(f"the collection has {state['missing']} missing and {state['stubbed']} stubbed sites")


current = load(collection, "collection")
audit(current, "collection")

result = {"current": current}
if candidate is not None:
    state = load(candidate, "candidate")
    audit(state, "candidate")
    if expect_closure:
        if state["closure"] != int(expect_closure):
            fail(f"the candidate's closure is {state['closure']}, --expect-closure says {expect_closure}")
    elif state["closure"] != current["closure"]:
        fail(f"the candidate's closure is {state['closure']}, the collection's is {current['closure']}: "
             "a closure change needs --expect-closure and a roots change")
    if expect_kernel_sha:
        if state["native_sha256"] != expect_kernel_sha:
            fail(f"the candidate was linked with native {state['native_sha256']}, --expect-kernel-sha says {expect_kernel_sha}")
    else:
        want = sha256(Path(kernel))
        if state["native_sha256"] != want:
            fail(f"the candidate was linked with native {state['native_sha256']}, {kernel} hashes {want}")
    identical = state["sha256"] == current["sha256"]
    if identical and not allow_identical:
        fail("the candidate is byte-identical to the collection: nothing to promote (--allow-identical says do it anyway)")
    result["candidate"] = state
    result["identical"] = identical
else:
    if expect_closure and current["closure"] != int(expect_closure):
        fail(f"the collection's closure is {current['closure']}, --expect-closure says {expect_closure}")
    if expect_kernel_sha and current["native_sha256"] != expect_kernel_sha:
        fail(f"the collection was linked with native {current['native_sha256']}, --expect-kernel-sha says {expect_kernel_sha}")

print(json.dumps(result, indent=2))
PY
)" || exit 1

# A readable summary of what was checked, from the same JSON (no second opinion, no second parse of files).
summary() {
	python3 - "$1" <<'PY'
import json, sys
r = json.loads(sys.argv[1])
c = r["current"]
print(f"  collection: {c['sha256']} ({c['bytes']} B, closure {c['closure']}, "
      f"missing {c['missing']}, stubbed {c['stubbed']}, mapping_complete {c['mapping_complete']})")
print(f"  native the collection was linked with: {c['native_sha256']}")
if "candidate" in r:
    k = r["candidate"]
    print(f"  candidate:  {k['sha256']} ({k['bytes']} B, closure {k['closure']}, "
          f"missing {k['missing']}, stubbed {k['stubbed']}, identical {r['identical']})")
    print(f"  native the candidate was linked with: {k['native_sha256']}")
    print(f"  kernelcache: {k['kernelcache_sha256']}")
PY
}

summary "$REPORT"

if [ -n "$CANDIDATE" ] && [ "$CHECK" = 1 ]; then
	note "check only: the candidate would be promoted, nothing was moved"
	exit 0
fi
if [ -z "$CANDIDATE" ]; then
	if [ -n "$TAG" ] && [ "$CHECK" = 0 ]; then
		note "no --candidate: the collection was audited, nothing was moved"
	fi
	note "ok"
	exit 0
fi

# ------------------------------------------------------------------------------- promote
KEEP="${KEEP_CURRENT:-$TAG-pre}"
[ -n "$KEEP" ] || die "promotion needs a name for the collection being replaced"
KEEP_DIR="$COLLECTION/$KEEP"
[ -e "$KEEP_DIR" ] && die "$KEEP_DIR already exists: pick another --keep-current"

note "keeping the current collection as $KEEP_DIR"
mkdir -p "$KEEP_DIR"
for f in kernel.macho kernel.json kernel.map.json; do
	if [ -f "$COLLECTION/$f" ]; then
		mv "$COLLECTION/$f" "$KEEP_DIR/"
	fi
done
for f in kernel.macho kernel.json kernel.map.json; do
	[ -f "$CANDIDATE/$f" ] || die "the candidate has no $f"
	cp "$CANDIDATE/$f" "$COLLECTION/$f"
done

# The promoted files must be the ones that were checked: compare, then record.
python3 - "$COLLECTION" "$CANDIDATE" <<'PY'
import hashlib, json, sys
from pathlib import Path
new, cand = Path(sys.argv[1]), Path(sys.argv[2])
for name in ("kernel.macho", "kernel.json", "kernel.map.json"):
    if hashlib.sha256((new / name).read_bytes()).digest() != hashlib.sha256((cand / name).read_bytes()).digest():
        sys.exit(f"FAIL {new / name} is not {cand / name} after the copy")
PY

python3 - "$COLLECTION" "$KEEP" "$KEEP_DIR" "$TAG" "$CANDIDATE" "$REPORT" "$0" <<'PY'
import json, subprocess, sys
from datetime import datetime
from pathlib import Path
collection, keep, keep_dir, tag, candidate, report, script = sys.argv[1:8]
r = json.loads(report)
c, k = r["current"], r["candidate"]
record = {
    "schema_version": 1,
    "date": datetime.now().astimezone().replace(microsecond=0).isoformat(),
    "tag": tag,
    "collection": collection,
    "stage": "S3 (BRINGUP-PLAN-UNIXNU-WAY.md): candidate, checks, then promote",
    "previous": {"tag": keep, "dir": keep_dir, "sha256": c["sha256"], "bytes": c["bytes"],
                 "closure": c["closure"]},
    "promoted": {"sha256": k["sha256"], "bytes": k["bytes"], "closure": k["closure"],
                 "mapping_complete": k["mapping_complete"], "missing": k["missing"], "stubbed": k["stubbed"],
                 "format": k["format"], "candidate_dir": candidate},
    "kernel": {"native": k["native"], "native_sha256": k["native_sha256"],
               "kernelcache": k["kernelcache"], "kernelcache_sha256": k["kernelcache_sha256"]},
    "early_security_init": k["early_security_init"],
    "checks": [
        "format MH_FILESET", "candidate_written true", "allow_missing false", "mapping_complete true",
        "missing {} (0 sites)", "stubbed {} (0 sites)",
        f"closure {k['closure']} == the previous collection's {c['closure']}",
        "candidate_sha256 == sha256 of the bytes",
        f"native sha256 == the given kernel ({k['native_sha256']})",
    ],
    "policy": "UniXNU scripts/unixnu/kernel.py check_prelink_regressions/prelink at 848a97b: no new unresolved or stubbed symbol, no closure change without an expected count, previous kept",
    "tool": {"script": str(Path(script).resolve()), "candidate_check": "prelink-promote.sh --check --candidate"},
}
Path(collection, "prelink.record.json").write_text(json.dumps(record, indent=2) + "\n")
print(f"prelink-promote: {collection}/prelink.record.json")
PY

note "promoted $TAG: $KEEP_DIR holds the replaced collection"
note "ok"
