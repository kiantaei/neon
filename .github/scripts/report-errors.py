#!/usr/bin/env python3
"""Turn captured build logs into GitHub Actions error annotations.

Cargo and CMake write their diagnostics to free-form logs that the workflow tee's
into ``$RUNNER_TEMP/*.log``. Those logs are only reachable from the runner, so on
failure this script re-emits the interesting lines as ``::error::`` workflow
commands, which GitHub surfaces on the check run.

Usage (from a workflow step with ``if: failure()``)::

    python3 .github/scripts/report-errors.py [--limit N] [--prefix cargo-]
"""

from __future__ import annotations

import argparse
import glob
import os
import re
import sys

# Lines that start a diagnostic worth reporting.
PATTERNS = (
    re.compile(r"^error(\[|:)"),
    re.compile(r"^error: "),
    re.compile(r"^ *--> "),
    re.compile(r"^CMake Error"),
    re.compile(r"^\S+ error: "),
    re.compile(r"^\S+\(\d+\): error "),
    re.compile(r"^fatal error"),
    re.compile(r"^thread '.*' panicked"),
    re.compile(r"^error[ :]could not"),
    re.compile(r"^Failed to "),
    re.compile(r"^make.*\*\*\*"),
    re.compile(r"^ninja: build stopped"),
    re.compile(r"^##\[error\]"),
)


def annotation(message: str) -> str:
    """Workflow commands are single-line and length limited."""
    cleaned = message.replace("\r", " ").replace("\n", " ")
    cleaned = re.sub(r"%", "%25", cleaned)
    cleaned = re.sub(r"\r", "%0D", cleaned)
    cleaned = re.sub(r"\n", "%0A", cleaned)
    return cleaned[:900]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--limit", type=int, default=20, help="maximum annotations to emit")
    parser.add_argument("--prefix", default="", help="only read logs whose name starts with this")
    parser.add_argument("--dir", default=os.environ.get("RUNNER_TEMP", "/tmp"))
    options = parser.parse_args()

    logs = sorted(glob.glob(os.path.join(options.dir, f"{options.prefix}*.log")))
    if not logs:
        print("::error::no build logs were captured, the failure happened before the build")
        return 0

    emitted = 0
    seen: set[str] = set()
    for path in logs:
        try:
            with open(path, "r", encoding="utf-8", errors="replace") as handle:
                lines = handle.read().splitlines()
        except OSError as error:  # pragma: no cover - defensive
            print(f"::warning::could not read {path}: {error}")
            continue
        for index, line in enumerate(lines):
            if not any(pattern.match(line) for pattern in PATTERNS):
                continue
            context = " | ".join(part.strip() for part in lines[index : index + 3] if part.strip())
            if context in seen:
                continue
            seen.add(context)
            print(f"::error title={os.path.basename(path)}::{annotation(context)}")
            emitted += 1
            if emitted >= options.limit:
                print(f"reported {emitted} diagnostics from {len(logs)} log(s)")
                return 0
    print(f"reported {emitted} diagnostics from {len(logs)} log(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
