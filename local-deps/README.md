# Optional local build dependencies

The `auth-local-release` CMake preset points pkg-config at `local-deps/libsodium/`, expecting previously extracted official x86-64 Libsodium development files (>=1.0.18). This directory is ignored by Git and **the package files are absent in this checkout**. The README alone does not satisfy the dependency. No package is downloaded or installed by CMake. On a suitable Linux system, provide system development headers/library/pkg-config metadata and use `auth-release` instead; see the [Auth build guide](../docs/auth/README.md).
