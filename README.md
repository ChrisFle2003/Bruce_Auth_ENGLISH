# BRUCE v4 and BRUCE Auth v1

BRUCE is a C++20 numerical project engine with a command-line interface. It loads axis definitions, immutable integer-vector states and transition rules from JSON; it can inspect, calculate, append changes and export a human-readable snapshot. A separate, optional **experimental local** authentication addon uses Libsodium and filesystem-backed secret records. The two components do not share a credential store or use the supplied numerical project for authentication.

The included project has 1,024 axes, 16 states and two rules. Its lexicon-derived coordinates are reproducible pseudorandom initialization, **not learned semantic embeddings**. The project is suitable for trying the CLI and developing the loader; no accuracy or security property follows from vector size.

## Quick start

From the repository root, with CMake 3.20+, a C++20 compiler and Unix Makefiles (`make`):

```bash
cmake --preset core-debug
cmake --build --preset core-debug -j2
ctest --preset core-debug
./build/core-debug/brucev4 --project project validate
./build/core-debug/brucev4 --project project info
./build/core-debug/brucev4 --project project distance 9 11
```

Configuration and compilation write only the ignored `build/core-debug/` tree. CTest runs the C++ core test and, when Python 3 is available, project-generation and CLI integration tests using temporary data. The last three commands only read the bundled project. Expected inspection output includes `OK`, `Axes: 1024`, `States: 16 (last_id=16)`, `Rules: 2` and `L1 distance: 6917531`. Relative paths are resolved against the current directory.

To preview regeneration **without writing** project files, run from the root with Python 3:

```bash
python3 -B tools/generate_lexicon_vectors.py --project project
```

`--apply` modifies seven project files and creates backups; see [generator and project data](project/README.md) before using it. To run authentication, first provide Libsodium development headers and pkg-config metadata, then follow [Auth setup](docs/auth/README.md).

## Documentation

- [Documentation index](docs/README.md) and [architecture and data flows](docs/architecture.md)
- [Complete CLI and generator reference](docs/cli.md)
- [Project format and generator](project/README.md)
- [Authentication commands](docs/auth/README.md), [protocol](docs/auth/protocol.md) and [security boundaries](docs/auth/security.md)
- [Repository layout and verification map](docs/repository-layout.md)

## Development and distribution

The default CMake build includes `bruce_core`, `bruce_io`, `brucev4`, `test_core` and `bench_mix_v4`. `BRUCE_BUILD_AUTH=ON` adds Auth libraries, CLI, benchmarks and tests on Linux when Libsodium is available. Python is required for Auth tests when `BUILD_TESTING=ON`. See [development and operations](docs/development.md) for build profiles, tests, limitations and contribution guidance. No package installer, release pipeline, network service or database migrations are defined here. The repository includes an [Apache License 2.0](LICENSE).
