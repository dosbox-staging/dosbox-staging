// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_RAW_DISK_IMAGE_H
#define DOSBOX_RAW_DISK_IMAGE_H

#include "ints/disk_image.h"

#include <cstdio>
#include <memory>
#include <string>

class RawDiskImage final : public DiskImage {
public:
	// Takes exclusive ownership of an already opened stream. The access mode
	// must describe the actual mode used by the opener, including fallback.
	RawDiskImage(FILE* file, std::string name, const bool read_only);

	DiskImageIoResult ReadSector(const int64_t lba, const std::span<uint8_t> data,
	                             const BeforeTransfer& before_transfer = {}) override;
	DiskImageIoResult WriteSector(const int64_t lba,
	                              const std::span<const uint8_t> data,
	                              const BeforeTransfer& before_transfer = {}) override;
	std::optional<int64_t> GetCapacityBytes() const override;
	bool IsReadOnly() const override;
	std::optional<DiskImageGeometry> GetGeometry() const override;

private:
	struct FileCloser {
		void operator()(FILE* file) const;
	};
	enum class Action { None, Read, Write };

	DiskImageError PrepareTransfer(const int64_t lba,
	                               const size_t sector_size_bytes,
	                               const Action action);

	std::unique_ptr<FILE, FileCloser> file = {};
	std::string name                       = {};
	bool read_only                         = false;
	// Capacity queries can reposition stdio; invalidate the sequential cache.
	mutable int64_t current_position_bytes = 0;
	Action last_action                     = Action::None;
};

#endif
