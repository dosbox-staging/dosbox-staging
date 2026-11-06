// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ints/raw_disk_image.h"

#include <cassert>
#include <cerrno>
#include <cstring>
#include <limits>
#include <utility>

#include "misc/cross.h"
#include "misc/support.h"
#include "utils/checks.h"

CHECK_NARROWING();

namespace {

constexpr int64_t UnknownPosition = -1;
constexpr auto ByteSize           = sizeof(uint8_t);

} // namespace

void RawDiskImage::FileCloser::operator()(FILE* file) const
{
	fclose(file);
}

RawDiskImage::RawDiskImage(FILE* file, std::string name, const bool read_only)
        : file(file),
          name(std::move(name)),
          read_only(read_only)
{
	assert(file);
	if (cross_fseeko(file, 0, SEEK_SET) != 0) {
		current_position_bytes = UnknownPosition;
	}
}

DiskImageError RawDiskImage::PrepareTransfer(const int64_t lba,
                                             const size_t sector_size_bytes,
                                             const Action action)
{
	constexpr auto MaxOffset = std::numeric_limits<int64_t>::max();
	if (lba < 0 || sector_size_bytes == 0 ||
	    sector_size_bytes > static_cast<uint64_t>(MaxOffset) ||
	    lba > (MaxOffset - static_cast<int64_t>(sector_size_bytes)) /
	                    static_cast<int64_t>(sector_size_bytes)) {
		return DiskImageError::InvalidRequest;
	}
	const auto offset_bytes = lba * static_cast<int64_t>(sector_size_bytes);
	const auto direction_changed = last_action != Action::None &&
	                               last_action != action;
	if (direction_changed || offset_bytes != current_position_bytes) {
		if (cross_fseeko(file.get(), offset_bytes, SEEK_SET) != 0) {
			current_position_bytes = UnknownPosition;
			LOG_ERR("BIOSDISK: Could not seek to byte %lld in file '%s': %s",
			        static_cast<long long>(offset_bytes),
			        name.c_str(),
			        strerror(errno));
			return DiskImageError::SeekFailed;
		}
		// A positioning operation permits either direction on an update
		// stream.
		last_action = Action::None;
	}
	current_position_bytes = offset_bytes;
	return DiskImageError::None;
}

DiskImageIoResult RawDiskImage::ReadSector(const int64_t lba,
                                           const std::span<uint8_t> data,
                                           const BeforeTransfer& before_transfer)
{
	const auto error = PrepareTransfer(lba, data.size(), Action::Read);
	if (error != DiskImageError::None) {
		return {.error = error};
	}
	if (before_transfer) {
		before_transfer();
		// Guest delay callbacks can perform nested I/O or query
		// capacity. Restore the requested position and update-stream
		// direction afterward.
		const auto restored = PrepareTransfer(lba, data.size(), Action::Read);
		if (restored != DiskImageError::None) {
			return {.error = restored};
		}
	}
	const auto transferred = fread(data.data(), ByteSize, data.size(), file.get());
	current_position_bytes += static_cast<int64_t>(transferred);
	last_action = Action::Read;
	// Raw short reads (including EOF) historically report success to the BIOS.
	return {.bytes_transferred = transferred};
}

DiskImageIoResult RawDiskImage::WriteSector(const int64_t lba,
                                            const std::span<const uint8_t> data,
                                            const BeforeTransfer& before_transfer)
{
	const auto error = PrepareTransfer(lba, data.size(), Action::Write);
	if (error != DiskImageError::None) {
		return {.error = error};
	}
	if (before_transfer) {
		before_transfer();
		const auto restored = PrepareTransfer(lba, data.size(), Action::Write);
		if (restored != DiskImageError::None) {
			return {.error = restored};
		}
	}
	const auto transferred = read_only ? size_t{}
	                                   : fwrite(data.data(),
	                                            ByteSize,
	                                            data.size(),
	                                            file.get());
	current_position_bytes += static_cast<int64_t>(transferred);
	last_action = Action::Write;
	return {.bytes_transferred = transferred,
	        .error = transferred > 0 ? DiskImageError::None
	                                 : DiskImageError::WriteFailed};
}

std::optional<int64_t> RawDiskImage::GetCapacityBytes() const
{
	current_position_bytes    = UnknownPosition;
	const auto capacity_bytes = stdio_size_bytes(file.get());
	if (capacity_bytes < 0) {
		return {};
	}
	return capacity_bytes;
}

bool RawDiskImage::IsReadOnly() const
{
	return read_only;
}

std::optional<DiskImageGeometry> RawDiskImage::GetGeometry() const
{
	return {};
}
