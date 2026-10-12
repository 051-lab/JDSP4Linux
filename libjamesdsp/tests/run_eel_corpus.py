#!/usr/bin/env python3
"""Run the native LiveProg smoke test for the maintained corpus manifest."""
from __future__ import annotations

import glob
import argparse
import json
import os
import re
import signal
from pathlib import Path
import subprocess
import sys


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("manifest")
    parser.add_argument("native_test")
    subset = parser.add_mutually_exclusive_group()
    subset.add_argument("--skip-external", action="store_true")
    subset.add_argument("--skip-missing-external", action="store_true")
    parser.add_argument("--results", type=Path)
    parser.add_argument("--inventory")
    args = parser.parse_args()
    manifest_path, native_test = args.manifest, args.native_test
    root = os.path.abspath(os.path.join(os.path.dirname(manifest_path), "../.."))
    with open(manifest_path, encoding="utf-8") as stream:
        manifest = json.load(stream)

    entries = [{"path": path, "expected_compile": manifest["bundled"]["expected_compile"]}
               for path in sorted(glob.glob(os.path.join(root, manifest["bundled"]["glob"]))) ]
    entries += manifest["custom"] + manifest["additional"]
    skipped = []
    selected = []
    for entry in entries:
        path = os.path.normpath(os.path.join(root, entry["path"]))
        external = os.path.commonpath([root, path]) != root
        if external and (args.skip_external or (args.skip_missing_external and not os.path.isfile(path))):
            skipped.append(os.path.relpath(path, root))
        else:
            selected.append(entry)
    entries = selected
    paths = [os.path.normpath(os.path.join(root, entry["path"])) for entry in entries]
    missing = [path for path in paths if not os.path.isfile(path)]
    if missing:
        for path in missing:
            print(f"missing corpus member: {path}", file=sys.stderr)
        return 1
    report = {"results": [], "skipped": skipped, "executed": 0,
              "full_corpus": not skipped, "status": "running"}
    if args.results:
        args.results.parent.mkdir(parents=True, exist_ok=False)
    def save():
        if args.results:
            args.results.write_text(json.dumps(report, indent=2) + "\n")
    save()
    print(f"running native corpus: {len(paths)} files")
    inventory = {}
    if args.inventory:
        with open(args.inventory, encoding="utf-8") as stream:
            inventory = {item["path"]: item for item in json.load(stream)["entries"]}
    for path, entry in zip(paths, entries):
        command = [native_test, path]
        metadata = inventory.get(os.path.relpath(path, root), {})
        controls = metadata.get("controls", [])
        if controls and entry["expected_compile"] == "pass":
            command.append("--controls")
            for control in controls:
                command.extend([control["name"], control["default"],
                                control["minimum"], control["maximum"]])
        record = {"path": os.path.relpath(path, root), "argv": command,
                  "expected_compile": entry["expected_compile"]}
        try:
            result = subprocess.run(command, cwd=root, timeout=120, check=False, capture_output=True)
            code, stdout, stderr = result.returncode, result.stdout, result.stderr
        except subprocess.TimeoutExpired as exc:
            code, stdout, stderr = 124, exc.stdout or b"", exc.stderr or b""
            record["error"] = "timeout"
        sys.stdout.buffer.write(stdout); sys.stdout.flush()
        sys.stderr.buffer.write(stderr); sys.stderr.flush()
        record["exit_code"] = code
        if args.results:
            folder = args.results.parent / ("script-%03d" % len(report["results"]))
            folder.mkdir()
            for name, data in [("stdout", stdout), ("stderr", stderr)]:
                log = folder / (name + ".log"); log.write_bytes(data)
                record[name + "_log"] = str(log.resolve())
        expected_pass = entry["expected_compile"] == "pass"
        diagnostic = stderr.decode(errors="replace")
        sanitizer = any(marker in (stdout + stderr).decode(errors="replace") for marker in
                        ["AddressSanitizer", "LeakSanitizer", "UndefinedBehaviorSanitizer", "runtime error:"])
        match = re.search(re.escape(path) + r": parser returned (-?\d+):", diagnostic)
        parser_result = int(match.group(1)) if match else None
        record["parser_result"] = parser_result
        expected_parser = entry.get("expected_parser_result")
        # The existing harness asserts a successful load. Admit only its exact
        # documented parser rejection followed by that load assertion. Signals,
        # unrelated exits/assertions, and sanitizer failures are never rejects.
        rejected = (type(expected_parser) is int and expected_parser < 0 and
                    code == -signal.SIGABRT and parser_result == expected_parser and
                    "Assertion `load_file(jdsp, argv[i])' failed." in diagnostic)
        matched = not sanitizer and "error" not in record and ((code == 0) if expected_pass else rejected)
        record["status"] = "pass" if matched else "fail"
        report["results"].append(record); report["executed"] += 1
        if not matched:
            report["status"] = "fail"; save()
            print(f"unexpected native result for {path}: returncode={code}", file=sys.stderr)
            return 1
        save()
        outcome = "passed" if expected_pass else "rejected as expected"
        print(f"{outcome}: {os.path.relpath(path, root)}")
    report["status"] = "pass"; save()
    print(f"native EEL corpus expectations passed: {len(paths)} files")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
