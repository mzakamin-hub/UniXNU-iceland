#!/usr/bin/env python3
"""Check the iceland device record: device/iceland/porting.toml, read-only.

usage: check-record.py [--record PATH] [--base REV] [--base-xnu REV] [-q]

  --record PATH   the record to check (default: device/iceland/porting.toml of this repository)
  --base REV      also compare this repository's changes since REV with the record: every changed
                  code path must be owned by an area whose findings or evidence changed
  --base-xnu REV  the same for the xnu-macos worktree (the record names it in [repos])
  -q, --quiet     print only errors

Stage S1, BRINGUP-PLAN-UNIXNU-WAY.md section 7 ("Records, runs and evidence"). The format and the idea
of a change check come from UniXNU's device records (docs/porting/records.md and
scripts/porting-record.py at 848a97b, BSD-2-Clause-Patent); the code is written for our record:

  * areas are the plan's 14, not UniXNU's 13 (toolchain, kernel, prelink, loader-adt, qemu,
    platform-cpu, console-log, storage-root, os-services, display, input, gpu, network, audio-power);
  * paths are "repo:glob", because our areas own code in two repositories (this fork and xnu-macos);
  * evidence names the repository its 40-character revision must exist in, and a host or device entry
    needs a command and a log path that exists (plan section 7: kind, command, revision, result, log);
  * --base is used at the branch point of a series, not per commit: a series of commits touches many
    paths, and one record edit answers for all of them (docs/porting/records.md says the same for
    UniXNU's device branches).

Nothing is written. Exit 0: the record is valid (and, with --base, the changes are covered);
exit 1: at least one problem, all of them printed.
"""
import argparse
import fnmatch
import subprocess
import sys
import tomllib
from pathlib import Path

# The plan's section 7 areas. Every one must be in the record; more are allowed for other peripherals.
AREAS = (
    "toolchain", "kernel", "prelink", "loader-adt", "qemu", "platform-cpu", "console-log",
    "storage-root", "os-services", "display", "input", "gpu", "network", "audio-power",
)

# UniXNU's completion levels (docs/porting/records.md "Completion levels", plus not-applicable).
STATES = {"planned", "implemented", "host-verified", "device-verified", "not-applicable"}

# Every area carries these, as non-empty lists of non-empty strings.
FIELDS = ("inputs", "configuration", "procedure", "findings", "completion", "limits", "next_action")

KINDS = {"source", "host", "device"}

# Documentation and the record itself are not code: a change to them needs no owner area.
SKIP_SUFFIXES = (".md", ".rst", ".txt")
SKIP_NAMES = ("porting.toml",)


class Problems:
    def __init__(self):
        self.items = []

    def add(self, where, message):
        self.items.append(f"{where}: {message}")

    def __bool__(self):
        return bool(self.items)


def git(repo, *args):
    """Run git in repo and return stdout; raise RuntimeError with git's message on failure."""
    proc = subprocess.run(["git", "-C", str(repo), *args], capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"git -C {repo} {' '.join(args)}: {proc.stderr.strip()}")
    return proc.stdout


def is_text_list(value):
    return isinstance(value, list) and bool(value) and all(isinstance(v, str) and v.strip() for v in value)


def repo_of(repo_path):
    """The git worktree that holds repo_path (the path may be a subdirectory of it)."""
    try:
        top = git(repo_path, "rev-parse", "--show-toplevel").strip()
    except RuntimeError as error:
        raise RuntimeError(f"{repo_path} is not a git work tree: {error}") from error
    return Path(top).resolve()


def check_identity(record, board, problems):
    rd = record.get("device", {})
    bd = board.get("device", {})
    for key in ("name", "soc", "os_profile"):
        if not (isinstance(rd.get(key), str) and rd[key].strip()):
            problems.add("record", f"device.{key} is required")
        elif rd.get(key) != bd.get(key):
            problems.add("record", f"device.{key} is {rd.get(key)!r} but board.toml says {bd.get(key)!r}")
    if not (isinstance(rd.get("summary"), str) and rd["summary"].strip()):
        problems.add("record", "device.summary is required")


