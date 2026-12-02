# Development and operation

## Build requirements and profiles

CMake 3.20+, a C++20 compiler and a build tool are required for the core. The supplied presets use Unix Makefiles. Python 3 enables two project integration tests. `CMakeSettings.json` supplies Visual Studio/Ninja settings but Windows has not been verified here; Auth CMake explicitly requires Linux. No dependency lockfile or language package manager is used.

| Preset | Output | Additional prerequisites | Effects |
|---|---|---|---|
| `core-debug` | `build/core-debug/` | Core toolchain; Python optional | Debug, assertions and CTest; Auth off |
| `auth-release` | `build/auth-release/` | Linux, pkg-config, Libsodium >=1.0.18 development installation, Threads, Python for tests | Release core and Auth binaries/tests |
| `auth-local-release` | `build/auth-local-release/` | As above, plus already extracted x86-64 files under `local-deps/libsodium/` | Overrides pkg-config sysroot/search via preset; **not portable or supplied by a fresh checkout** |

From the repository root, after providing the relevant dependencies:

```bash
cmake --preset core-debug
cmake --build --preset core-debug -j2
ctest --preset core-debug
```

For Auth on Linux with system Libsodium development files, substitute `auth-release` in all three commands. The local variant is only usable when its ignored package files already exist. Configuration does not fetch or install dependencies. Builds write an ignored tree; CTest creates temporary synthetic stores/projects and may take tens of seconds. The Auth CMake flag is `BRUCE_BUILD_AUTH` (default `OFF`); `BUILD_TESTING` controls CTest targets; `BRUCE_AUTH_BUILD_FUZZ` (default `OFF`) adds bounded GCC trace-pc tests only with Auth and testing enabled. The latter is not libFuzzer. No repository lint, formatter, install target, container image, CI/CD workflow or release automation is defined.

For focused checks after a core change, run `ctest --preset core-debug`. After an Auth change, build and run `ctest --preset auth-release` on a suitable Linux host. The C++ tests cover core math and Auth crypto/storage/service, locking, fault injection and recovery. Python tests cover generation, project CLI behavior, Auth CLI, resources and independent reference checks. Benchmarks under `bench/` measure synthetic workloads, not correctness or cryptographic security. Historic sanitizer and stress runs are indexed in [Auth history](auth/history/README.md).

## Project data and maintenance

The bundled `project/` is readable by the core quick start. Do not edit its generated axes/states/rules casually: patch IDs, vector dimensions and optional manifests must remain consistent. Generator preview is read-only; `--apply` replaces seven files and backs up replaced files under `project/backups/lexicon-vector-generator/`, but does not back up the lexicon, router or patches. A full copy of the project is appropriate before changes. See the [project guide](../project/README.md) and [CLI reference](cli.md).

For an Auth store, use separate local DB and secret directories with secure ownership/permissions. Back up via the CLI and keep the generated recovery key separately; restore into empty destination roots. Run status and login with artificial credentials when testing recovery. The [Auth guide](auth/README.md) describes the exact commands and their effects. There is no service supervisor, network deployment procedure or rolling upgrade mechanism.

## Extending the code

- Add numerical operations in `include/bruce/core/` and `src/core_*.cpp`; keep filesystem and JSON concerns in `bruce_io`.
- Change project loading in `src/io_project_load.cpp` with coverage in `tests/test_project_generation.py` or `tests/test_project_commands.py`; JSON schemas are reference files, not a runtime validator.
- Extend CLI dispatch in `src/cli_main.cpp` and update [the CLI reference](cli.md) and executable tests. `include/bruce/observer/cli_usage.hpp` currently omits `route` despite its implementation.
- Auth changes touch the separate `src/auth/` pipeline and should preserve crash/locking and reference tests. The public headers are in `include/bruce/auth/`.

The repository contains [Apache License 2.0](../LICENSE). No contributor agreement, branching policy, release tagging convention or published support commitment is specified. Review the applicable test suite and document user-facing changes with any contribution.

## Known limits and troubleshooting

| Symptom | Likely cause / next action |
|---|---|
| Core cannot load axes, states or rules | Use a full project path, not just a lexicon; check working directory and JSON files. |
| Duplicate or nonmonotonic state ID | Inspect selected state files and patches in load order. |
| Vector length mismatch | Align every loaded state, rule and patch with the axis count. |
| `route` cannot open router files | Supply `router/actions.json` and `router/policy.json`; the bundled project does not include them. |
| Auth CMake cannot find Libsodium | Install/provide compatible development headers and pkg-config metadata; a runtime library alone is insufficient. |
| Auth lock appears stuck | Another local operation may hold it; there is no lock timeout. Preserve the store and investigate the owning process. |
| Auth returns exit 3 | Commit durability is unclear; reopen the store and inspect status before any retry. |

See the [CLI troubleshooting table](cli.md#troubleshooting) and [Auth security limits](auth/security.md). Power-loss behavior has a [test plan](auth/power-loss-preparation.md), not a completed hardware test.
