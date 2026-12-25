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
