#!/usr/bin/env bash
# Publishes captured build diagnostics so a CI failure is readable without
# downloading the job log archive.
#
# Every build step tee's its output into "$RUNNER_TEMP/<tool>-*.log". On failure
# this script extracts the compiler/CMake diagnostics (ANSI stripped, deduped)
# and posts them as a commit comment. The comment is meant to be deleted once the
# run is green.
#
# Usage: publish-diagnostics.sh [MAX_BYTES]

set -uo pipefail

budget="${1:-45000}"
repo="${GITHUB_REPOSITORY:-}"
sha="${GITHUB_SHA:-}"
temp="${RUNNER_TEMP:-/tmp}"
body_file="$(mktemp)"
marker="<!-- neon-ci-diagnostics -->"
python_bin="$(command -v python3 || command -v python || true)"

if [ -z "$repo" ] || [ -z "$sha" ]; then
  echo "not running inside GitHub Actions; skipping diagnostics"
  exit 0
fi

if [ -z "$python_bin" ]; then
  echo "no python available; cannot filter the logs"
  exit 0
fi

"$python_bin" - "$temp" "$budget" "$GITHUB_WORKFLOW" "$GITHUB_JOB" "$sha" "$RUNNER_OS" > "$body_file" <<'PY'
import glob
import os
import re
import sys

temp, budget, workflow, job, sha, runner = sys.argv[1:7]
budget = int(budget)

ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
START = re.compile(
    r"^(error(\[|:)|error\b|warning: unused|CMake Error|fatal error|"
    r"make\[?\d*\]?: \*\*\*|ninja: build stopped|thread '.*' panicked|"
    r"undefined reference|ld\.exe|cl\.exe|LNK\d+|error C\d+|"
    r"cargo: |[0-9]+ Error\(s\)|failures:|---- |test result: FAILED|"
    r"assertion|\s*left:|\s*right:|panicked at|"
    r"^\s*[A-Za-z]:\\.*: (error|fatal error) |"
    r"^\s*[0-9]+>.*error |error C[0-9]{4}|error LNK[0-9]{4}|"
    r"^\s*(Error|FAILED|Failure) )"
)

out = [
    "<!-- neon-ci-diagnostics -->",
    f"### CI build diagnostics",
    "",
    f"- workflow: `{workflow}` / `{job}`",
    f"- commit: `{sha[:9]}` on `{runner}`",
    "",
]
seen: set[str] = set()

for path in sorted(glob.glob(os.path.join(temp, "*.log"))):
    name = os.path.basename(path)
    try:
        raw = open(path, "r", encoding="utf-8", errors="replace").read()
    except OSError as error:
        out += [f"could not read {name}: {error}", ""]
        continue
    lines = [ANSI.sub("", line).rstrip() for line in raw.splitlines()]

    picked: list[str] = []
    index = 0
    while index < len(lines):
        line = lines[index]
        if START.match(line):
            key = line.strip()[:200]
            if key not in seen:
                seen.add(key)
                picked.append(line[:400])
                # Two lines of context: the location and the first detail line.
                for follow in lines[index + 1 : index + 6]:
                    if follow.strip() and not START.match(follow):
                        picked.append("    " + follow[:400])
                picked.append("")
        index += 1

    if not picked:
        tail = [line for line in lines if line.strip()][-30:]
        if not tail:
            continue
        picked = tail
    out.append(f"<details open><summary><code>{name}</code> ({len(picked)} lines)</summary>")
    out.append("")
    out.append("```text")
    out.append("\n".join(picked))
    out.append("```")
    out.append("</details>")
    out.append("")

text = "\n".join(out)
if len(text) > budget:
    text = text[:budget] + "\n...\n(truncated)\n"
print(text)
PY

if ! gh api -X POST "repos/$repo/commits/$sha/comments" -F body=@"$body_file" >/dev/null 2>&1; then
  echo "could not post the diagnostics comment; dumping them instead"
  cat "$body_file"
fi

rm -f "$body_file"
echo "diagnostics published"
