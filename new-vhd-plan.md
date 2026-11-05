# DOSBox Staging — Native VHD Support Implementation Plan

## 1. Goals and scope

Implement native support for the original Microsoft Virtual Hard Disk (`.vhd`) format in DOSBox Staging, using a new C++23 implementation rather than importing or adapting an existing VHD library.

The Microsoft VHD specification will be the authoritative reference. Existing implementations in DOSBox-X, 86Box, QEMU, and VirtualBox may be consulted for interoperability, edge cases, and implementation techniques.

The implementation should:

- Support fixed, dynamic, and differencing VHDs, including reading and writing.
- Integrate with existing disk mounting, booting, and FAT filesystem functionality.
- Preserve compatibility with existing raw disk images.
- Support creation of new VHD images through `MAKEIMG`.
- Follow all applicable DOSBox Staging contribution, formatting, testing, and licensing requirements.
- Remain relatively small, understandable, maintainable, and portable.

Already completed: `imageDisk` has been renamed to `EmulatedDisk`. The agent must preserve that work rather than repeat it.

### Initial exclusions

- VHDX support.
- Legacy 511-byte VHD footers; only 512-byte footers are supported.
- VHD merge, compact, resize, and general-purpose image conversion utilities.
- Asynchronous I/O, multithreaded disk I/O, and elaborate caching.
- Unrelated refactoring of the disk subsystem.
- Importing third-party VHD implementation code.

