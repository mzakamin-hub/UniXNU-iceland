#!/usr/bin/env python3
"""Write ${ICELAND_ROOT}/build/runs/<id>/manifest.json for one run, and refuse a manifest that lies.

usage: run-manifest.py --run-id q20 --result hang \
           --change "one sentence" --one-change "what is different from the last run" \
           --expected-checkpoint "..." --reached-checkpoint "..." \
           [--collection DIR] [--payload PATH] [--loader PATH] [--identity PATH] \
           [--cmdline "-v serial=3 debug=0x8 exec-log=1"] [--lowdma 0xf2000000 --lowdma-mb 128] \
           [--qemu-arg ARG ...] [--previous runs/q19/manifest.json] [--previous-tag m3-pre-q20] \
           [--extra hang=/path/hang.json] [--note key=text ...] [--log serial=run-20.log ...] \
           [--dry-run] [--force]

Stage S4, BRINGUP-PLAN-UNIXNU-WAY.md section 3: "a run manifest, manifest.json, written by the run
script" with the XNU, fork and collection SHA-256s, the payload, loader and identity SHA-256s, the
command line and its length (<= 970 B, owner rule), the QEMU arguments, the result and the last
checkpoint. The keys are the ones runs/q18 and runs/q19 carry (a superset is allowed); the shapes that
can be derived are derived, never typed in:

  * xnu.head, head_subject, previous_head, version_string (read out of the kernel's own bytes, not
    written from memory), kernel_sha256, kernel_bytes, kernel_path
  * fork.head, head_subject, unchanged (head equal to the previous manifest's)
  * tools.iig.sha256 and .unchanged, qemu and clang strings
  * artifacts.collection: sha256, bytes, closure, mapping_complete, missing, stubbed (from the
    prelink report next to the collection, so a number cannot disagree with the collection)
  * artifacts.payload/loader/identity: sha256, bytes, unchanged/previous where a previous manifest says so
  * artifacts.cmdline: the payload's own line, the effective line the loader builds and both lengths

Two things it refuses, because a manifest is the record a later reviewer trusts:
  * a command line over the owner's 970-byte limit (either the payload's line or the effective one);
  * a --cmdline that is not the line inside the payload file (the payload is what boots).
It also refuses to overwrite an existing manifest without --force: one run, one manifest.

--dry-run does every check and prints the manifest without writing it. Nothing else is written: the
log files the manifest names are checked to exist, not created.
"""
import argparse
import hashlib
import json
import re
import struct
import subprocess
import sys
from datetime import datetime
from pathlib import Path

RUNS = Path("${ICELAND_ROOT}/build/runs")
DEFAULT_XNU = Path("${ICELAND_ROOT}/research/xnu-macos")
KERNEL_REL = "BUILD/obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837.unstripped.noctf"
DEFAULT_COLLECTION = Path("${IPSW_DIR}/macos-27.3-26C5035r/prelink")
OWNER_LIMIT = 970
XNUP_MAGIC = 0x50554E58


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def git(repo, *args):
    proc = subprocess.run(["git", "-C", str(repo), *args], capture_output=True, text=True)
    if proc.returncode != 0:
        raise SystemExit(f"run-manifest: git -C {repo} {' '.join(args)}: {proc.stderr.strip()}")
    return proc.stdout.strip()


def payload_entries(path):
    """The XNUP entries of a payload as {name: bytes}; mkpayload.py writes name[16], size, reserved."""
    data = path.read_bytes()
    if len(data) < 8:
        raise SystemExit(f"run-manifest: {path} is too short to be a payload")
    magic, size = struct.unpack_from("<II", data, 0)
    if magic != XNUP_MAGIC:
        raise SystemExit(f"run-manifest: {path} has no XNUP magic (found {magic:#x})")
    if size != len(data) - 8:
        raise SystemExit(f"run-manifest: {path} says {size} bytes after its header, has {len(data) - 8}")
    entries, offset = {}, 8
    while offset + 24 <= len(data):
        raw, length, _reserved = struct.unpack_from("<16sII", data, offset)
        offset += 24
        name = raw.split(b"\0", 1)[0].decode()
        if not name:
            break
        entries[name] = data[offset:offset + length]
        offset += length + (-length % 16)
    return entries


def kernel_version(kernel):
    data = kernel.read_bytes()
    at = data.find(b"Darwin Kernel Version ")
    if at < 0:
        raise SystemExit(f"run-manifest: {kernel} carries no version string")
    return data[at:data.find(b"\0", at)].decode(errors="replace")