def check_areas(record, repos, board, problems):
    areas = record.get("area")
    if not isinstance(areas, list) or not areas:
        problems.add("record", "[[area]] is required")
        return []
    ids = [area.get("id") for area in areas]
    duplicates = {i for i in ids if ids.count(i) > 1}
    if duplicates:
        problems.add("record", f"duplicate area id: {sorted(duplicates)}")
    missing = [a for a in AREAS if a not in ids]
    if missing:
        problems.add("record", f"missing areas of the plan's section 7: {missing}")

    declared = set()
    for area in areas:
        where = area.get("id", "<no id>")
        status = area.get("status")
        if status not in STATES:
            problems.add(where, f"invalid status {status!r}; one of {sorted(STATES)}")
        for field in FIELDS:
            if not is_text_list(area.get(field)):
                problems.add(where, f"{field} requires a non-empty list of concrete entries")
        paths = area.get("paths")
        if not is_text_list(paths):
            problems.add(where, "paths requires a non-empty list")
            paths = []
        for pattern in paths:
            if ":" not in pattern:
                problems.add(where, f"path {pattern!r} must be 'repo:glob' (repos: {sorted(repos)})")
                continue
            repo, glob = pattern.split(":", 1)
            if repo not in repos:
                problems.add(where, f"path {pattern!r} names unknown repo {repo!r}")
            if glob.startswith("/") or ".." in Path(glob).parts:
                problems.add(where, f"path {pattern!r} must be repository-relative")
        components = area.get("components")
        if not isinstance(components, list) or not all(
                isinstance(c, str) and c.replace("-", "").replace("_", "").isalnum() for c in components):
            problems.add(where, "components must be a list of component ids")
            components = []
        declared.update(components)
        check_evidence(area, repos, problems)

    if status_rules(areas, problems) and board.get("components", {}).get("include"):
        selected = set(board["components"]["include"])
        if not selected <= declared:
            problems.add("record", f"board.toml components without an area: {sorted(selected - declared)}")
    return areas


def status_rules(areas, problems):
    for area in areas:
        where = area.get("id", "<no id>")
        status = area.get("status")
        evidence = area.get("evidence") or []
        kinds = {e.get("kind") for e in evidence if isinstance(e, dict)}
        if status == "implemented" and not evidence:
            problems.add(where, "implemented work needs at least one evidence entry")
        if status in ("host-verified", "device-verified"):
            wanted = status.split("-")[0]
            if wanted not in kinds:
                problems.add(where, f"{status} needs a {wanted} evidence entry")
        if status == "not-applicable" and area.get("components"):
            problems.add(where, "not-applicable requires an empty component list")
    return True


def check_evidence(area, repos, problems):
    where = area.get("id", "<no id>")
    evidence = area.get("evidence")
    if evidence is None:
        evidence = []
    if not isinstance(evidence, list):
        problems.add(where, "evidence must be a list")
        return
    for index, item in enumerate(evidence):
        label = f"{where}/evidence[{index}]"
        if not isinstance(item, dict):
            problems.add(label, "must be a table")
            continue
        kind = item.get("kind")
        if kind not in KINDS:
            problems.add(label, f"invalid kind {kind!r}; one of {sorted(KINDS)}")
        repo = item.get("repo")
        if repo not in repos:
            problems.add(label, f"repo must name one of [repos]: {sorted(repos)}")
            continue
        revision = item.get("revision", "")
        if not (isinstance(revision, str) and len(revision) == 40
                and all(c in "0123456789abcdef" for c in revision)):
            problems.add(label, f"revision must be a full 40-character commit, not {revision!r}")
        else:
            try:
                git(repos[repo], "cat-file", "-e", f"{revision}^{{commit}}")
            except RuntimeError:
                problems.add(label, f"revision {revision} does not exist in {repo} ({repos[repo]})")
        if not (isinstance(item.get("result"), str) and item["result"].strip()):
            problems.add(label, "result is required")
        if kind in ("host", "device") or item.get("command") is not None:
            if not (isinstance(item.get("command"), str) and item["command"].strip()):
                problems.add(label, f"{kind} evidence needs the command that produced it")
        log = item.get("log")
        if log is None:
            if kind in ("host", "device"):
                problems.add(label, f"{kind} evidence needs a log path")
            continue
        path = Path(log) if Path(log).is_absolute() else repos[repo] / log
        if not path.exists():
            problems.add(label, f"log does not exist: {path}")


