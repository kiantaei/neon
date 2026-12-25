#!/usr/bin/env python3
"""Checks that a packaged release archive is complete and readable.

Usage: verify-archive.py <path/to/neon-<target>.zip>
"""

from __future__ import annotations

import sys
import zipfile

REQUIRED_STEMS = ("neon-editor", "neon-mcp", "neon")


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print("usage: verify-archive.py <archive.zip>", file=sys.stderr)
        return 2

    archive = argv[1]
    try:
        with zipfile.ZipFile(archive) as bundle:
            names = bundle.namelist()
            corrupt = bundle.testzip()
    except (OSError, zipfile.BadZipFile) as error:
        print(f"{archive}: cannot be read ({error})", file=sys.stderr)
        return 1

    if corrupt is not None:
        print(f"{archive}: corrupt entry {corrupt}", file=sys.stderr)
        return 1

    problems = [
        f"{stem} missing" for stem in REQUIRED_STEMS if not any(stem in name for name in names)
    ]
    joined = "\n".join(names)
    if "README" not in joined:
        problems.append("README missing")
    if "LICENSE" not in joined:
        problems.append("LICENSE missing")
    if not any(name.startswith("docs/") or "/docs/" in name for name in names):
        problems.append("docs missing")

    if problems:
        print(f"{archive}: {'; '.join(problems)}", file=sys.stderr)
        for name in names:
            print(f"  {name}", file=sys.stderr)
        return 1

    print(f"{archive}: {len(names)} entries, all required members present")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