def collection_report(collection):
    """The prelink report of a collection: a directory with kernel.macho and kernel.json, or the .macho."""
    if collection.is_dir():
        macho, report = collection / "kernel.macho", collection / "kernel.json"
    else:
        macho, report = collection, collection.with_suffix(".json")
    for path in (macho, report):
        if not path.is_file():
            raise SystemExit(f"run-manifest: {path} is missing")
    info = json.loads(report.read_text())
    digest = sha256(macho)
    if info.get("candidate_sha256") and info["candidate_sha256"] != digest:
        raise SystemExit(f"run-manifest: {report} records {info['candidate_sha256']}, {macho} hashes {digest}")
    def sites(table):
        return sum(sum(targets.values()) for targets in (table or {}).values())
    return macho, {
        "path": str(macho),
        "sha256": digest,
        "bytes": macho.stat().st_size,
        "closure": len(info.get("closure") or []),
        "mapping_complete": bool(info.get("mapping_complete")),
        "missing": sites(info.get("missing")),
        "stubbed": sites(info.get("stubbed")),
    }, info


def artifact(path, keep_bytes=True):
    entry = {"path": str(path), "sha256": sha256(path)}
    if keep_bytes:
        entry["bytes"] = path.stat().st_size
    return entry


def unchanged(entry, previous, *keys):
    """True when a previous manifest recorded the same SHA-256 (or head) for this artefact."""
    for key in keys:
        before = previous.get(key) if isinstance(previous.get(key), dict) else None
        if before and before.get("sha256") and before["sha256"] == entry.get("sha256"):
            return True
    return False


def previous_at(previous, *path, default=None):
    value = previous
    for key in path:
        if not isinstance(value, dict):
            return default
        value = value.get(key)
    return default if value is None else value


def effective_cmdline(payload_arg, lowdma, lowdma_mb):
    """The line the loader builds: debug=0x8 [lowdma=... lowdma_mb=...] [cpus=1] <payload's own>.

    loader.c:4855-4889: the loader writes debug=0x8 first (serial=3 only where it has a PL011),
    then low DMA memory if it claimed one, then cpus=1 unless the payload asks for more, then the
    payload's line. On this SoC there is no PL011 (platform_iceland .uart = 0), so no serial=3.
    """
    line = "debug=0x8 "
    if lowdma:
        line += f"lowdma={lowdma} lowdma_mb={lowdma_mb or 0} "
    if not re.search(r"(^| )(cpus=|cpumask=)", payload_arg):
        line += "cpus=1 "
    return line + payload_arg


