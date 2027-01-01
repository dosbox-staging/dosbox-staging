---
description: How to build DOSBox Staging and run the unit tests
globs: "**/*"
---

# Building and testing

Use CMake presets from the command line, as described in the build guide of the
platform. Don't invent other build commands or presets.

| Platform | Guide                   | Debug preset     |
|----------|-------------------------|------------------|
| macOS    | `docs/build-macos.md`   | `debug-macos`    |
| Linux    | `docs/build-linux.md`   | `debug-linux`    |
| Windows  | `docs/build-windows.md` | `debug-windows`  |

    cmake --preset=<preset>
    cmake --build --preset=<preset>
    ctest -j 8 --preset=<preset>

- Re-run the configure step after adding, removing, or renaming source files.
- See `docs/build-testing.md` for running only some of the tests.
- To check all commits of a branch, see `commits.md`.
