#!/usr/bin/env python3
"""Scan a source tree for likely hard-wired positive outcomes.

"Hard-wired positive" here means code that appears to report success/pass/ok/true
unconditionally, without deriving that result from the condition it claims to check.

This script does NOT print a fixed result. It scans files, records matches, and
reports the computed count/locations. Exit code is 1 when matches are found, 0
when none are found, 2 on usage errors.
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from dataclasses import dataclass, asdict
from pathlib import Path
from typing import Iterable


@dataclass
class Finding:
    path: str
    line: int
    kind: str
    confidence: str
    reason: str
    text: str


TEXT_EXTENSIONS = {
    ".c", ".h", ".S", ".s", ".asm", ".ld", ".py", ".sh", ".bash", ".zsh",
    ".mk", ".make", ".cmake", ".txt", ".md", ".json", ".toml", ".yaml", ".yml",
    ".rs", ".go", ".js", ".ts", ".tsx", ".jsx", ".java", ".kt", ".cpp", ".cc",
    ".hpp", ".hh", ".lua", ".rb", ".pl", ".ps1", ".bat", ".ini", ".cfg", ".conf",
    ".service", ".xml", ".html", ".css", ".svg", ".patch", ".diff",
}

SKIP_DIR_NAMES = {
    ".git", ".hg", ".svn", "__pycache__", ".cache", "target", "build", "out",
    "node_modules",
}

SOURCE_EXTENSIONS = {
    ".c", ".h", ".S", ".s", ".asm", ".py", ".sh", ".bash", ".zsh", ".mk", ".make",
    ".cmake", ".rs", ".go", ".js", ".ts", ".tsx", ".jsx", ".java", ".kt", ".cpp",
    ".cc", ".hpp", ".hh", ".lua", ".rb", ".pl", ".ps1", ".bat",
}
DOC_EXTENSIONS = {".md", ".txt", ".rst", ".log"}

# Heuristic patterns. These are suspicious, not proof.
# Confidence classes:
# - high: likely unconditional success reporting.
# - medium: success-shaped code that needs review.
# - low: common/ambiguous pattern (normal returns, docs/log text, etc.).
PATTERNS: list[tuple[str, str, re.Pattern[str]]] = [
    ("hardcoded-success-string", "high", re.compile(r"\b(always\s+(pass|ok|success)|unconditionally\s+(pass|ok|success))\b", re.IGNORECASE)),
    ("hardcoded-pass-string", "medium", re.compile(r"\b(RESULT\s*:\s*PASS|all checks passed|selftest\s+PASS|boot test\s+PASS|\bPASS\b)\b")),
    ("hardcoded-test-pass-call", "medium", re.compile(r"\b(?:print|printf|puts|echo|kprintf|console_write|log|fprintf|println!|eprintln!)\b[^\n]*(?:\bPASS\b|\bOK\b|all checks passed|selftest PASS)")),
    ("hardcoded-exit-success", "low", re.compile(r"(?<![\w])(?:exit\s*\(\s*0\s*\)|exit\s+0\b|sys\.exit\(\s*0\s*\)|process\.exit\(\s*0\s*\))")),
    ("hardcoded-return-success", "low", re.compile(r"(?<![\w])return\s+(?:0|true|True|EXIT_SUCCESS)\s*;?")),
    ("hardcoded-ok-status", "low", re.compile(r"\b(status|result|ok|passed|success)\s*=\s*(?:1|true|True|\"PASS\"|'PASS'|\"ok\"|'ok')\b")),
]


def is_probably_text(path: Path) -> bool:
    if path.suffix.lower() in TEXT_EXTENSIONS:
        return True
    name = path.name
    if name in {"Makefile", "Dockerfile", "Kconfig", "README", "LICENSE"}:
        return True
    if name.startswith("Makefile"):
        return True
    try:
        with path.open("rb") as f:
            chunk = f.read(4096)
    except OSError:
        return False
    if b"\x00" in chunk:
        return False
    # heuristic: mostly printable/whitespace
    if not chunk:
        return True
    textish = sum(1 for b in chunk if 9 <= b <= 13 or 32 <= b <= 126 or b >= 128)
    return textish / len(chunk) > 0.85


def iter_files(root: Path, include_hidden: bool) -> Iterable[Path]:
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(
            d for d in dirnames
            if (include_hidden or not d.startswith(".")) and d not in SKIP_DIR_NAMES
        )
        for filename in sorted(filenames):
            if not include_hidden and filename.startswith("."):
                # still allow dotfiles with known text names? skip by default
                pass
            path = Path(dirpath) / filename
            if not include_hidden and filename.startswith(".") and path.suffix.lower() not in TEXT_EXTENSIONS:
                continue
            if path.is_symlink():
                continue
            if is_probably_text(path):
                yield path


def _is_comment_line(stripped: str) -> bool:
    return stripped.startswith(('#', '//', '/*', '*', '--', ';', '<!--'))


def _has_guard_context(lines: list[str], idx: int) -> bool:
    # idx is 0-based
    start = max(0, idx - 4)
    end = min(len(lines), idx + 2)
    window = "\n".join(lines[start:end])
    return bool(re.search(r"\b(if|elif|else|while|for|switch|case|assert|test|\[\[?|\bcmp\b|grep|&&|\|\||==|!=|<=|>=|\brc\b|\bret\b|result|status|passed|failed|ok\b)\b", window))


def _classify(path: Path, kind: str, base_confidence: str, line: str, lines: list[str], idx: int) -> tuple[str, str]:
    ext = path.suffix.lower()
    name = path.name
    stripped = line.strip()
    in_docs = ext in DOC_EXTENSIONS or name in {"MESSAGES.md", "log.log"}
    in_test = (
        "/tests/" in f"/{path.as_posix()}/"
        or name.startswith("test_")
        or name.endswith("_test.py")
        or name.endswith("_test.c")
        or name.endswith("_check.py")
        or ".spec." in name
        or ".test." in name
    )
    is_scanner = path.name == "scan_hardwired_positives.py"

    if is_scanner and ("PATTERNS" in line or "re.compile(" in line or "confidence" in line.lower()):
        return "low", "scanner-definition"

    if kind == "hardcoded-success-string":
        if in_docs:
            return "low", "documentation-text"
        return "high", "explicit-unconditional-success-claim"

    if kind in {"hardcoded-pass-string", "hardcoded-test-pass-call"}:
        if in_docs:
            return "low", "documentation-or-log-text"
        if _is_comment_line(stripped):
            return "low", "comment"
        if in_test:
            return "low", "test-output-string"
        if _has_guard_context(lines, idx):
            return "medium", "success-string-with-nearby-condition-context"
        return "high", "success-string-without-nearby-condition-context"

    if kind == "hardcoded-exit-success":
        if in_test:
            return "low", "test-or-check-exit"
        if _has_guard_context(lines, idx):
            return "low", "exit-after-condition-context"
        # standalone scripts often exit 0 on success; suspicious only when isolated.
        return "medium", "explicit-exit-success-review-needed"

    if kind == "hardcoded-ok-status":
        if _is_comment_line(stripped):
            return "low", "comment"
        if _has_guard_context(lines, idx):
            return "low", "status-set-near-condition-context"
        return "medium", "status-set-without-nearby-condition-context"

    if kind == "hardcoded-return-success":
        if _is_comment_line(stripped):
            return "low", "comment"
        return "low", "normal-return-value-common"

    return base_confidence, "pattern-match"


def scan_file(path: Path, root: Path) -> list[Finding]:
    findings: list[Finding] = []
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError as e:
        return [Finding(str(path.relative_to(root)), 0, "read-error", "high", str(e), str(e))]

    for i, line in enumerate(lines, start=1):
        stripped = line.strip()
        if not stripped:
            continue
        # avoid matching this scanner's own pattern definitions as findings
        if path.name == "scan_hardwired_positives.py" and ("re.compile(" in line or line.lstrip().startswith('("hardcoded-')):
            continue
        for kind, base_confidence, pattern in PATTERNS:
            if pattern.search(line):
                confidence, reason = _classify(path, kind, base_confidence, line, lines, i - 1)
                findings.append(Finding(
                    path=str(path.relative_to(root)),
                    line=i,
                    kind=kind,
                    confidence=confidence,
                    reason=reason,
                    text=stripped[:240],
                ))
    return findings


def parse_args(argv: list[str]) -> argparse.Namespace:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("root", nargs="?", default="/home/codeosuser/CodeOS",
                   help="Directory to scan (default: /home/codeosuser/CodeOS)")
    p.add_argument("--include-hidden", action="store_true",
                   help="Include hidden files/directories (except .git)")
    p.add_argument("--json", action="store_true", help="Output JSON")
    p.add_argument("--kind", action="append", default=[],
                   help="Only include finding kinds containing this substring (repeatable)")
    p.add_argument("--confidence", action="append", default=[],
                   help="Only include findings with confidence containing this value (repeatable: high/medium/low)")
    p.add_argument("--max-per-file", type=int, default=0,
                   help="Limit findings shown per file (0 = no limit)")
    p.add_argument("--fail-on", default="any",
                   help="Exit 1 when matches exist for this confidence selector: any, high, high,medium (default: any)")
    return p.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    root = Path(args.root)
    if not root.exists() or not root.is_dir():
        print(f"error: not a directory: {root}", file=sys.stderr)
        return 2

    findings: list[Finding] = []
    scanned_files = 0
    for path in iter_files(root, include_hidden=args.include_hidden):
        scanned_files += 1
        findings.extend(scan_file(path, root))

    if args.kind:
        needles = [k.lower() for k in args.kind]
        findings = [f for f in findings if any(n in f.kind.lower() for n in needles)]
    if args.confidence:
        needles = [c.lower() for c in args.confidence]
        findings = [f for f in findings if any(n in f.confidence.lower() for n in needles)]

    # group for display
    by_file: dict[str, list[Finding]] = {}
    for f in findings:
        by_file.setdefault(f.path, []).append(f)

    summary = {
        "root": str(root),
        "scanned_files": scanned_files,
        "files_with_findings": len(by_file),
        "finding_count": len(findings),
        "kinds": {},
        "confidences": {},
        "reasons": {},
    }
    for f in findings:
        summary["kinds"][f.kind] = summary["kinds"].get(f.kind, 0) + 1
        summary["confidences"][f.confidence] = summary["confidences"].get(f.confidence, 0) + 1
        summary["reasons"][f.reason] = summary["reasons"].get(f.reason, 0) + 1

    if args.json:
        payload = {
            "summary": summary,
            "findings": [asdict(f) for f in findings],
        }
        print(__import__("json").dumps(payload, indent=2, ensure_ascii=False))
    else:
        print(f"Scanned root: {root}")
        print(f"Scanned files: {scanned_files}")
        print(f"Files with findings: {len(by_file)}")
        print(f"Findings: {len(findings)}")
        if summary["confidences"]:
            print("Confidence:")
            for conf, count in sorted(summary["confidences"].items(), key=lambda kv: (-kv[1], kv[0])):
                print(f"  {conf}: {count}")
        if summary["kinds"]:
            print("Kinds:")
            for kind, count in sorted(summary["kinds"].items(), key=lambda kv: (-kv[1], kv[0])):
                print(f"  {kind}: {count}")
        if summary["reasons"]:
            print("Reasons:")
            for reason, count in sorted(summary["reasons"].items(), key=lambda kv: (-kv[1], kv[0]))[:15]:
                print(f"  {reason}: {count}")
        for path in sorted(by_file):
            items = by_file[path]
            shown = items[: args.max_per_file] if args.max_per_file > 0 else items
            print(f"\n[{path}] ({len(items)} finding(s))")
            for f in shown:
                print(f"  {f.line}: [{f.confidence}/{f.kind}] ({f.reason}) {f.text}")
            if len(shown) < len(items):
                print(f"  ... ({len(items) - len(shown)} more)")

        # Explicit computed verdict (not hardcoded)
        if len(findings) == 0:
            print("\nVerdict: no hard-wired-positive patterns matched.")
        else:
            print(f"\nVerdict: {len(findings)} hard-wired-positive pattern match(es) found (review required).")

    fail_on = {x.strip().lower() for x in args.fail_on.split(',') if x.strip()}
    if 'any' in fail_on or not fail_on:
        failing = findings
    else:
        failing = [f for f in findings if f.confidence.lower() in fail_on]
    return 1 if failing else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
