// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ints/vhd_disk_image.h"

#include <algorithm>
#include <concepts>
#include <utility>

#include "misc/cross.h"
#include "misc/support.h"
#include "utils/checks.h"

CHECK_NARROWING();

namespace {

constexpr int64_t UnknownPosition = -1;

// Absolute byte offsets in the 512-byte version 1.0 footer.
constexpr auto FeaturesOffset           = 8;
constexpr auto VersionOffset            = 12;
constexpr auto DataOffsetOffset         = 16;
constexpr auto TimestampOffset          = 24;
constexpr auto CreatorApplicationOffset = 28;
constexpr auto CreatorVersionOffset     = 32;
constexpr auto CreatorHostOsOffset      = 36;
constexpr auto OriginalSizeOffset       = 40;
constexpr auto CurrentSizeOffset        = 48;
constexpr auto CylindersOffset          = 56;
constexpr auto HeadsOffset              = 58;
constexpr auto SectorsPerTrackOffset    = 59;
constexpr auto DiskTypeOffset           = 60;
constexpr auto ChecksumOffset           = 64;
constexpr auto UuidOffset               = 68;
constexpr auto SavedStateOffset         = 84;
constexpr auto ReservedOffset           = 85;
constexpr auto MaxCylinders             = 65535;
constexpr auto MaxHeads                 = 16;
constexpr auto MaxSectorsPerTrack       = 255;
constexpr auto SmallDiskHeads           = 4;
constexpr auto SmallDiskSectorsPerTrack = 17;
constexpr auto BitsPerByte              = 8;
constexpr uint64_t ByteMask             = 0xff;
constexpr auto ByteSize                 = sizeof(uint8_t);
constexpr std::array<uint8_t, FeaturesOffset> Cookie =
        {'c', 'o', 'n', 'e', 'c', 't', 'i', 'x'};

template <std::unsigned_integral T>
T read_be(const std::span<const uint8_t> bytes, const size_t offset)
{
	static_assert(!std::same_as<T, bool>);
	T value = 0;
	for (size_t index = 0; index < sizeof(T); ++index) {
		value = static_cast<T>((value << BitsPerByte) |
		                       bytes[offset + index]);
	}
	return value;
}

template <std::unsigned_integral T>
void write_be(vhd::FooterBytes& bytes, const size_t offset, T value)
{
	static_assert(!std::same_as<T, bool>);
	for (size_t index = 0; index < sizeof(T); ++index) {
		bytes[offset + sizeof(T) - index - 1] = static_cast<uint8_t>(
		        value & ByteMask);
		value = static_cast<T>(value >> BitsPerByte);
	}
}

uint32_t footer_checksum(const std::span<const uint8_t> bytes)
{
	uint32_t sum = 0;
	for (size_t index = 0; index < bytes.size(); ++index) {
		if (index < ChecksumOffset ||
		    index >= ChecksumOffset + sizeof(uint32_t)) {
			sum += bytes[index];
		}
	}
	return ~sum;
}

std::optional<vhd::Error> validate_footer(const vhd::Footer& footer)
{
	if (footer.format_version != vhd::FormatVersion) {
		return vhd::Error::UnsupportedVersion;
	}
	constexpr auto SupportedFeatures = vhd::RequiredFeatures |
	                                   vhd::TemporaryFeature;
	if ((footer.features & vhd::RequiredFeatures) == 0 ||
	    (footer.features & ~SupportedFeatures) != 0) {
		return vhd::Error::UnsupportedFeatures;
	}
	if (footer.disk_type != vhd::DiskType::Fixed &&
	    footer.disk_type != vhd::DiskType::Dynamic &&
	    footer.disk_type != vhd::DiskType::Differencing) {
		return vhd::Error::InvalidDiskType;
	}
	const auto valid_size = [](const uint64_t size_bytes) {
		return size_bytes > 0 && size_bytes <= vhd::MaxCapacityBytes &&
		       size_bytes % vhd::SectorSizeBytes == 0;
	};
	if (!valid_size(footer.current_size_bytes) ||
	    !valid_size(footer.original_size_bytes)) {
		return vhd::Error::InvalidSize;
	}
	const auto& geometry = footer.geometry;
	// The specification's CHS algorithm rounds capacities below one
	// 4-head, 17-sector cylinder down to zero cylinders. Logical capacity
	// still comes from current_size, so these small disks remain usable.
	const auto small_disk_geometry =
	        geometry.heads == SmallDiskHeads &&
	        geometry.sectors_per_track == SmallDiskSectorsPerTrack &&
	        footer.current_size_bytes / vhd::SectorSizeBytes <
	                SmallDiskHeads * SmallDiskSectorsPerTrack;
	const auto min_cylinders = small_disk_geometry ? 0 : 1;
	if (geometry.cylinders < min_cylinders ||
	    geometry.cylinders > MaxCylinders || geometry.heads <= 0 ||
	    geometry.heads > MaxHeads || geometry.sectors_per_track <= 0 ||
	    geometry.sectors_per_track > MaxSectorsPerTrack) {
		return vhd::Error::InvalidGeometry;
	}
	const auto chs_sectors = int64_t{geometry.cylinders} * geometry.heads *
	                         geometry.sectors_per_track;
	// Some producers use saturated CHS to signal that current_size, rather
	// than the CHS product, determines capacity (for example QEMU force_size).
	const auto saturated_chs = geometry.cylinders == MaxCylinders &&
	                           geometry.heads == MaxHeads &&
	                           geometry.sectors_per_track == MaxSectorsPerTrack;
	if (!saturated_chs &&
	    static_cast<uint64_t>(chs_sectors) >
	            footer.current_size_bytes / vhd::SectorSizeBytes) {
		return vhd::Error::InvalidGeometry;
	}
	if (footer.disk_type == vhd::DiskType::Fixed) {
		if (footer.data_offset != vhd::NoDataOffset &&
		    footer.data_offset != vhd::SpecificationNoDataOffset) {
			return vhd::Error::InvalidDataOffset;
		}
	} else if (footer.data_offset < vhd::FooterSizeBytes ||
	           footer.data_offset > vhd::MaxCapacityBytes ||
	           footer.data_offset % vhd::SectorSizeBytes != 0) {
		return vhd::Error::InvalidDataOffset;
	}
	if (std::ranges::all_of(footer.uuid,
	                        [](const auto byte) { return byte == 0; })) {
		return vhd::Error::InvalidUuid;
	}
	return {};
}

} // namespace