def check_changes(record_path, repos, areas, bases, problems):
    """Every code path changed since its repository's base must be owned by an area that changed too."""
    record_repo = repo_of(record_path.parent)
    previous = {}
    # One record revision answers for the whole series: read it from the earliest base that has it.
    for base in bases.values():
        try:
            text = git(record_repo, "show", f"{base}:{record_path.relative_to(record_repo)}")
        except RuntimeError:
            continue  # the record did not exist at base: every area is new, so every owner has changed
        previous = {a.get("id"): a for a in tomllib.loads(text).get("area", [])}
        break

    current = {area.get("id"): area for area in areas}
    for name, base in bases.items():
        path = repos[name]
        try:
            changed = git(path, "diff", "--name-only", "--no-renames", f"{base}..HEAD").splitlines()
        except RuntimeError as error:
            raise RuntimeError(f"base {base} does not apply to {name} ({path}): {error}") from error
        for changed_path in changed:
            if changed_path.lower().endswith(SKIP_SUFFIXES) or changed_path.rsplit("/", 1)[-1] in SKIP_NAMES:
                continue
            owners = [aid for aid, area in current.items()
                      if any(fnmatch.fnmatchcase(f"{name}:{changed_path}", p) for p in area.get("paths", []))]
            if not owners:
                problems.add(f"{name}:{changed_path}", "no area owns this path; add it to an area's paths")
                continue
            for owner in owners:
                before = previous.get(owner, {})
                if not any(current[owner].get(key) != before.get(key) for key in ("findings", "evidence")):
                    problems.add(f"{name}:{changed_path}",
                                 f"area {owner} owns it but its findings and evidence did not change")


def main():
    here = Path(__file__).resolve()
    parser = argparse.ArgumentParser(description="check the iceland porting record (read-only)")
    parser.add_argument("--record", type=Path, default=here.parents[2] / "device/iceland/porting.toml")
    parser.add_argument("--base", help="compare this repository's changes since this revision")
    parser.add_argument("--base-xnu", help="compare the xnu-macos worktree's changes since this revision")
    parser.add_argument("-q", "--quiet", action="store_true")
    args = parser.parse_args()

    problems = Problems()
    try:
        args.record = args.record.resolve()
        record = tomllib.loads(args.record.read_text())
        board_path = args.record.parent / "board.toml"
        board = tomllib.loads(board_path.read_text()) if board_path.is_file() else {}
        if not board:
            problems.add(str(board_path), "missing; the identity cannot be checked against it")

        if record.get("schema_version") != 1:
            problems.add(str(args.record), "schema_version must be 1")

        repos = {}
        for name, path in (record.get("repos") or {}).items():
            repos[name] = repo_of(Path(path))
        if not repos:
            problems.add("record", "[repos] is required: the checker resolves revisions in them")

        check_identity(record, board, problems)
        areas = check_areas(record, repos, board, problems)

        if args.base or args.base_xnu:
            bases = {}
            if args.base:
                bases["hakios-macos"] = args.base
            if args.base_xnu:
                bases["xnu-macos"] = args.base_xnu
            unknown = set(bases) - set(repos)
            if unknown:
                problems.add("record", f"base given for unknown repos: {sorted(unknown)}")
            else:
                check_changes(args.record, repos, areas, bases, problems)
    except (OSError, ValueError, RuntimeError) as error:
        print(f"check-record: {error}", file=sys.stderr)
        return 2

    if problems:
        for item in problems.items:
            print(f"FAIL {item}", file=sys.stderr)
        print(f"\n{len(problems.items)} problem(s)", file=sys.stderr)
        return 1

    if not args.quiet:
        evidence = sum(len(area.get("evidence") or []) for area in areas)
        revisions = {e.get("revision") for area in areas for e in (area.get("evidence") or [])}
        print(f"{record['device']['name']}: {len(areas)} areas, {evidence} evidence entries, "
              f"{len(revisions)} distinct revisions verified in {len(repos)} repositories")
        if args.base or args.base_xnu:
            print("every changed code path since the base is owned by an area whose findings or evidence changed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
