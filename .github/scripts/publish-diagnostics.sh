#!/usr/bin/env bash
# Publishes captured build diagnostics so a CI failure is readable without
# downloading the job log archive.
#
# Every build step tee's its output into "$RUNNER_TEMP/<step>.log". On failure
# this script extracts the compiler/CMake/cargo/test diagnostics (ANSI stripped,
# deduplicated) and posts them as a commit comment. Logs are ordered newest
# first, because the first failing step is the one that wrote last.
#
# Usage: publish-diagnostics.sh [MAX_BYTES]

set -uo pipefail

budget="${1:-45000}"
repo="${GITHUB_REPOSITORY:-}"
sha="${GITHUB_SHA:-}"
temp="${RUNNER_TEMP:-/tmp}"
body_file="$(mktemp)"
# One comment per runner, so the Linux and Windows jobs of the same commit do
# not overwrite each other''s diagnostics.
marker="<!-- neon-ci-diagnostics ${RUNNER_OS:-unknown} -->"
python_bin="$(command -v python3 || command -v python || true)"

if [ -z "$repo" ] || [ -z "$sha" ]; then
  echo "not running inside GitHub Actions; skipping diagnostics"
  exit 0
fi

if [ -z "$python_bin" ]; then
  echo "no python available; cannot filter the logs"
  exit 0
fi

"$python_bin" - "$temp" "$budget" "$GITHUB_WORKFLOW" "$GITHUB_JOB" "$sha" "${RUNNER_OS:-unknown}" > "$body_file" <<'PY'
import glob
import os
import re
import sys

temp, budget, workflow, job, sha, runner = sys.argv[1:7]
budget = int(budget)

ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")

# Never interesting: cargo's verbose one-line rustc invocations and their
# "--error-format=json" flags would otherwise match an "error" pattern.
NOISE = re.compile(r"--error-format=|--crate-name|^\s*Running `|^\s*Compiling |^\s*Fresh ")

START = re.compile(
    r"^(error(\[|: )|warning: unused|CMake Error|CMake Warning|fatal error|"
    r"FAILED|Failure:|make(\[\d+\])?: \*\*\*|ninja: build stopped|"
    r"thread '.*' panicked|test result: FAILED|failures:|---- |"
    r"\s*left:|\s*right:|assertion|undefined reference|collect2: error|"
    r"error C\d{4}|error LNK\d{4}|LNK\d{4}|"
    r"\s*[A-Za-z]:\\.*: (error|fatal error) |\s*\d+>.*error |"
    r"\s*\"ok\": false|\s*\"passed\": false|failed to )"
)

CONTEXT = 5
PER_LOG_CAP = 12000

out = [
    f"<!-- neon-ci-diagnostics {runner} -->",
    "### CI build diagnostics",
    "",
    f"- workflow: `{workflow}` / `{job}`",
    f"- commit: `{sha[:9]}` on `{runner}`",
    "",
]
seen: set[str] = set()
published = 0

def logs_by_recency():
    paths = glob.glob(os.path.join(temp, "*.log"))
    return sorted(paths, key=lambda path: os.path.getmtime(path), reverse=True)

for path in logs_by_recency():
    name = os.path.basename(path)
    try:
        raw = open(path, "r", encoding="utf-8", errors="replace").read()
    except OSError as error:
        out += [f"could not read {name}: {error}", ""]
        continue

    lines = [ANSI.sub("", line).rstrip() for line in raw.splitlines()]
    picked: list[str] = []
    previous = -10
    for index, line in enumerate(lines):
        if NOISE.search(line):
            continue
        if START.search(line):
            if index > previous + 1:
                picked.append("...")
            for offset in range(max(0, index - CONTEXT), min(len(lines), index + CONTEXT + 1)):
                candidate = lines[offset]
                if NOISE.search(candidate):
                    continue
                picked.append(candidate)
            previous = index

    if not picked:
        # Small logs (self-test reports, packaging output) have no compiler
        # diagnostics but their tail is exactly what explains the failure.
        body = [line for line in lines if line.strip()]
        if len(body) > 400 or not body:
            continue
        picked = body[-30:]

    block: list[str] = []
    size = 0
    for line in picked:
        if line in seen:
            continue
        seen.add(line)
        size += len(line) + 1
        if size > PER_LOG_CAP:
            block.append("... (truncated)")
            break
        block.append(line)
    if not block:
        continue

    out += [
        f"<details open><summary><code>{name}</code> ({len(block)} lines)</summary>",
        "",
        "```text",
        *block,
        "```",
        "</details>",
        "",
    ]
    published += len(block)
    if published > budget:
        out.append("... (byte budget reached; remaining logs omitted)")
        break

if published == 0:
    newest = logs_by_recency()
    if newest:
        name = os.path.basename(newest[0])
        tail = [ANSI.sub("", line).rstrip() for line in
                open(newest[0], "r", encoding="utf-8", errors="replace").read().splitlines()]
        out += [f"no compiler diagnostics matched; tail of <code>{name}</code>:",
                "", "```text", *tail[-40:], "```", ""]
    else:
        out.append("no log files were captured")

print("\n".join(out))
PY

if [ ! -s "$body_file" ]; then
  echo "no diagnostics to publish"
  exit 0
fi

existing="$(gh api "repos/$repo/commits/$sha/comments" --paginate -q ".[] | select(.body | contains(\"$marker\")) | .id" 2>/dev/null | tail -1)"
if [ -n "$existing" ]; then
  gh api -X PATCH "repos/$repo/comments/$existing" -f body="$(cat "$body_file")" > /dev/null \
    && echo "updated diagnostics comment $existing"
else
  gh api -X POST "repos/$repo/commits/$sha/comments" -f body="$(cat "$body_file")" > /dev/null \
    && echo "posted diagnostics comment on $sha"
fi
