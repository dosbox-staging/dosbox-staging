# Native VHD: M0 architecture and test plan

## Scope and baseline

M0 is analysis only; this document introduces no functional changes. It implements
the M0 deliverable in [the implementation plan](../new-vhd-plan.md).

Inspected branch: `sp/vhd-4`, HEAD `b2f081dbd` (`Rename imageDisk to EmulatedDisk`).
The rename is complete in declarations, construction sites, and tests. Remaining
`imageDisk` names are the shared registry `imageDiskList` and historical comments,
not an old class requiring another rename. Preserve this commit.

Read the complete [contribution guide](CONTRIBUTING.md). Subsequent code must use
C++23, project naming/formatting, narrowing checks, explicit ordinary error
handling, and RAII. Write original code; do not import a VHD library. The human
contributor must review and understand generated changes. No commits are
authorized by M0; each milestone and its commit breakdown require approval.

## Current disk paths

These are all three production construction sites and all direct sector-call
sites found by searching `src/` and `tests/`. Line numbers refer to the baseline.

| Path | Behavior and dependency |
| --- | --- |
| `src/ints/bios_disk.h:32`, `bios_disk.cpp:167–317` | `EmulatedDisk` owns a `FILE*`, closes it in its destructor, caches file position and last read/write action, translates CHS, supplies geometry and BIOS status, and delays I/O when a guest OS is booted. |
| `src/dos/drive_fat.cpp:770–877` | Constructor opens with read-only fallback, measures physical KiB, classifies HDD if larger than 2880 KiB, constructs the disk at line 809, applies user geometry, reads MBR/partition boot sector, and derives floppy BPB defaults. FAT accepts only 512-byte sectors. |
| `src/dos/programs/mount.cpp:235–307` | `MountImageFat` first opens the file separately, reads physical sector zero and host sector count, requires an MBR signature and an exact multiple of 16 heads × 63 sectors, and derives cylinders. This occurs before `fatDrive` construction. |
| `src/dos/programs/mount.cpp:481–540` | `MountImageRaw` implements BIOS-only `-fs none` mounts. Opens with read-only fallback, measures KiB, uses drive number to choose floppy/HDD, requires explicit HDD geometry, constructs at line 522, and updates DPT. “Raw” here names a mount mode, not a future container restriction. |
| `src/dos/programs/boot.cpp:28–127, 242–276` | Opens through a mounted local drive or host path, falls back to read-only, uses `ftell` for sizes, constructs floppy disks into `diskSwap` at line 249, then reads the selected BIOS disk's boot sector. HDD boot uses an already mounted disk (`BOOT C:`/`D:`). |
| `src/ints/bios_disk.cpp:465,497,527` | INT 13h reads, writes, and read-long use CHS methods. Geometry/status reporting and DPT consume the same disk object. Preserve existing cross-track translation behavior. |
| `src/dos/drive_fat.cpp:556–588,815,850,877` | FAT read/write helpers choose absolute or BPB-derived CHS addressing. Constructor also reads metadata directly through sector methods. All FAT file/directory I/O funnels through these helpers. |
| `src/hardware/ide.cpp:2990,3067,3125,3204,3267` | ATA write, read, verify, read-multiple, and write-multiple call absolute-sector methods. These are additional consumers beyond those listed in the original plan. |
| `tests/mount_tests.cpp:2208,2277` | Existing tests read a boot sector through CHS and verify a read-only absolute write fails. |

### Geometry and ownership

- `EmulatedDisk::Set_Geometry` changes heads, cylinders, sectors, sector size,
  and activation. Floppy construction selects geometry from the BIOS table
  (including the existing extra-1-KiB tolerance) and increments BIOS equipment.
  HDD construction starts inactive until geometry is set.
- BIOS DPT and INT 13h geometry/size reporting use CHS; CMOS reads public geometry
  fields and floppy type (`src/hardware/cmos.cpp:183–247`). FAT's geometry consumer
  also includes `AllocationInfo` (`drive_fat.cpp:1035`). IDE's
  `update_from_biosdisk` (`ide.cpp:2164`) translates heads down to its ATA limit;
  its INT 13h coordination also uses the disk's sectors-per-track.