std::expected<vhd::Footer, vhd::Error> vhd::ParseFooter(const std::span<const uint8_t> bytes)
{
	if (bytes.size() != FooterSizeBytes) {
		return std::unexpected(Error::InvalidFooterSize);
	}
	if (!std::equal(Cookie.begin(), Cookie.end(), bytes.begin())) {
		return std::unexpected(Error::InvalidCookie);
	}
	if (read_be<uint32_t>(bytes, ChecksumOffset) != footer_checksum(bytes)) {
		return std::unexpected(Error::InvalidChecksum);
	}
	if (bytes[SavedStateOffset] > 1) {
		return std::unexpected(Error::InvalidSavedState);
	}
	if (std::any_of(bytes.begin() + ReservedOffset,
	                bytes.end(),
	                [](const auto byte) { return byte != 0; })) {
		return std::unexpected(Error::InvalidReservedData);
	}
	Footer footer         = {};
	footer.features       = read_be<uint32_t>(bytes, FeaturesOffset);
	footer.format_version = read_be<uint32_t>(bytes, VersionOffset);
	footer.data_offset    = read_be<uint64_t>(bytes, DataOffsetOffset);
	footer.timestamp      = read_be<uint32_t>(bytes, TimestampOffset);
	std::copy_n(bytes.begin() + CreatorApplicationOffset,
	            footer.creator_application.size(),
	            footer.creator_application.begin());
	footer.creator_version = read_be<uint32_t>(bytes, CreatorVersionOffset);
	std::copy_n(bytes.begin() + CreatorHostOsOffset,
	            footer.creator_host_os.size(),
	            footer.creator_host_os.begin());
	footer.original_size_bytes = read_be<uint64_t>(bytes, OriginalSizeOffset);
	footer.current_size_bytes = read_be<uint64_t>(bytes, CurrentSizeOffset);
	footer.geometry = {.cylinders = read_be<uint16_t>(bytes, CylindersOffset),
	                   .heads             = bytes[HeadsOffset],
	                   .sectors_per_track = bytes[SectorsPerTrackOffset]};
	footer.disk_type = static_cast<DiskType>(
	        read_be<uint32_t>(bytes, DiskTypeOffset));
	std::copy_n(bytes.begin() + UuidOffset,
	            footer.uuid.size(),
	            footer.uuid.begin());
	footer.saved_state = bytes[SavedStateOffset] != 0;
	if (const auto error = validate_footer(footer)) {
		return std::unexpected(*error);
	}
	return footer;
}

