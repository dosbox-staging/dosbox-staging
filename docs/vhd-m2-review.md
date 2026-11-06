# Native VHD: M2 implementation review

## Scope

M2 adds the original VHD footer codec, fixed-image backend, and fixed-image
creation primitive in `src/ints/vhd_disk_image.h/.cpp`. It uses the M1
`DiskImage` interface. Existing raw-image code, mounting, BOOT, cartridge handling,
and MAKEIMG are unchanged. Mount detection remains M4; dynamic allocation remains
M3 and differencing remains M5. No commits have been created.

The implementation is original code based on Microsoft's [October 2006 VHD
specification][spec], inspected during M0. No implementation library was imported.
New protocol values, field offsets, sizes, and limits use named constants.

## Behavior and decisions

- Footer parsing and serialization use explicit big-endian byte operations and
  the one's-complement checksum. Fields include features, version, type, sizes,
  geometry, timestamp, creator metadata, UUID, and saved-state flag.
- Only 512-byte footers are supported. The specification's 32-bit spelling of
  the unused data-offset sentinel is accepted within that 512-byte format;
  serialization emits the interoperable all-64-bits-set spelling. This does not
  add support for legacy 511-byte footers.
- Metadata validation rejects unsupported versions/features, reserved disk types,
  invalid/unaligned capacities, invalid geometry/offsets, zero UUIDs, invalid
  saved-state values, and nonzero reserved bytes. UUIDs remain opaque bytes;
  RFC version/variant restrictions are not imposed on existing producer IDs.
- Current size determines capacity; original size is retained independently.
  Capacities must be positive, sector aligned, and no larger than 2040 GiB.
  Geometry is validated separately. A rounded CHS product can be smaller than
  capacity; fully saturated CHS is accepted as the known LBA-size convention
  used by QEMU's `force_size` images. Other CHS products exceeding capacity fail.
  The specification's zero-cylinder geometry (`0/4/17`) is accepted for
  capacities below 68 sectors; zero cylinders remain invalid for larger disks
  or other geometry. Logical capacity still comes from current size.
- `VhdDiskImage::Open` owns its supplied stream on success and failure. It
  validates the trailing footer and exact fixed-image extent before returning an
  object. Valid dynamic/differencing footer types receive an explicit unsupported
  backend error in M2. There is no raw fallback or repair on open.
- Sector I/O requires exactly 512 bytes, checks logical bounds, and cannot expose
  or overwrite the footer of a valid opened image. Like `RawDiskImage`, it caches
  the stream position and last I/O direction, seeking only when the offset or
  direction changes. Callback-induced nested I/O updates that same cache, and
  the outer request restores its position/direction as needed. Failed transfers
  invalidate the cached position. Capacity queries use footer metadata without
  touching the stream. Host extent is checked on open, not per sector; callers
  must not modify the backing file outside the backend while it is open. Short
  reads fail; writes check full transfer and flush errors. Read-only writes fail
  without modifying data.
- `CreateFixed` takes an empty writable binary update stream and caller-supplied
  identity, timestamp, creator, capacity and geometry metadata. It creates a
  zero-filled logical payload and a trailing footer directly, without a temporary
  raw image. Host filesystems may represent the zero-filled region sparsely.
  It refuses nonempty targets, reports write/flush failures, and reopens the
  completed output through normal validation before returning an image. The
  caller owns path/overwrite policy and cleanup of unsuccessful output.

## Validation

| Check | Result |
| --- | --- |
| Windows Debug emulator and tests build | Passed |
| Independent golden footer, checksum `0xfffff02b` | Parser and serializer agree with the fixture bytes |
| Format and fixed-image unit tests | Passed, including malformed checksummed metadata, bounds, creation, read-only and host failures, truncation, callbacks and reopen |
| Complete CTest suite | 974 passed, three skipped, four disabled; no failures |
| QEMU 11.1.3 fixed image, created independently | New backend read/write/reopen passed |
| QEMU export after backend writes | Correct final-sector data, zero untouched payload, footer hash unchanged |
| Backend-created 4 MiB fixed image inspected/exported by QEMU | Correct format, exact virtual size, first/last sector data, and all untouched bytes zero |
| clang-format and whitespace checks | Passed |

The eight-sector golden fixture is assembled independently of the production
serializer. Tests also cover sizes above 4 GiB and the capacity limit without
allocating large files. Optional external tests use `DOSBOX_TEST_VHD_INPUT` for a
disposable independently created fixed image and `DOSBOX_TEST_VHD_OUTPUT` for a
new output path. They ran explicitly during interoperability validation and skip
in normal offline CTest runs. The remaining skip and four disabled cases are
existing suite exclusions.