- `fatDrive::loadedDisk`, `imageDiskList`, and `diskSwap` hold
  `shared_ptr<EmulatedDisk>`. A FAT drive and BIOS slot can share a disk; one boot
  floppy can occupy both A and B. Keep that sharing. IDE looks up the BIOS slot
  and holds a temporary shared reference rather than owning a separate image.
- `DriveManager::CycleDisks` (`src/dos/drives.cpp:246`) replaces the BIOS reference
  with the selected FAT drive's disk and refreshes DPT. `UnmountHelper`
  (`mount_common.cpp:18–49`) clears DOS/BIOS references. BIOS setup clears both
  disk arrays. Closing the backing file follows the last shared reference.
- No external code accesses the public `diskimg` member. However, `BOOT` retains
  borrowed aliases `usefile_1/2` to the constructor input for PCjr cartridge byte
  reads (`boot.cpp:285–452`). Some error paths even close those aliases. M1 must
  preserve cartridge handling without adding another owner or stale cached
  position. Prefer separating cartridge streams before ownership transfer in a
  focused change if needed; do not expose a general backend file-handle getter.
- `MAKEIMG` has no `EmulatedDisk` constructor. Its independent `DiskGeometry`
  type and `ImageCreationContext::fs` feed host-file seeks/writes:
  `open_and_expand_file`, `write_mbr`, `write_boot_sector`, `write_fats`, and
  `write_root_dir` (`makeimg.cpp:811–1356`). M6 must replace their implicit file
  cursor with explicit sector writes, including FAT32 backup/FSInfo and root
  directory positioning. Do not create and convert a temporary full raw image.
- ISO/CUE/CD-ROM images use a separate subsystem and are outside this work.

### Raw behavior to characterize before M1

The current absolute read returns success after any `fread`, including a short
read or EOF; unread buffer bytes remain untouched. A write returns success for
any positive byte count, including a short write, and `0x05` for zero bytes. Seek
failure returns `0xff`. There is no capacity bound check; writes can extend files.
Alternating reads/writes forces a seek even at a matching cached position.
Delayed stdio failures may appear only on flush/close.

These are existing behaviors, not recommended VHD semantics. M1 must preserve
them and the timing placement (after a successful seek, before transfer).
Strict VHD full-sector and capacity checks must not silently change raw behavior.
Any raw error-handling correction needs separate review and tests.

## Minimum storage boundary

Use one small abstract `DiskImage` with concrete `RawDiskImage` and, starting in
M2, `VhdDiskImage`. Suggested files are `src/ints/disk_image.h/.cpp` and later
`vhd_disk_image.h/.cpp`; register them in `src/ints/CMakeLists.txt`.

`EmulatedDisk` retains its public sector methods, CHS translation, geometry,
activation/floppy classification, BIOS status mapping, and delay policy. It owns
one `unique_ptr<DiskImage>`. Only the outer disk object remains shared.

Proposed interface contract (names/types can be refined during M1):

| Operation | Contract |
| --- | --- |
| `ReadSector(int64_t lba, std::span<uint8_t> data)` | Transfer one logical sector; explicit result reports transfer count and seek/read failure. |
| `WriteSector(int64_t lba, std::span<const uint8_t> data)` | Transfer one sector; explicit result reports count and seek/write/protection failure. |
| `GetCapacityBytes() const` | Logical byte capacity, independent of CHS and container length. Raw may refresh file length on query so extension is reflected. |
| `IsReadOnly() const` | Effective access mode supplied by the opener; never infer mode from whether a test write succeeds. |
| `GetGeometry() const` | Optional native CHS metadata. Raw returns no metadata; VHD returns footer geometry. Use a new small CHS value type; the existing BIOS `DiskGeometry` is a floppy-table entry. |
| Virtual destructor | Own and close the underlying stream once. No virtual CHS, mount, BIOS, or parent-resolution APIs. |