std::expected<vhd::FooterBytes, vhd::Error> vhd::SerializeFooter(const Footer& footer)
{
	if (const auto error = validate_footer(footer)) {
		return std::unexpected(*error);
	}
	FooterBytes bytes = {};
	std::ranges::copy(Cookie, bytes.begin());
	write_be<uint32_t>(bytes, FeaturesOffset, footer.features);
	write_be<uint32_t>(bytes, VersionOffset, footer.format_version);
	const auto data_offset = footer.disk_type == DiskType::Fixed
	                               ? NoDataOffset
	                               : footer.data_offset;
	write_be<uint64_t>(bytes, DataOffsetOffset, data_offset);
	write_be<uint32_t>(bytes, TimestampOffset, footer.timestamp);
	std::ranges::copy(footer.creator_application,
	                  bytes.begin() + CreatorApplicationOffset);
	write_be<uint32_t>(bytes, CreatorVersionOffset, footer.creator_version);
	std::ranges::copy(footer.creator_host_os, bytes.begin() + CreatorHostOsOffset);
	write_be<uint64_t>(bytes, OriginalSizeOffset, footer.original_size_bytes);
	write_be<uint64_t>(bytes, CurrentSizeOffset, footer.current_size_bytes);
	write_be<uint16_t>(bytes,
	                   CylindersOffset,
	                   static_cast<uint16_t>(footer.geometry.cylinders));
	bytes[HeadsOffset] = static_cast<uint8_t>(footer.geometry.heads);
	bytes[SectorsPerTrackOffset] = static_cast<uint8_t>(
	        footer.geometry.sectors_per_track);
	write_be<uint32_t>(bytes,
	                   DiskTypeOffset,
	                   static_cast<uint32_t>(footer.disk_type));
	std::ranges::copy(footer.uuid, bytes.begin() + UuidOffset);
	bytes[SavedStateOffset] = static_cast<uint8_t>(footer.saved_state);
	write_be<uint32_t>(bytes, ChecksumOffset, footer_checksum(bytes));
	return bytes;
}

VhdDiskImage::VhdDiskImage(File file, const vhd::Footer& footer, const bool read_only)
        : file(std::move(file)),
          footer(footer),
          read_only(read_only)
{}

std::expected<std::unique_ptr<VhdDiskImage>, vhd::Error> VhdDiskImage::Open(
        FILE* file, const bool read_only)
{
	File owned_file(file, fclose);
	if (!owned_file) {
		return std::unexpected(vhd::Error::ReadFailed);
	}
	clearerr(file);
	const auto file_size_bytes = stdio_size_bytes(file);
	if (file_size_bytes < 0) {
		return std::unexpected(vhd::Error::ReadFailed);
	}
	if (file_size_bytes < vhd::FooterSizeBytes ||
	    file_size_bytes % vhd::SectorSizeBytes != 0) {
		return std::unexpected(vhd::Error::InvalidSize);
	}
	if (cross_fseeko(file, file_size_bytes - vhd::FooterSizeBytes, SEEK_SET) != 0) {
		return std::unexpected(vhd::Error::SeekFailed);
	}
	vhd::FooterBytes bytes = {};
	if (fread(bytes.data(), ByteSize, bytes.size(), file) != bytes.size() ||
	    ferror(file)) {
		return std::unexpected(vhd::Error::ReadFailed);
	}
	auto footer = vhd::ParseFooter(bytes);
	if (!footer) {
		return std::unexpected(footer.error());
	}
	if (footer->disk_type != vhd::DiskType::Fixed) {
		return std::unexpected(vhd::Error::UnsupportedDiskType);
	}
	if (static_cast<uint64_t>(file_size_bytes) !=
	    footer->current_size_bytes + vhd::FooterSizeBytes) {
		return std::unexpected(vhd::Error::FileSizeMismatch);
	}
	return std::unique_ptr<VhdDiskImage>(
	        new VhdDiskImage(std::move(owned_file), *footer, read_only));
}

