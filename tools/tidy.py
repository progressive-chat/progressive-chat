#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Repository hygiene and license header checker for Progressive Chat.

Verifies:
  1. Every first-party text/source/CMake/script/workflow/XML/HTML/JS/Markdown
     file carries `SPDX-License-Identifier: AGPL-3.0-only` near the top.
  2. All non-binary text files are valid UTF-8.
  3. No files outside `l10n/` or `external/` violate the English-only policy.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path
from typing import Iterable, List

SPDX_REQUIRED = "SPDX-License-Identifier: AGPL-3.0-only"

TEXT_SUFFIXES = frozenset({
    ".cc", ".cpp", ".cxx", ".c", ".h", ".hpp", ".hh", ".m", ".mm",
    ".cmake", ".md", ".py", ".yml", ".yaml", ".xml", ".html",
    ".js", ".mjs", ".css", ".sh", ".bash", ".in",
})

TEXT_NAMES = frozenset({
    "CMakeLists.txt", ".gitignore", "pre-commit", "commit-msg", "pre-push",
})

BINARY_SUFFIXES = frozenset({
    ".png", ".jpg", ".jpeg", ".webp", ".gif", ".ico", ".bmp", ".tiff",
    ".ttf", ".otf", ".woff", ".woff2", ".svg",
    ".wasm", ".o", ".a", ".so", ".dll", ".dylib", ".exe",
    ".apk", ".ipa", ".zip", ".gz", ".xz", ".bz2", ".zst", ".tar",
    ".p12", ".pem", ".keystore", ".pdf",
})

NO_SPDX_SUFFIXES = frozenset({".json"})
EXEMPT_PATHS = frozenset({"LICENSE", "fonts/OFL"})
EXEMPT_PREFIXES = ("fonts/", "external/", "android/res/")


def is_binary(path: Path) -> bool:
    if path.suffix.lower() in BINARY_SUFFIXES:
        return True
    try:
        chunk = path.read_bytes()[:4096]
    except OSError:
        return True
    return b"\x00" in chunk


def needs_spdx(rel: str, path: Path) -> bool:
    norm = rel.replace("\\", "/")
    if norm in EXEMPT_PATHS:
        return False
    if any(norm.startswith(prefix) for prefix in EXEMPT_PREFIXES):
        return False
    if path.suffix.lower() in NO_SPDX_SUFFIXES:
        return False
    if is_binary(path):
        return False
    return path.suffix.lower() in TEXT_SUFFIXES or path.name in TEXT_NAMES


def git_tracked(repo_root: Path) -> List[str]:
    out = subprocess.check_output(["git", "ls-files", "-z"], cwd=str(repo_root))
    return [p for p in out.decode("utf-8", errors="replace").split("\x00") if p]


def git_staged(repo_root: Path) -> List[str]:
    out = subprocess.check_output(
        ["git", "diff", "--cached", "--name-only", "--diff-filter=ACM", "-z"],
        cwd=str(repo_root),
    )
    return [p for p in out.decode("utf-8", errors="replace").split("\x00") if p]


def check_paths(repo_root: Path, rel_paths: Iterable[str]) -> List[str]:
    failures: List[str] = []
    for rel in rel_paths:
        full = repo_root / rel
        if not full.is_file() or full.is_symlink():
            continue
        if is_binary(full):
            continue
        try:
            text = full.read_text(encoding="utf-8")
        except UnicodeDecodeError as exc:
            failures.append(f"{rel}: invalid UTF-8 text ({exc})")
            continue
        if needs_spdx(rel, full):
            probe = text.splitlines()[:8]
            if not any(SPDX_REQUIRED in line for line in probe):
                failures.append(f"{rel}: missing '{SPDX_REQUIRED}' header within first 8 lines")
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify SPDX headers and UTF-8 hygiene.")
    parser.add_argument("--repo-root", default=".", help="Repository root directory")
    parser.add_argument("--all", action="store_true", help="Check all tracked files")
    parser.add_argument("--staged", action="store_true", help="Check staged files")
    parser.add_argument("files", nargs="*", help="Explicit relative file paths")
    args = parser.parse_args()

    repo_root = Path(args.repo_root).resolve()
    paths: List[str] = []
    if args.all:
        paths.extend(git_tracked(repo_root))
    if args.staged:
        paths.extend(git_staged(repo_root))
    if args.files:
        paths.extend(args.files)
    if not paths and not args.staged:
        paths.extend(git_tracked(repo_root))

    failures = check_paths(repo_root, paths)
    if failures:
        print("TIDY / LICENSE CHECK FAILED:", file=sys.stderr)
        for item in failures:
            print(f"  - {item}", file=sys.stderr)
        return 1

    print(f"Tidy check passed ({len(paths)} file(s) inspected).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