For raw images, the span length supplies the existing configurable sector size;
the byte offset remains `lba * data.size()`. For VHD it must be exactly 512.
Validate offsets with checked 64-bit arithmetic. This avoids a second mutable
sector-size property when `Set_Geometry` is called. Do not add multi-sector I/O,
async operations, caches, a general device hierarchy, or UUID/parent APIs to
`DiskImage`. UUID and parent details belong inside `VhdDiskImage`.

Use a small result containing bytes transferred and an error enum, with ordinary
errors returned explicitly. `EmulatedDisk` can preserve raw partial-transfer
status mapping while VHD reports incomplete transfers as errors. Keep delay
between seek and transfer using a narrow pre-transfer callback if preserving the
current placement requires it; do not put guest OS/timing dependencies in storage.
M1 should settle this small mechanism against characterization tests.

`RawDiskImage` takes exclusive RAII ownership of the existing opened stream and
its position/action state. M1 can keep the legacy disk constructor as an adapter,
adding an explicit read-only argument at the three call sites. `BOOT` needs to
propagate its actual fallback mode. Backend initialization failures must leave
the caller with an explicit error and no published half-initialized disk.

M4 adds a common opener returning an owned backend or a diagnostic (for example
`std::expected`). It must run before host-length geometry/classification logic
in both mount modes and FAT construction, and be used for boot disk opening.
Avoid probing and reopening with different rules. Preserve each command's path
resolution and read-only fallback. Parents are opened strictly read-only.

## VHD decisions and compatibility risks

Authoritative reference: Microsoft's [VHD specification download][spec], the
October 11, 2006 version 1.0 document (download filename dated October 18).
Downloaded and inspected on 2026-11-05; SHA-256:
`f2aca9d584b41a2b83ec12190236befa33097b97a7296b1fccff6138438a062d`.
Sections used: footer, dynamic header, BAT/data blocks, dynamic/differencing I/O,
parent identification/modification, and CHS appendix.

| Area | Decision / required coverage |
| --- | --- |
| Encoding | Decode/encode byte arrays explicitly; fields are big-endian unless specified otherwise. No packed native struct overlays. Sector size is 512; disk types are 2/3/4. Validate `conectix`, version, type, sizes, checksum, and metadata bounds before use. |
| Capacity and CHS | Footer current size supplies backend capacity; original size is informational. Preserve native CHS separately: its rounded product can be smaller than current size. Never derive VHD capacity or HDD classification from host length. |
| Guest limits | Native VHD geometry can exceed INT 13h cylinder/sector limits. M4 must explicitly validate or translate guest geometry, preserving existing IDE translation. Do not truncate logical capacity to CHS or expose unrepresentable geometry by narrowing. Test DOS and Windows 9x before claiming support. |
| Footer copies | Fixed data starts at byte zero and excludes its trailing footer. Dynamic/differencing have a leading footer copy and trailing footer. Validate copies independently; a valid leading copy may recover an invalid tail without rewriting on open. Reject conflicting valid identity/type/capacity metadata. |
| Legacy footer | Support only 512-byte footers for reading and writing. Legacy 511-byte footers are explicitly unsupported; do not recover or convert them on open. |
| Sentinel ambiguity | The specification describes `0xFFFFFFFF` in 64-bit data-offset fields. QEMU documents Microsoft tools expecting all 64 bits set. Emit all ones; test both spellings as unused sentinels rather than treating them as offsets. |
| Dynamic layout | Validate the 1024-byte `cxsparse` header/checksum, aligned offsets, BAT entry count covering capacity (including a partial final block), and power-of-two sectors per block. Default creation block size is 2 MiB; accept other valid sizes. BAT entries are big-endian 32-bit sector offsets, with `0xffffffff` unallocated. |
| Bitmaps | One bit per sector, rounded up to a 512-byte boundary, most-significant bit first. Unallocated blocks and unset sector bits read zero in dynamic disks; in differencing disks they fall through to the parent. Test unset bits even when payload bytes are nonzero. |
| Bounds | Check overflow, allocation limits, file extent, and metadata/block overlaps before allocation or seeking. A valid sparse hole differs from truncated allocated data. Reject corrupt allocated extents rather than returning zero. Legacy split `.v01` chains are unsupported and must fail safely. |
| Allocation and failures | Initialize bitmap/payload, preserve a valid trailing footer as the file grows, then publish BAT/bitmap references only to complete data. Test failures at each metadata/data update, flush, and reopen. Explicitly propagate failures; no crash-atomic or power-loss durability claim is made. |
| Detection | Probe supported footer candidates at EOF−512 and the leading copy, plus relevant header evidence. Do not parse EOF−511 as a supported footer. Recognized invalid or unsupported VHD must not fall back to writable raw. A `.vhd` suffix is an error guard when content is invalid, never sufficient to accept it. An arbitrarily damaged renamed file with no surviving signatures cannot reliably be distinguished from raw. |
| Parent paths | M5 initially supports Windows Unicode relative/absolute locators (`W2ru`/`W2ku`); resolve relative to the child directory, not process CWD. Decode locator encodings explicitly, normalize Windows separators for portable relative paths, bound lengths/offsets, and diagnose unsupported Mac/obsolete locator types. Confirm UTF-16 byte order with independent fixtures. No directory-wide search or automatic relinking of renamed parents. |
| Parent integrity | Strict UUID, capacity, and compatible geometry validation; ancestor path/identity cycle detection and a bounded chain depth. Parents always read-only; sector writes affect only the child. Timestamp mismatch is diagnosed, as requested in the plan, although the specification recommends checking both identity and modification time. This policy cannot prove unchanged parent data. |