The existing DOSBox Staging [VHD feature request #3307](https://github.com/dosbox-staging/dosbox-staging/issues/3307?utm_source=chatgpt.com) includes additional utilities such as conversion and merging. Those can be considered separate follow-up work rather than prerequisites for native VHD support.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://github.com\&sz=32)

GitHub



## 2. Proposed architecture

Use a small storage abstraction that separates disk-image formats from the BIOS-facing disk object.

Proposed ownership boundary; not a requirement to introduce additional inheritance layers.

`EmulatedDisk` remains responsible for the interface expected by existing emulator code, including CHS translation and BIOS-visible geometry. `DiskImage` provides a narrow abstraction for backing storage, with `RawDiskImage` retaining existing raw-image functionality and `VhdDiskImage` implementing the new format.

The abstraction should expose only operations the existing callers need: logical sector reads/writes, virtual capacity, access mode, and relevant image geometry. Avoid introducing a general-purpose block device framework.

The first milestone must verify this design against the user's current branch before implementation.

## 3. Development rules

The agent must read and follow the complete [DOSBox Staging CONTRIBUTING.md](https://github.com/dosbox-staging/dosbox-staging/blob/main/docs/CONTRIBUTING.md?utm_source=chatgpt.com) before making changes.

Particularly important requirements are:

- C++23: Use modern standard-library facilities, `std::filesystem`, RAII, const-correctness, and clear ownership.
- Keep it simple: Avoid excessive abstraction, complex inheritance, premature optimization, unnecessary templates, and clever code.
- Follow project style: Use the repository's clang-format configuration, established naming conventions, sorted includes, and `CHECK_NARROWING()` where required.
- Error handling: Avoid exceptions except where permitted for RAII construction failures. Handle ordinary disk and filesystem errors explicitly. Do not introduce iostreams.
- Licensing: New code must be compatible with the project's GPL-2.0 requirements. Do not copy code from reference implementations.
- Commits: Keep changes focused, separate substantial formatting changes, and ensure every commit builds independently.
- AI contribution policy: All agent-generated changes must be reviewed, understood, and justifiable by the human contributor.&#x20;

  [image](https://www.google.com/s2/favicons?domain=https://github.com\&sz=32)

  GitHub



### Review and commit policy

Every milestone requires your review and explicit approval before any commits are created.

The agent should implement and test the milestone in the working tree, then present the changes, test results, known limitations, and a proposed sequence of small, individually buildable commits.

After approval, the agent may make only the approved commits. No automatic amendments or unrelated follow-up changes.

## 4. Implementation milestones

### M0

Architecture analysis and test planning

- Inspect the current branch, including the completed `EmulatedDisk` rename.
- Identify every disk constructor, sector I/O caller, mount path, geometry dependency, and ownership assumption.
- Study the VHD specification and record relevant decisions and compatibility risks.
- Design the minimum `DiskImage` interface.
- Plan automated test fixtures for all three VHD variants.

Deliverable: concise architecture and test plan, with no functional changes.

### M1

Introduce disk-image abstraction

- Add `DiskImage` and `RawDiskImage`.
- Update `EmulatedDisk` to delegate logical sector operations to its backing image.
- Preserve CHS translation, BIOS status codes, disk I/O delays, and image lifecycle behavior.
- Keep raw-image behavior unchanged and add regression tests.

Exit criterion: existing raw images mount, read, write, and boot exactly as before.

### M2

VHD format handling and fixed images

- Implement original VHD footer parsing, serialization, checksum verification, and metadata validation.
- Implement big-endian field handling explicitly.
- Implement fixed-image sector reads and writes.
- Obtain logical capacity and geometry from VHD metadata, not host file length.
- Add fixed VHD creation primitives for later use by `MAKEIMG`.

Exit criterion: fixed VHD images pass independent read/write and reopen tests.

### M3

Dynamic VHD support

- Implement dynamic headers, block allocation tables (BAT), sector bitmaps, and block allocation.
- Return zeroes for unallocated sectors in standalone dynamic images.
- Implement writes that allocate blocks and update the relevant metadata.
- Preserve the required footer layout as images grow.
- Test sparse allocation, data persistence, and writes across block boundaries.

Exit criterion: fixed and dynamic images work independently, including reopen and data-integrity tests.

### M4

DOSBox Staging integration

- Add content-based VHD detection and format selection to existing image-opening paths.
- Integrate with `IMGMOUNT` for BIOS-level and FAT filesystem mounts.
- Ensure mounted VHDs can be used by the existing boot mechanism.
- Preserve read-only fallback and ensure invalid VHDs produce meaningful errors.
- Prevent dynamic images from being mistaken for small disks because their physical files are sparse.

Exit criterion: existing fixed and dynamic VHDs can be mounted and used in DOSBox Staging.

### M5

Differencing VHD support

- Implement parent locator parsing and parent resolution using `std::filesystem`.
- Validate parent identity, compatible virtual disk size, and chain integrity.
- Resolve unallocated sectors through the parent chain.
- Implement sector-level copy-on-write in the child.
- Handle relative paths, missing parents, renamed parents, and cyclic chains.

Exit criterion: existing differencing images can be read and modified without changing parent image data.

### M6

MAKEIMG integration

- Introduce the provisional `-container raw|vhd` option.
- Keep raw as the default container and make dynamic the default VHD variant.
- Support creation of fixed VHDs through a variant selection option.
- Reuse the existing partitioning and formatting logic through the necessary sector-writing interface.
- Preserve the distinct meaning of existing `-noformat`, `-t`, and geometry options.

Exit criterion: MAKEIMG-generated VHDs mount correctly in DOSBox Staging and are readable by independent VHD tools.

### M7

Interoperability, hardening, and documentation

- Test against independently created fixed, dynamic, and differencing VHDs.
- Exercise malformed metadata, truncated files, read-only access, missing parent files, and disk-full failures.
- Verify supported builds and existing raw-image regression tests.
- Document commands, supported variants, limitations, and error behavior.
- Prepare final review and independently buildable commit sequence.

Exit criterion: all acceptance tests pass, with outstanding limitations explicitly documented.

## 5. Important implementation decisions

### VHD format details

The following requirements should be established early and tested explicitly.

| Area                             | Requirement                                                          |
| -------------------------------- | -------------------------------------------------------------------- |
| Disk types                       | Fixed, dynamic, differencing                                         |
| Sector size                      | 512 bytes                                                            |
| Format fields                    | Explicit big-endian decoding/encoding                                |
| Footer                           | Signature, version, type, sizes, checksum, UUID                      |
| Dynamic metadata                 | Header, BAT, allocation blocks, bitmaps                              |
| Unallocated dynamic sectors      | Read as zero                                                         |
| Unallocated differencing sectors | Read from parent                                                     |
| Parent images                    | Always opened read-only through a child                              |
| Parent identity                  | Validate UUID and geometry/capacity                                  |
| Geometry                         | Preserve VHD-reported geometry while respecting existing BIOS limits |
| Invalid metadata                 | Reject safely, without silently modifying files                      |

The VHD format's 2006 specification defines the basic structures, and its parent locators support both relative and absolute path representations.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://www.microsoft.com\&sz=32)

Microsoft+1



For differencing images, a timestamp mismatch should be diagnosed rather than automatically treated as proof that the parent data is incompatible. Parent UUID validation must remain strict. This policy needs dedicated interoperability tests.

### Mounting and detecting images

Use format signatures and structural validation, not simply the `.vhd` extension.

For example, renaming a valid `.vhd` to `.img` should not prevent it from being recognized. Conversely, a malformed `.vhd` must not accidentally fall through to the raw-image handler and become writable.

There are existing integration points to address:

- `src/ints/bios_disk.cpp` and `bios_disk.h`: disk-sector I/O and geometry.
- `src/dos/drive_fat.cpp`: FAT drive ownership and construction.
- `src/dos/programs/mount.cpp`: image mounting.
- `src/dos/programs/boot.cpp`: boot handling.
- `src/dos/programs/makeimg.cpp`: image creation and formatting.

These paths are based on the public repository. The agent must inspect the actual working branch before modifying them. The current upstream code directly constructs the raw-image class in multiple locations and uses host file size during mounting, so the abstraction work is important.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://github.com\&sz=32)

GitHub+4



### MAKEIMG

The proposed user-facing syntax is:

```
MAKEIMG -t hd -size 512 -container vhd disk.vhd
```

This creates a 512 MiB dynamic VHD, partitioned and formatted according to the existing `MAKEIMG` defaults.

The `-container` name remains provisional until implementation review. It intentionally avoids confusion with `-noformat`. Fixed VHD selection can use a separate `-variant` option, subject to review.

The agent should not generate a full-sized temporary raw image and subsequently convert it to dynamic VHD. Instead, it should make the necessary small changes to allow formatting to write directly through the new sector backend.

## 6. Test strategy

Tests should be developed incrementally rather than left until M7.

Core acceptance tests

Format correctness

0/4

Fixed VHD read/write/reopen

Dynamic sparse reads and allocations

Differencing parent fallback and child overrides

Footer and header checksum validation

Robustness

0/4

Out-of-range and truncated-image access

Corrupt BAT entries and metadata offsets

Missing, invalid, or cyclic parent chains

Read-only and failed-write behavior

Integration

0/4

Raw-image regression tests

IMGMOUNT with FAT and BIOS disk modes

DOS/Windows 9x guest boot and file persistence

MAKEIMG-created images recognized by external tools

Interoperability

0/4

External fixed and dynamic images

External differencing parent chains

Non-default valid VHD block sizes

Geometry and virtual-size reporting

Use small deterministic fixtures, generated independently where possible. `qemu-img` provides useful fixed/dynamic VHD interoperability coverage; VirtualBox, DOSBox-X, or 86Box's MiniVHD implementation can supply additional reference images for differencing tests.

Crucially, do not rely solely on images created by the new implementation. Reader and writer bugs could otherwise cancel each other out.

After approval of commits, use the repository's `scripts/tools/compile-commits.sh` with testing enabled to check that each commit builds and passes applicable tests.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://github.com\&sz=32)

GitHub



## 7. Reference material

The agent should retain links and document any relevant compatibility decisions made from these sources.

| Reference                                                                                                                | Purpose                                               |
| ------------------------------------------------------------------------------------------------------------------------ | ----------------------------------------------------- |
| [Microsoft VHD Specification](https://www.microsoft.com/en-us/download/details.aspx?id=23850\&utm_source=chatgpt.com)    | Authoritative format definition                       |
| [DOSBox-X](https://github.com/joncampbell123/dosbox-x?utm_source=chatgpt.com)                                            | DOSBox-family integration and VHD behavior            |
| [86Box MiniVHD](https://github.com/86Box/86Box/tree/master/src/disk/minivhd?utm_source=chatgpt.com)                      | Fixed, dynamic, and differencing behavior             |
| [QEMU vpc.c](https://github.com/qemu/qemu/blob/master/block/vpc.c?utm_source=chatgpt.com)                                | Fixed/dynamic format handling                         |
| [VirtualBox VHD.cpp](https://github.com/VirtualBox/virtualbox/blob/main/src/VBox/Storage/VHD.cpp?utm_source=chatgpt.com) | Additional implementation and compatibility reference |

VirtualBox's VHD implementation is GPL-3.0-only, reinforcing the importance of consulting it as reference material rather than copying it into DOSBox Staging.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://github.com\&sz=32)

GitHub



## 8. Instructions for the implementing agent

The following should govern execution of every milestone:

1. Read `docs/CONTRIBUTING.md` and inspect the current branch before modifying code.
2. Implement only the current milestone. Never undo the completed `EmulatedDisk` rename.
3. Write original C++23 code based primarily on the specification. Do not import or translate third-party VHD implementation code.
4. Underengineer: prefer the simplest correct implementation, avoid speculative abstractions, and limit unrelated changes.
5. Keep the project buildable and testable throughout development. Every proposed commit must be independently buildable.
6. Add focused regression and format tests alongside implementation changes.
7. Do not commit until I explicitly approve the milestone and proposed commit breakdown.
8. Present the changes, test evidence, unresolved issues, and proposed commits for review before proceeding.

Recommended approach: Proceed with M0 first, then M1–M4 to establish a working fixed/dynamic implementation. Differencing support and image creation can follow without forcing their complexity into the initial disk abstraction.

This provides useful review boundaries while avoiding an oversized single implementation effort.&#x20;