# Native VHD: M1 implementation review

## Scope and changes

- Added the small `DiskImage` interface and owning `RawDiskImage` backend in
  `src/ints/`. The interface exposes single-sector transfers, explicit byte
  counts/errors, logical capacity, access mode, and optional native geometry.
- `EmulatedDisk` owns its backend and delegates absolute-sector I/O. CHS
  translation, BIOS geometry/activation, floppy equipment updates, shared outer
  disk ownership, and BIOS status mapping remain in the existing layer.
- A pre-transfer callback preserves disk delay placement, with guest/DOS timing
  policy outside storage. The backend restores position and stream direction
  afterward because delays can run guest interrupts and nested disk I/O.
- Raw short reads still succeed without clearing unread buffer bytes. Positive
  partial writes still succeed; zero-byte writes fail. Raw writes may extend
  files. Sequential positioning and direction-change seeks remain intact.
- All three production construction paths propagate effective read-only mode,
  including BOOT's mounted-local-drive and host-path fallback paths.
- New status values, sector sizes, and fixture values use named constants.

BOOT's cartridge loader and parser match HEAD exactly. There are no cartridge
hardening changes, new cartridge stream-management rules, or cartridge-specific
unit tests. Existing BOOT stream aliases remain compatible with the legacy
constructor adapter. No VHD parsing/detection or MAKEIMG changes are included.
Legacy 511-byte footers remain excluded from future support.

## Validation

Windows Debug, using the existing ClangCL/Visual Studio CMake preset:

| Check | Result |
| --- | --- |
| Six raw characterization tests against the pre-refactor implementation | Passed |
| `cmake --build --preset debug-windows -j 8` | Passed, emulator and tests |
| `ctest --preset debug-windows -j 8` | No failures: 938 passed, one skipped, four disabled |
| Headless raw HDD boot, guest INT 13h read/write, persistence across a second boot | Passed |
| Headless raw floppy boot, guest INT 13h read/write, persistence across a second boot | Passed |
| Existing two-cartridge BOOT compatibility smoke check | Passed |
| Cartridge loader/parser comparison against HEAD | Identical |
| Project clang-format and whitespace checks | Passed |

Tests cover CHS/absolute equivalence (including track crossing), configurable
sector size, alternating transfers, EOF/short-read buffer contents, extension,
read-only failure, capacity-query positioning, transfer callbacks, invalid offset
arithmetic, injected partial/error results at the BIOS adapter, and final shared
reference destruction. FAT integration creates a file, writes it, unmounts,
remounts, and checks its contents and effective access mode.

Current validation evidence is in `build/new-vhd-m1-scoped-build.log`,
`build/new-vhd-m1-scoped-tests.log`, and `build/new-vhd-m1-scoped-smoke.log`.
`build/new-vhd-m1-smoke.py` generates disposable synthetic x86 fixtures and runs
headlessly; no guest OS images are included. Generated mount-test directories
were removed after validation.

## Disk-backend review fixes

Three regression tests reproduced incorrect outer-sector access when callbacks
performed nested reads or capacity queries. The backend now prepares the requested
position/direction again after a callback, without repeating the delay. Failed
constructor/transfer seeks leave the cached position unknown. These fixes and
tests are retained because they directly verify the new storage boundary.

## Limits

- Linux/macOS builds and DOS/Windows 9x guest boots were not run. Guest smoke
  checks execute synthetic x86 code through the real BOOT/INT 13h paths.
- Partial-write and seek-failure status mapping is tested with an injected
  backend result; real host disk-full/short-write faults were not induced.
  Existing stdio flush/close error behavior remains unchanged.
- The backend rejects negative/overflowing offsets and empty sector spans.
  Existing valid mount sector sizes remain supported; raw capacity is not used
  as an I/O bound.
- The skipped prefetch test and four disabled port-container cases are existing
  suite exclusions.

## Proposed commits after approval

1. `Characterize raw emulated disk I/O behavior`: the six initial regression
   tests and CMake registration, using the original constructor signature. These
   were built and passed before implementation.
2. `Introduce disk image storage abstraction`: the interface/backend, delegation,
   access-mode wiring, remaining backend/integration tests, and this review note.
   Update the characterization tests' constructor calls alongside the constructor
   change so this commit also builds independently.

No commits have been created. The completed `EmulatedDisk` rename and unrelated
untracked `subprojects/` contents are preserved. After approval, validate each
resulting commit with `scripts/tools/compile-commits.sh --test` using the
appropriate preset.
