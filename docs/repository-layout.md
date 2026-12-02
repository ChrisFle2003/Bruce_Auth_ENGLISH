# Repository map and verification matrix

A `.git` directory became available during this review. It contains an unborn branch with a populated index and no `HEAD` commit. Git rejects the directory as dubious ownership unless a per-command `safe.directory` override is supplied; staged entries therefore are not evidence of committed history. The documentation-only working-tree diff was checked with that override. The old path migration manifest is under `archive/2026-12-02/`; archived build trees mentioned by older documents are **not present** in this copy. Old CMake caches are not portable. The local Libsodium directory contains only its README here, so `auth-local-release` cannot configure on this machine as supplied.

| Area | Role | Documentation | Verification in this review |
|---|---|---|---|
| `include/bruce/core/`, `src/core_*` | Axes, immutable state store, rules, deterministic arithmetic | [Architecture](architecture.md), [CLI](cli.md) | Source and CTest `core` |
| `include/bruce/io/`, `src/io_*`, `src/minijson.cpp` | JSON parser, project load order and export | [Architecture](architecture.md), [project](../project/README.md) | Source, `validate`/`info`, project integration tests |
| `src/cli_main.cpp`, `include/bruce/observer/` | Core CLI and regex-based optional router | [CLI](cli.md) | Source, project command tests; router fixture not repeated separately |
| `src/auth/`, `include/bruce/auth/` | Optional local Auth crypto, service, store, CLI | [Auth](auth/README.md), [protocol](auth/protocol.md), [security](auth/security.md) | Source and test inspection; build unavailable without Libsodium development package |
| `project/`, `io/schema/` | Bundled sample project and informational schemas | [Project](../project/README.md) | Read-only CLI load and generator preview |
| `tools/`, `bench/` | Python project generator, Windows wrapper and C++ benchmarks | [Tools](../tools/README.md), [CLI](cli.md#developer-utilities) | Generator preview; benchmark sources inspected |
| `tests/`, `CMakeLists.txt`, `CMakePresets.json`, `CMakeSettings.json` | Core/Auth test registration, build presets | [Development](development.md) | Core configure/build and 3/3 CTest targets passed |
| `docs/auth/history/`, `archive/2026-12-02/` | Dated reports, prior assets and move manifest | [Historical index](auth/history/README.md) | Documentation inspected; historic tests not rerun |

There are no workspace packages, container definitions, remote API declarations, database migrations, or CI workflows in this tree. `.gitignore` excludes generated build trees, local Libsodium contents and Python bytecode. The repository has an Apache 2.0 license.

## Current local checks (2 December 2026)

Executed from the repository root: `cmake --preset core-debug`, `cmake --build --preset core-debug -j2`, and `ctest --preset core-debug` all succeeded; CTest passed `core`, `project_generation`, and `project_commands` (3/3). `brucev4 --project project validate` returned `OK`; `info` reported 1,024 axes, 16 states, two rules. `python3 -B tools/generate_lexicon_vectors.py --project project` reported preview mode without modifying project files. `pkg-config --modversion libsodium` found no package; Auth configuration and tests were therefore not executed. These observations do not revalidate the dated performance, sanitizer, fault-injection or power-loss claims in historical reports.
