# Vendored raylib (roadmap #28)

- **Upstream:** https://github.com/raysan5/raylib
- **Pinned tag:** `6.2` (release published 2026-10-15)
- **License:** zlib/libpng — see `LICENSE`.
- **Contents:** the upstream `src/` and `cmake/` trees plus the top-level
  `CMakeLists.txt` / `CMakeOptions.txt`. Docs, examples, projects, logo and
  the bundled `src/Makefile` were trimmed; nothing in `src/` that the CMake
  build needs was changed.
- **Why vendored:** builds must never download at configure/build time, and
  Android (#30) has to compile raylib from source with the NDK. The client is
  built through our own `CMakeLists.txt` behind `NEPALI_BUILD_RAYLIB`; the
  default build stays free of GL and keeps `core`/`net` untouched.

To refresh, download the exact tag and replace `src/` and `cmake/`, then
re-run the raylib client build and the smoke tests.