[QEMU's VPC driver][qemu] was consulted only for interoperability: its creator
handling distinguishes CHS-based Virtual PC/QEMU images from current-size-based
Hyper-V images, and documents the 64-bit sentinel discrepancy. Independent tests
must select/report the intended QEMU size-calculation mode. No reference code was
copied. DOSBox-X, MiniVHD, and VirtualBox remain optional interoperability sources;
no behavioral claims here depend on their implementations.

## Incremental test plan

Use the existing GTest/CTest setup in `tests/CMakeLists.txt`. Add storage tests in
`tests/disk_image_tests.cpp` and later `tests/vhd_disk_image_tests.cpp`; extend
`MountDiskImageTest` for integration. Reuse its temporary-file and FAT fixture
patterns, but keep VHD byte construction independent of production serializers.

Fixtures use deterministic UUIDs, timestamps, and sector patterns derived from
LBA. A small 4 MiB virtual disk with two 2 MiB blocks plus a 512-byte tail exercises
partial final blocks without large artifacts. Keep boot/FAT fixtures separate
(the existing 20 MiB HDD layout is suitable). Generate corrupt variants by
patching known byte offsets, recalculating unrelated checksums where necessary
so each test reaches its intended validator.

| Milestone | Fixtures and assertions |
| --- | --- |
| M1 | Raw floppy/HDD: sequential/random and alternating I/O, CHS/absolute equivalence, track crossing, configured sector sizes, short reads with sentinel buffer tails, EOF, extension writes, read-only writes, seek failure, and close/reopen persistence. Characterize partial-write/status behavior using a focused deterministic failure seam if ordinary files cannot reproduce it. Verify delay count/placement for guest vs DOS mode, shared ownership, swaps/unmount and final-close behavior, and PCjr cartridge regressions. |
| M2 | Independently assembled fixed footer with patterned first/last sectors; write, close, reopen, verify no footer exposure/modification. Check valid 512-byte footers, rejection of legacy 511-byte footer images, endian fields, checksum, invalid versions/types/sizes, CHS/current-size mismatch, truncation, last valid LBA and first invalid LBA, read-only and incomplete I/O. Writer output is inspected independently, not solely reopened by the new reader. |
| M3 | Empty dynamic disk; out-of-order BAT allocation; present blocks with mixed bitmap bits; writes at sector, bitmap-byte, and block boundaries; final partial block; non-default 512 KiB and 4 MiB blocks. Assert zero reads do not grow the file, neighbors stay zero, repeated writes do not reallocate, BAT/bitmap/footer bytes are correct after reopen. Inject allocation/flush failures and corrupt overlapping/out-of-file BAT entries. |
| M4 | Fixed/dynamic under `.vhd` and renamed `.img`; invalid `.vhd`, unsupported type and damaged redundant footer combinations. FAT and BIOS-only MOUNT/IMGMOUNT, explicit/default geometry, sparse physical size below floppy threshold, read-only fallback, multiple-image swaps, CMOS/DPT/IDE geometry, guest read/write/verify/multiple operations and reboot persistence. Existing bootability tests only inspect signatures; they do not execute a guest boot. |
| M5 | Independent fixed or dynamic parent + differencing child + grandchild; unallocated and mixed-bit parent fallback, explicit zero child override, partial-block writes, and reopen. Hash every parent before/after writes. Test relative Unicode paths, moved pairs, absolute paths, renamed/missing parent, wrong UUID/capacity/geometry, timestamp warning, corrupt locators, cycles/aliases, chain depth, and read-only children. |
| M6 | MAKEIMG raw default unchanged; fixed/dynamic VHD, formatted and `-noformat`, geometry/type option combinations. Verify partition table, BPB, FAT copies, root and applicable FAT32 FSInfo/backup sectors through an independent reader, then mount, write files and reopen. Check failures and no temporary full-sized raw image. |
| M7 | Repeat independent-tool and real guest scenarios on supported Windows/Linux/macOS builds; raw regression suite and all format tests. Record tools, versions, commands, fixture hashes, virtual size, CHS, and any intentionally unsupported cases. |

### Independent fixtures and execution

For M2/M3, generate fixed/dynamic fixtures with `qemu-img` (`-f vpc`, fixed or
dynamic `subformat`), export logical data to raw and compare expected sector
patterns. QEMU does not supply differencing coverage for this plan. For M5,
use a pinned independent producer such as Hyper-V `New-VHD -Differencing`, with
a cleanly detached parent; additionally test a portable byte-built child so CI
does not require Hyper-V. Record provenance and redistribution permission before
checking in external binary fixtures. Do not commit guest OS images.

The normal suite must run offline with small deterministic fixtures. External
tools and guest boots are separate reproducible interoperability checks, with
missing tools reported as unavailable, never counted as passes. Reader and writer
round trips alone are insufficient. Every accepted format variant needs at least
one independently produced image and independently inspected writer output.

Use `cmake --build --preset debug-windows`, then
`ctest --preset debug-windows -R 'DiskImage|VhdDiskImage|MountDiskImageTest'`
(with the appropriate platform preset). Run the complete suite before milestone
approval. After approved commits, run `scripts/tools/compile-commits.sh` with
`--test` to establish that every commit builds and passes applicable tests.

## M0 review and proposed commits

Validation performed for M0: source inventory and call-site searches; inspection
of existing mount tests, CMake test registration and contribution/testing guides;
official specification download/hash and format review; document link and
whitespace checks. No code/build configuration changed, so no runtime tests were
run and no VHD acceptance tests are claimed to pass. The configured Windows test
build exists; its freshness is not established by M0. `qemu-img` and `mdl` were
not found on the current PowerShell PATH.

Proposed M0 commit after explicit approval: `docs: Record native VHD architecture
and test plan` (this document only). The user-provided `new-vhd-plan.md` is
currently untracked; include it only if explicitly approved for that commit.
Existing untracked `subprojects/` contents are unrelated and remain untouched.

Proposed M1 review units, each independently buildable: (1) raw behavior
characterization tests; (2) storage interface/raw backend, EmulatedDisk delegation
and constructor/access-mode wiring together with lifecycle/sector tests. Keep any
substantial style-only work separate. This is planning, not authorization to
implement M1 or create commits.

[spec]: https://www.microsoft.com/en-us/download/details.aspx?id=23850
[qemu]: https://github.com/qemu/qemu/blob/master/block/vpc.c
