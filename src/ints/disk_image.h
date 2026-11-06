// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_DISK_IMAGE_H
#define DOSBOX_DISK_IMAGE_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>

enum class DiskImageError {
	None,
	SeekFailed,
	ReadFailed,
	WriteFailed,
	InvalidRequest
};

struct DiskImageIoResult {
	size_t bytes_transferred = 0;
	DiskImageError error     = DiskImageError::None;
};

struct DiskImageGeometry {
	int cylinders         = 0;
	int heads             = 0;
	int sectors_per_track = 0;
};

class DiskImage {
public:
	// Called after positioning succeeds, immediately before the data
	// transfer. The emulator supplies its delay policy; storage has no
	// guest dependencies.
	// Implementations must restore their transfer position/direction if the
	// callback performs nested I/O or queries the image's capacity.
	using BeforeTransfer = std::function<void()>;

	virtual ~DiskImage() = default;

	// The span describes one sector. Raw images use its length as sector
	// size; container formats can require a fixed size. Short transfers are
	// explicit so the BIOS adapter can retain the legacy raw-image status
	// behavior.
	virtual DiskImageIoResult ReadSector(
	        const int64_t lba, const std::span<uint8_t> data,
	        const BeforeTransfer& before_transfer = {}) = 0;
	virtual DiskImageIoResult WriteSector(
	        const int64_t lba, const std::span<const uint8_t> data,
	        const BeforeTransfer& before_transfer = {})          = 0;
	virtual std::optional<int64_t> GetCapacityBytes() const      = 0;
	virtual bool IsReadOnly() const                              = 0;
	virtual std::optional<DiskImageGeometry> GetGeometry() const = 0;
};

#endif