std::expected<std::unique_ptr<VhdDiskImage>, vhd::Error> VhdDiskImage::CreateFixed(
        FILE* file, const vhd::Footer& footer)
{
	File owned_file(file, fclose);
	if (!owned_file) {
		return std::unexpected(vhd::Error::WriteFailed);
	}
	if (footer.disk_type != vhd::DiskType::Fixed) {
		return std::unexpected(vhd::Error::UnsupportedDiskType);
	}
	const auto bytes = vhd::SerializeFooter(footer);
	if (!bytes) {
		return std::unexpected(bytes.error());
	}
	clearerr(file);
	const auto target_size_bytes = stdio_size_bytes(file);
	if (target_size_bytes < 0) {
		return std::unexpected(vhd::Error::ReadFailed);
	}
	if (target_size_bytes != 0) {
		return std::unexpected(vhd::Error::TargetNotEmpty);
	}
	const auto footer_offset = static_cast<int64_t>(footer.current_size_bytes);
	if (cross_fseeko(file,
	                 footer_offset - static_cast<int64_t>(ByteSize),
	                 SEEK_SET) != 0) {
		return std::unexpected(vhd::Error::SeekFailed);
	}
	if (fputc(0, file) == EOF ||
	    fwrite(bytes->data(), ByteSize, bytes->size(), file) != bytes->size() ||
	    fflush(file) != 0) {
		return std::unexpected(vhd::Error::WriteFailed);
	}
	// Publish only an image that can actually be reopened from the
	// completed output. This also keeps in-memory metadata identical to
	// serialized data.
	return Open(owned_file.release(), false);
}

DiskImageError VhdDiskImage::PrepareTransfer(const int64_t lba,
                                             const size_t sector_size_bytes,
                                             const Action action)
{
	const auto capacity_bytes = static_cast<int64_t>(footer.current_size_bytes);
	if (sector_size_bytes != vhd::SectorSizeBytes || lba < 0 ||
	    lba >= capacity_bytes / vhd::SectorSizeBytes) {
		return DiskImageError::InvalidRequest;
	}
	// Error/EOF indicators belong to the previous request, including nested
	// callback I/O. Current seek/transfer/flush results determine this
	// request.
	clearerr(file.get());
	const auto offset_bytes      = lba * vhd::SectorSizeBytes;
	const auto direction_changed = last_action != Action::None &&
	                               last_action != action;
	if (direction_changed || offset_bytes != current_position_bytes) {
		if (cross_fseeko(file.get(), offset_bytes, SEEK_SET) != 0) {
			current_position_bytes = UnknownPosition;
			return DiskImageError::SeekFailed;
		}
		// Positioning permits either direction on an update stream.
		last_action = Action::None;
	}
	current_position_bytes = offset_bytes;
	return DiskImageError::None;
}

DiskImageIoResult VhdDiskImage::ReadSector(const int64_t lba,
                                           const std::span<uint8_t> data,
                                           const BeforeTransfer& before_transfer)
{
	auto error = PrepareTransfer(lba, data.size(), Action::Read);
	if (error == DiskImageError::None && before_transfer) {
		before_transfer();
		// Nested callback I/O can change both position and direction.
		error = PrepareTransfer(lba, data.size(), Action::Read);
	}
	if (error != DiskImageError::None) {
		return {.error = error};
	}
	const auto transferred = fread(data.data(), ByteSize, data.size(), file.get());
	const auto completed = transferred == data.size() && !ferror(file.get());
	current_position_bytes = completed
	                               ? current_position_bytes +
	                                         static_cast<int64_t>(transferred)
	                               : UnknownPosition;
	last_action = Action::Read;
	return {.bytes_transferred = transferred,
	        .error             = completed ? DiskImageError::None
	                                       : DiskImageError::ReadFailed};
}

DiskImageIoResult VhdDiskImage::WriteSector(const int64_t lba,
                                            const std::span<const uint8_t> data,
                                            const BeforeTransfer& before_transfer)
{
	auto error = PrepareTransfer(lba, data.size(), Action::Write);
	if (error == DiskImageError::None && before_transfer) {
		before_transfer();
		error = PrepareTransfer(lba, data.size(), Action::Write);
	}
	if (error != DiskImageError::None || read_only) {
		return {.error = error == DiskImageError::None ? DiskImageError::WriteFailed
		                                               : error};
	}
	const auto transferred = fwrite(data.data(), ByteSize, data.size(), file.get());
	const auto flushed   = fflush(file.get()) == 0;
	const auto completed = transferred == data.size() && flushed &&
	                       !ferror(file.get());
	current_position_bytes = completed
	                               ? current_position_bytes +
	                                         static_cast<int64_t>(transferred)
	                               : UnknownPosition;
	last_action = Action::Write;
	return {.bytes_transferred = transferred,
	        .error             = completed ? DiskImageError::None
	                                       : DiskImageError::WriteFailed};
}

std::optional<int64_t> VhdDiskImage::GetCapacityBytes() const
{
	return static_cast<int64_t>(footer.current_size_bytes);
}

bool VhdDiskImage::IsReadOnly() const
{
	return read_only;
}

std::optional<DiskImageGeometry> VhdDiskImage::GetGeometry() const
{
	return footer.geometry;
}
