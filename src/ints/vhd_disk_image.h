// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_VHD_DISK_IMAGE_H
#define DOSBOX_VHD_DISK_IMAGE_H

#include "ints/disk_image.h"

#include <array>
#include <cstdio>
#include <expected>
#include <limits>
#include <memory>

namespace vhd {

constexpr auto SectorSizeBytes      = 512;
constexpr auto FooterSizeBytes      = 512;
constexpr uint32_t FormatVersion    = 0x00010000;
constexpr uint32_t RequiredFeatures = 0x00000002;
constexpr uint32_t TemporaryFeature = 0x00000001;
constexpr uint64_t NoDataOffset     = std::numeric_limits<uint64_t>::max();
constexpr uint64_t SpecificationNoDataOffset = std::numeric_limits<uint32_t>::max();
constexpr uint64_t BytesPerGibibyte = 1024 * 1024 * 1024;
constexpr uint64_t MaxCapacityBytes = 2040 * BytesPerGibibyte;
constexpr auto UuidSizeBytes        = 16;

enum class DiskType : uint32_t { Fixed = 2, Dynamic = 3, Differencing = 4 };

enum class Error {
	InvalidFooterSize,
	InvalidCookie,
	InvalidChecksum,
	UnsupportedVersion,
	UnsupportedFeatures,
	InvalidDiskType,
	InvalidSize,
	InvalidGeometry,
	InvalidDataOffset,
	InvalidUuid,
	InvalidSavedState,
	InvalidReservedData,
	UnsupportedDiskType,
	ReadFailed,
	WriteFailed,
	SeekFailed,
	FileSizeMismatch,
	TargetNotEmpty
};

using FooterBytes = std::array<uint8_t, FooterSizeBytes>;

// VHD format version 1.0, October 2006. UUID and creator fields are opaque
// bytes; never reinterpret them as native structs or host-endian GUIDs.
struct Footer {
	uint32_t features       = RequiredFeatures;
	uint32_t format_version = FormatVersion;
	uint64_t data_offset    = NoDataOffset;
	uint32_t timestamp      = 0;
	std::array<uint8_t, sizeof(uint32_t)> creator_application = {};
	uint32_t creator_version                                  = 0;
	std::array<uint8_t, sizeof(uint32_t)> creator_host_os     = {};
	uint64_t original_size_bytes                              = 0;
	uint64_t current_size_bytes                               = 0;
	DiskImageGeometry geometry                                = {};
	DiskType disk_type                      = DiskType::Fixed;
	std::array<uint8_t, UuidSizeBytes> uuid = {};
	bool saved_state                        = false;
};

std::expected<Footer, Error> ParseFooter(const std::span<const uint8_t> bytes);
std::expected<FooterBytes, Error> SerializeFooter(const Footer& footer);

} // namespace vhd

class VhdDiskImage final : public DiskImage {
public:
	// Both factories take ownership on success and failure. Open never
	// modifies metadata or falls back to raw. Only fixed disks are
	// supported in M2.
	// Supply a seekable binary input stream when read-only, or a non-append
	// binary update stream when writable. The caller specifies its access
	// mode.
	static std::expected<std::unique_ptr<VhdDiskImage>, vhd::Error> Open(
	        FILE* file, const bool read_only);

	// The caller supplies a non-append binary update stream of length zero
	// and validated creation metadata (including identity, timestamp and
	// geometry). Path selection, overwrite policy and cleanup of failed
	// output belong to the caller. Unwritten payload bytes are zero; footer
	// bytes are not sectors.
	static std::expected<std::unique_ptr<VhdDiskImage>, vhd::Error> CreateFixed(
	        FILE* file, const vhd::Footer& footer);

	DiskImageIoResult ReadSector(const int64_t lba, const std::span<uint8_t> data,
	                             const BeforeTransfer& before_transfer = {}) override;
	DiskImageIoResult WriteSector(const int64_t lba,
	                              const std::span<const uint8_t> data,
	                              const BeforeTransfer& before_transfer = {}) override;
	std::optional<int64_t> GetCapacityBytes() const override;
	bool IsReadOnly() const override;
	std::optional<DiskImageGeometry> GetGeometry() const override;

private:
	using File = std::unique_ptr<FILE, decltype(&fclose)>;
	enum class Action { None, Read, Write };

	VhdDiskImage(File file, const vhd::Footer& footer, const bool read_only);
	DiskImageError PrepareTransfer(const int64_t lba,
	                               const size_t sector_size_bytes,
	                               const Action action);

	File file          = {nullptr, fclose};
	vhd::Footer footer = {};
	bool read_only     = false;
	// Open leaves the stream after the footer; position lazily on first I/O.
	int64_t current_position_bytes = -1;
	Action last_action             = Action::None;
};

#endif