The original validation logs and interoperability images were copied to
`build/new-vhd-m2-evidence-20261106/` when M2 was moved back to the
`Z:\sherm_dev\dosbox-staging` checkout on `sp/vhd-4`. Validation in that
checkout is recorded in `build/new-vhd-m2-move-build.log` and
`build/new-vhd-m2-move-tests.log`. QEMU was
extracted with its required libraries into the private build directory; no
system packages or third-party implementation code were added to the repository.
Fresh independent image creation used:

```shell
qemu-img create -f vpc -o subformat=fixed,force_size=on independent-fixed.vhd 4M
qemu-img info -f vpc --output=json created-fixed.vhd
qemu-img convert -f vpc -O raw created-fixed.vhd created-fixed.raw
```

Linux/macOS application builds, full guest OS boots, and real disk-full failures
were not exercised in M2. There is no power-loss atomicity claim. Detection and
guest-visible geometry translation are deliberately left for M4.

## Adversarial review

Earlier review identified these issues, addressed by the current implementation:

- A failed host write left a sticky stdio error indicator, causing later complete
  reads to report failure. Independent requests now reset stale error/EOF state
  before attempting I/O and assess only their own seek/transfer/flush results.
  The same handling applies when a callback performs a failing nested request.
- Creation could return an image object without checking the resulting layout.
  For example, an append-mode stream ignored the payload seek and produced only
  one byte plus a footer. Creation now reopens and validates its output, returning
  an error rather than publishing an unusable backend.

The stream API requires seekable binary input or non-append binary update mode,
with an accurate access-mode flag. Portable stdio does not expose all opening
flags for preflight inspection. Creation validates the completed output;
sector I/O relies on the stream contract. Failed writes/creation do not promise
rollback of bytes already written. This adds no path, mount, or cartridge changes.

A subsequent review found that the specification's CHS algorithm produces zero
cylinders for disks smaller than 68 sectors. Validation now accepts that specific
small-disk geometry. Three regression tests failed before the fix and pass after
it: footer parsing/serialization at the capacity boundary, independent-fixture
read/write/reopen, and fixed-image creation. Zero cylinders with other geometry
or capacities of 68 sectors and above remain rejected. Windows Debug emulator
and test builds passed, and the complete CTest suite passed with 973 passes,
three skips and four disabled tests. Logs are in
`build/vhd-m2-adversarial-20261107/zero-cylinder-build.log`,
`zero-cylinder-focused.log`, and `zero-cylinder-ctest.log` in that directory.

At the user's request, sector I/O now uses the `RawDiskImage` position/direction
cache instead of querying file size and seeking before every transfer. Per-write
position and extent probes were also removed. Sequential access, direction
changes at the same offset, nested callback I/O, and recovery after host errors
are covered by regression tests. Tests expecting detection of external host-file
changes before writes or detection of an invalid append-mode stream during sector
I/O were replaced; neither behavior is guaranteed by the stream contract.
Windows Debug emulator and test builds passed. Focused tests passed (42 passes,
two optional skips), both optional interoperability tests passed when explicitly
enabled, and the full CTest suite passed (974 passes, three skips, four disabled).
Evidence is in `build/vhd-m2-adversarial-20261107/transfer-cache-build.log`,
`transfer-cache-focused.log`, `transfer-cache-interop.log`, and
`transfer-cache-ctest.log` in that directory.

Review evidence is in `build/new-vhd-m2-evidence-20261106/vhd-m2-review-before-tests.log` (four reproductions),
`build/new-vhd-m2-evidence-20261106/vhd-m2-review-focused.log` (48 focused passes),
`build/new-vhd-m2-evidence-20261106/vhd-m2-review-all-tests.log`, and `build/new-vhd-m2-evidence-20261106/vhd-m2-review-interop/`. Both
optional interoperability tests passed explicitly using a fresh QEMU-produced
image and a fresh backend-created image. Independent QEMU exports confirmed exact
sector contents, virtual capacity, and an unchanged footer after sector writes.

## Proposed commit after approval

`Add VHD footer handling and fixed disk images`: the backend and codec, CMake
registration, independent-fixture and interoperability tests, and this review
note form one independently buildable commit. This milestone does not require
formatting or modifying existing disk/command code. Run
`scripts/tools/compile-commits.sh --test` on the approved commit afterward.

[spec]: https://www.microsoft.com/en-us/download/details.aspx?id=23850
