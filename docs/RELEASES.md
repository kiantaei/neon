# GitHub builds and releases

`.github/workflows/build-and-release.yml` builds everything from one commit on
Linux amd64 and Windows amd64:

1. configure and build the C++ engine with the `release` CMake preset and run
   CTest,
2. build the Rust workspace and run its unit tests,
3. run `neon-mcp --selftest` and `neon-editor --smoke-test` against the real CLI,
4. package exactly two archives with `xtask`,
5. on a `v*` tag, publish both archives to a GitHub release **marked as a
   pre-release**.

`.github/workflows/core-check.yml` is the fast companion: it checks and tests the
engine-independent crates (`neon-core`, `neon-mcp`, `xtask`) and validates the MCP
tool surface without needing a GPU.

## Tag convention

| Tag | GitHub release |
| --- | --- |
| `v0.2.0` | Pre-release |
| `v0.2.0-rc.1` | Pre-release |
| `v0.2.0-beta.2` | Pre-release |

Every tag starting with `v` publishes a pre-release; nothing is promoted to
"latest" automatically. Use a tag that points to a commit containing the
workflow. Creating a tag is a maintainer operation; the workflow does not create
or push tags itself.

## Published files

Each platform job builds the engine plus the Rust tools and packages one archive:

- `neon-linux-amd64.zip`
- `neon-windows-amd64.zip`

Each archive contains executables and documentation only, with no source code:
`neon-editor` (`neon-editor.exe` on Windows), `neon-mcp` (`neon-mcp.exe`),
`neon` (`neon.exe`), `neon_tests`, `EngineValidation`, `docs/`, `README.txt`,
`README.md`, and `LICENSE`. Packaging is done by the `xtask` crate
(`cargo run -p xtask -- package --target linux-amd64`), which writes a stored
(zip, dependency-free) archive. Both packaged binaries are self-checked before
upload, and the archive's zip directory is verified afterwards.

The release job uploads the archives with `--clobber`, so a rerun of the same tag
refreshes assets without duplicating them.

## Reading a failed build

Every step in `.github/workflows/build-and-release.yml` pipes its output through
`tee` into `$RUNNER_TEMP/<step>.log`. When a job fails, the `Publish build
diagnostics` step runs `.github/scripts/publish-diagnostics.sh`, which strips
ANSI colours, keeps the compiler, CMake, Cargo and test diagnostics, and posts
them as a commit comment (one comment per runner, newest log first). The comment
is the place to look: job log archives are not always retrievable.

`neon-editor --smoke-test` and `neon-mcp --selftest` print a JSON report with one
entry per check, and a failing check carries the tool's own error text, so the
comment usually names the cause directly.

The archive is checked by `.github/scripts/verify-archive.py` before it is
uploaded: readable zip, no corrupt entry, `neon-editor`, `neon-mcp`, `neon`,
`README`, `LICENSE` and `docs/` all present.
