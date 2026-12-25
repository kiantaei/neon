#!/usr/bin/env bash
# Publishes captured build diagnostics so a CI failure is readable without
# downloading the job log archive.
#
# The workflow tee's every build into "$RUNNER_TEMP/<tool>-*.log". On failure
# this script extracts the interesting lines, truncates them to something
# readable and posts them as a commit comment. Comments are deleted again once a
# run is green (or by the maintainers), so they never linger.
#
# Usage: publish-diagnostics.sh [MAX_LINES]

set -uo pipefail

limit="${1:-160}"
repo="${GITHUB_REPOSITORY:-}"
sha="${GITHUB_SHA:-}"
temp="${RUNNER_TEMP:-/tmp}"
body_file="$(mktemp)"
marker="<!-- neon-ci-diagnostics -->"

if [ -z "$repo" ] || [ -z "$sha" ]; then
  echo "not running inside GitHub Actions; skipping diagnostics"
  exit 0
fi

{
  echo "$marker"
  echo "### CI build diagnostics"
  echo
  echo "Captured from \`$GITHUB_WORKFLOW\` / \`$GITHUB_JOB\` for \`${sha:0:9}\` on \`${RUNNER_OS:-unknown}\`."
  echo
  shopt -s nullglob
  found=0
  for log in "$temp"/*.log; do
    found=1
    echo "<details><summary><code>${log##*/}</code></summary>"
    echo
    echo '```text'
    # Diagnostics plus the tail, which is where linkers and CMake put the cause.
    grep -nE '^(error|CMake Error|fatal error|make[^:]*\*\*\*|ninja: build stopped|thread .* panicked|error C[0-9]{4}|  --> |undefined reference|cannot find -l)' \
      -A 3 "$log" 2>/dev/null | head -n "$limit"
    echo '...'
    tail -n 25 "$log" 2>/dev/null
    echo '```'
    echo
    echo "</details>"
    echo
  done
  if [ "$found" -eq 0 ]; then
    echo "_No build log was captured: the job failed before the build started._"
  fi
} > "$body_file"

if ! gh api -X POST "repos/$repo/commits/$sha/comments" -F body=@"$body_file" >/dev/null 2>&1; then
  echo "could not post the diagnostics comment; dumping them locally instead"
  cat "$body_file"
fi

rm -f "$body_file"
echo "diagnostics published"