def main():
    parser = argparse.ArgumentParser(description="write a run manifest (read-only unless it writes)")
    parser.add_argument("--run-id", required=True, help="q<N> for QEMU, t<N> for the tablet")
    parser.add_argument("--target", default="qemu", choices=("qemu", "tablet"))
    parser.add_argument("--stage", default="S5")
    parser.add_argument("--item")
    parser.add_argument("--deviation")
    parser.add_argument("--change", required=True)
    parser.add_argument("--one-change", dest="one_change")
    parser.add_argument("--xnu-repo", type=Path, default=DEFAULT_XNU)
    parser.add_argument("--kernel", type=Path)
    parser.add_argument("--version-string")
    parser.add_argument("--fork-repo", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--collection", type=Path, default=DEFAULT_COLLECTION)
    parser.add_argument("--payload", type=Path, required=True)
    parser.add_argument("--loader", type=Path)
    parser.add_argument("--identity", type=Path)
    parser.add_argument("--cmdline", required=True, help="the payload's own line, as mkpayload.py got it")
    parser.add_argument("--lowdma", help="the low DMA address the loader printed, e.g. 0xf2000000")
    parser.add_argument("--lowdma-mb", dest="lowdma_mb", type=int)
    parser.add_argument("--effective-cmdline", dest="effective_cmdline",
                        help="override the derived effective line (say why in --change if you do)")
    parser.add_argument("--qemu-arg", action="append", default=[], metavar="ARG")
    parser.add_argument("--qemu-args-file", type=Path, help="one argument per line")
    parser.add_argument("--expected-checkpoint", required=True)
    parser.add_argument("--reached-checkpoint", required=True)
    parser.add_argument("--result", required=True, choices=("ok", "panic", "hang", "incomplete"))
    parser.add_argument("--previous", type=Path, help="the previous run's manifest.json")
    parser.add_argument("--previous-tag", dest="previous_tag",
                        help="the collection kept as <collection>/<tag> before this run")
    parser.add_argument("--previous-kept-as", dest="previous_kept_as", help="where the previous payload is kept")
    parser.add_argument("--iig", type=Path, default=Path("${ICELAND_ROOT}/build/iig-port/iig"))
    parser.add_argument("--qemu-version", default="QEMU emulator version 8.2.2 (Debian 1:8.2.2+ds-0ubuntu1.18)")
    parser.add_argument("--clang", default="Ubuntu clang 22.1.8 (base/xnu-clang-ld956, ld64-956.6)")
    parser.add_argument("--extra", action="append", default=[], metavar="NAME=FILE.json",
                        help="merge a JSON object under this key (hang, panic, notes, hypothesis)")
    parser.add_argument("--note", action="append", default=[], metavar="KEY=TEXT")
    parser.add_argument("--log", action="append", default=[], metavar="NAME=FILE")
    parser.add_argument("--date", help="ISO 8601; default: now")
    parser.add_argument("--runs-dir", type=Path, default=RUNS)
    parser.add_argument("--force", action="store_true", help="overwrite an existing manifest")
    parser.add_argument("--dry-run", action="store_true", help="check and print, write nothing")
    args = parser.parse_args()

    run_dir = args.runs_dir / args.run_id
    target = run_dir / "manifest.json"
    if target.exists() and not args.force and not args.dry_run:
        raise SystemExit(f"run-manifest: {target} exists; one run, one manifest (--force overwrites)")

    # --- the command lines, checked against each other and against the owner's limit
    payload_arg = args.cmdline
    if len(payload_arg.encode()) > OWNER_LIMIT:
        raise SystemExit(f"run-manifest: the payload's command line is {len(payload_arg)} B; the limit is {OWNER_LIMIT}")
    effective = args.effective_cmdline or effective_cmdline(payload_arg, args.lowdma, args.lowdma_mb)
    if len(effective.encode()) > OWNER_LIMIT:
        raise SystemExit(f"run-manifest: the effective command line is {len(effective)} B; the limit is {OWNER_LIMIT}")
    entries = payload_entries(args.payload)
    inside = entries.get("cmdline")
    if inside is not None:
        inside_text = inside.split(b"\0", 1)[0].decode()
        if inside_text != payload_arg:
            raise SystemExit(f"run-manifest: --cmdline {payload_arg!r} is not the payload's line {inside_text!r}")
    else:
        print("run-manifest: note: the payload carries no cmdline entry", file=sys.stderr)

    previous = json.loads(args.previous.read_text()) if args.previous else {}

    manifest = {
        "run": args.run_id,
        "target": args.target,
        "date": args.date or datetime.now().astimezone().replace(microsecond=0).isoformat(),
        "stage": args.stage,
    }
    if args.item:
        manifest["item"] = args.item
    if args.deviation:
        manifest["deviation"] = args.deviation
    manifest["change"] = args.change
    if args.one_change:
        manifest["one_change"] = args.one_change

    # --- the kernel
    kernel = (args.kernel or args.xnu_repo / KERNEL_REL).resolve()
    if not kernel.is_file():
        raise SystemExit(f"run-manifest: no kernel at {kernel}")
    xnu = {
        "head": git(args.xnu_repo, "rev-parse", "HEAD"),
        "head_subject": git(args.xnu_repo, "log", "-1", "--format=%s"),
    }
    if previous_at(previous, "xnu", "head"):
        xnu["previous_head"] = previous_at(previous, "xnu", "head")
    xnu["version_string"] = args.version_string or kernel_version(kernel)
    xnu["kernel_sha256"] = sha256(kernel)
    xnu["kernel_bytes"] = kernel.stat().st_size
    xnu["kernel_path"] = str(kernel)
    manifest["xnu"] = xnu

    # --- the fork
    fork = {
        "head": git(args.fork_repo, "rev-parse", "HEAD"),
        "head_subject": git(args.fork_repo, "log", "-1", "--format=%s"),
    }
    dirty = git(args.fork_repo, "status", "--porcelain")
    if dirty:
        fork["dirty"] = len(dirty.splitlines())
    if previous_at(previous, "fork", "head"):
        fork["previous_head"] = previous_at(previous, "fork", "head")
        fork["unchanged"] = fork["head"] == fork["previous_head"]
    manifest["fork"] = fork

    # --- tools
    tools = {"qemu": args.qemu_version, "clang": args.clang}
    if args.iig.is_file():
        iig = artifact(args.iig, keep_bytes=False)
        iig["unchanged"] = unchanged(iig, {"iig": previous_at(previous, "tools", "iig", default={})}, "iig")
        tools["iig"] = iig
    manifest["tools"] = tools

    # --- artefacts
    macho, collection, report = collection_report(args.collection)
    if args.previous_tag:
        kept = args.collection / args.previous_tag
        if kept.is_dir():
            collection["previous"] = {"path": str(kept / "kernel.macho"), "sha256": sha256(kept / "kernel.macho")}
    elif previous_at(previous, "artifacts", "collection", "sha256"):
        collection["previous"] = {"path": previous_at(previous, "artifacts", "collection", "path"),
                                  "sha256": previous_at(previous, "artifacts", "collection", "sha256")}
    if report.get("native_sha256") and report["native_sha256"] != xnu["kernel_sha256"]:
        note = f"the prelink report was made from a native kernel with sha256 {report['native_sha256']}"
        print(f"run-manifest: warning: {note}", file=sys.stderr)
        collection["native_sha256_mismatch"] = note

    payload = artifact(args.payload)
    if previous_at(previous, "artifacts", "payload", "sha256"):
        payload["previous_sha256"] = previous_at(previous, "artifacts", "payload", "sha256")
    if args.previous_kept_as:
        payload["previous_kept_as"] = args.previous_kept_as

    artifacts = {"collection": collection, "payload": payload}
    for name, path in (("loader", args.loader), ("identity", args.identity)):
        if path is None:
            continue
        entry = artifact(path, keep_bytes=(name == "loader"))
        if previous_at(previous, "artifacts", name, "sha256") == entry["sha256"]:
            entry["unchanged"] = True
        artifacts[name] = entry
    artifacts["cmdline"] = {
        "payload_arg": payload_arg,
        "payload_arg_length": len(payload_arg.encode()),
        "effective_boot_args": effective,
        "effective_length": len(effective.encode()),
        "owner_limit": OWNER_LIMIT,
    }
    if previous_at(previous, "artifacts", "cmdline", "effective_boot_args") == effective:
        artifacts["cmdline"]["unchanged"] = True
    manifest["artifacts"] = artifacts

    # --- the run itself
    if args.qemu_args_file:
        stdout = args.qemu_args_file.read_text().splitlines()
    else:
        stdout = []
    qemu_args = args.qemu_arg + [line for line in stdout if line.strip()]
    if qemu_args:
        manifest["qemu_args"] = qemu_args
    manifest["expected_checkpoint"] = args.expected_checkpoint
    manifest["reached_checkpoint"] = args.reached_checkpoint
    manifest["result"] = args.result

    for item in args.extra:
        name, _, path = item.partition("=")
        if not name or not path:
            raise SystemExit(f"run-manifest: --extra needs NAME=FILE.json, not {item!r}")
        manifest[name] = json.loads(Path(path).read_text())
    if args.note:
        notes = manifest.setdefault("notes", {})
        for item in args.note:
            key, _, text = item.partition("=")
            if not key or not text:
                raise SystemExit(f"run-manifest: --note needs KEY=TEXT, not {item!r}")
            notes[key] = text

    if args.log:
        logs = {"dir": str(run_dir / "logs")}
        for item in args.log:
            name, _, path = item.partition("=")
            candidate = Path(path) if Path(path).is_absolute() else run_dir / "logs" / path
            if not candidate.exists():
                raise SystemExit(f"run-manifest: log {name} does not exist: {candidate}")
            logs[name] = path
        manifest["logs"] = logs

    text = json.dumps(manifest, indent=2) + "\n"
    if args.dry_run:
        print(text, end="")
        print(f"run-manifest: dry run; {target} not written ({len(text)} bytes)", file=sys.stderr)
        return 0
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(text)
    print(f"run-manifest: {target} ({len(text)} bytes); collection {collection['sha256'][:12]}, "
          f"payload {payload['sha256'][:12]}, cmdline {len(payload_arg.encode())}/{len(effective.encode())} B")
    return 0


if __name__ == "__main__":
    sys.exit(main())
