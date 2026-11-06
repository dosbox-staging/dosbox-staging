// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ints/bios_disk.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>

#include "ints/raw_disk_image.h"
#include "misc/cross.h"

namespace {

constexpr auto SectorSizeBytes      = 512;
constexpr auto SmallSectorSizeBytes = 128;
constexpr auto ImageSectors         = 8;
constexpr auto Heads                = 2;
constexpr auto SectorsPerTrack      = 2;
constexpr auto Cylinders            = ImageSectors / (Heads * SectorsPerTrack);
constexpr auto BytesPerKibibyte     = 1024;
constexpr uint8_t Success           = 0x00;
constexpr uint8_t WriteFailure      = 0x05;
constexpr uint8_t UnreadByte        = 0xa5;
constexpr uint8_t WrittenByte       = 0x6b;
using Sector                        = std::array<uint8_t, SectorSizeBytes>;
using File                          = std::unique_ptr<FILE, decltype(&fclose)>;

class EmulatedDiskTest : public testing::Test {
protected:
	void SetUp() override
	{
		const auto stamp =
		        std::chrono::steady_clock::now().time_since_epoch().count();
		path = std::filesystem::temp_directory_path() /
		       (std::string("emulated-disk-") +
		        testing::UnitTest::GetInstance()->current_test_info()->name() +
		        std::to_string(stamp) + ".img");
		File file(fopen(path.string().c_str(), "wb"), fclose);
		ASSERT_TRUE(file);
		for (auto lba = 0; lba < ImageSectors; ++lba) {
			Sector sector = {};
			sector.fill(static_cast<uint8_t>(lba));
			ASSERT_EQ(fwrite(sector.data(), 1, sector.size(), file.get()),
			          sector.size());
		}
	}

	void TearDown() override
	{
		std::error_code error = {};
		std::filesystem::remove(path, error);
		EXPECT_FALSE(error);
	}

	std::unique_ptr<EmulatedDisk> Open(const bool read_only = false)
	{
		auto* file = fopen(path.string().c_str(), read_only ? "rb" : "rb+");
		if (!file) {
			ADD_FAILURE() << "Could not open fixture";
			return {};
		}
		auto disk = std::make_unique<EmulatedDisk>(file,
		                                           path.string().c_str(),
		                                           ImageSectors * SectorSizeBytes /
		                                                   BytesPerKibibyte,
		                                           true,
		                                           read_only);
		disk->Set_Geometry(Heads, Cylinders, SectorsPerTrack, SectorSizeBytes);
		return disk;
	}

	std::filesystem::path path = {};
};

TEST_F(EmulatedDiskTest, ChsAndAbsoluteReadsAgreeAcrossTrackBoundaries)
{
	auto disk = Open();
	ASSERT_TRUE(disk);
	for (auto lba = 0; lba < ImageSectors; ++lba) {
		Sector absolute = {};
		Sector chs      = {};
		ASSERT_EQ(disk->Read_AbsoluteSector(lba, absolute.data()), Success);
		// INT 13h callers also increment a sector beyond the end of a
		// track.
		ASSERT_EQ(disk->Read_Sector(0, 0, lba + 1, chs.data()), Success);
		EXPECT_EQ(chs, absolute);
		const auto cylinder = lba / (Heads * SectorsPerTrack);
		const auto head     = (lba / SectorsPerTrack) % Heads;
		const auto sector   = lba % SectorsPerTrack + 1;
		ASSERT_EQ(disk->Read_Sector(head, cylinder, sector, chs.data()),
		          Success);
		EXPECT_EQ(chs, absolute);
		EXPECT_EQ(absolute.front(), lba);
	}
}

TEST_F(EmulatedDiskTest, AlternatingReadsAndWritesPersistAfterReopen)
{
	auto disk = Open();
	ASSERT_TRUE(disk);
	Sector written = {};
	written.fill(WrittenByte);
	Sector read              = {};
	constexpr auto TargetLba = SectorsPerTrack;
	ASSERT_EQ(disk->Read_AbsoluteSector(TargetLba, read.data()), Success);
	ASSERT_EQ(disk->Write_AbsoluteSector(TargetLba, written.data()), Success);
	ASSERT_EQ(disk->Read_AbsoluteSector(TargetLba, read.data()), Success);
	EXPECT_EQ(read, written);
	ASSERT_EQ(disk->Write_Sector(0, 0, TargetLba + 1, written.data()), Success);
	disk.reset();
	disk = Open();
	ASSERT_TRUE(disk);
	ASSERT_EQ(disk->Read_AbsoluteSector(TargetLba, read.data()), Success);
	EXPECT_EQ(read, written);
	ASSERT_EQ(disk->Read_AbsoluteSector(TargetLba + 1, read.data()), Success);
	EXPECT_EQ(read.front(), TargetLba + 1);
}

TEST_F(EmulatedDiskTest, ShortReadAndEofSucceedWithoutChangingUnreadBytes)
{
	constexpr auto TailBytes = SectorSizeBytes / 2;
	std::filesystem::resize_file(path, TailBytes);
	auto disk = Open();
	ASSERT_TRUE(disk);
	Sector data = {};
	data.fill(UnreadByte);
	ASSERT_EQ(disk->Read_AbsoluteSector(0, data.data()), Success);
	for (auto index = 0; index < SectorSizeBytes; ++index) {
		EXPECT_EQ(data[index], index < TailBytes ? 0 : UnreadByte);
	}
	data.fill(UnreadByte);
	ASSERT_EQ(disk->Read_AbsoluteSector(ImageSectors, data.data()), Success);
	for (const auto byte : data) {
		EXPECT_EQ(byte, UnreadByte);
	}
}

TEST_F(EmulatedDiskTest, WritesCanExtendRawImages)
{
	auto disk = Open();
	ASSERT_TRUE(disk);
	Sector data = {};
	data.fill(WrittenByte);
	ASSERT_EQ(disk->Write_AbsoluteSector(ImageSectors, data.data()), Success);
	disk.reset();
	EXPECT_EQ(std::filesystem::file_size(path),
	          (ImageSectors + 1) * SectorSizeBytes);
	disk = Open();
	ASSERT_TRUE(disk);
	Sector read = {};
	ASSERT_EQ(disk->Read_AbsoluteSector(ImageSectors, read.data()), Success);
	EXPECT_EQ(read, data);
}

TEST_F(EmulatedDiskTest, ReadOnlyWriteFailsWithoutModifyingImage)
{
	auto disk = Open(true);
	ASSERT_TRUE(disk);
	Sector data = {};
	data.fill(WrittenByte);
	EXPECT_EQ(disk->Write_AbsoluteSector(0, data.data()), WriteFailure);
	disk.reset();
	disk = Open();
	ASSERT_TRUE(disk);
	ASSERT_EQ(disk->Read_AbsoluteSector(0, data.data()), Success);
	EXPECT_EQ(data, Sector{});
}

TEST_F(EmulatedDiskTest, GeometryChangesKeepConfigurableRawSectorSize)
{
	auto disk = Open();
	ASSERT_TRUE(disk);
	disk->Set_Geometry(Heads, Cylinders, SectorsPerTrack, SmallSectorSizeBytes);
	Sector data = {};
	data.fill(UnreadByte);
	constexpr auto TargetLba = SectorSizeBytes / SmallSectorSizeBytes;
	ASSERT_EQ(disk->Read_AbsoluteSector(TargetLba, data.data()), Success);
	for (auto index = 0; index < SectorSizeBytes; ++index) {
		EXPECT_EQ(data[index], index < SmallSectorSizeBytes ? 1 : UnreadByte);
	}
	EXPECT_EQ(disk->getSectSize(), SmallSectorSizeBytes);
}

class RawDiskImageTest : public EmulatedDiskTest {
protected:
	std::unique_ptr<RawDiskImage> OpenImage(const bool read_only = false)
	{
		auto* file = fopen(path.string().c_str(), read_only ? "rb" : "rb+");
		if (!file) {
			ADD_FAILURE() << "Could not open fixture";
			return {};
		}
		return std::make_unique<RawDiskImage>(file, path.string(), read_only);
	}
};

TEST_F(RawDiskImageTest, CapacityQueryPreservesSequentialIoAndReflectsExtension)
{
	auto image = OpenImage();
	ASSERT_TRUE(image);
	EXPECT_FALSE(image->IsReadOnly());
	EXPECT_FALSE(image->GetGeometry());
	Sector data             = {};
	constexpr auto FirstLba = 1;
	ASSERT_EQ(image->ReadSector(FirstLba, data).bytes_transferred, data.size());
	EXPECT_EQ(image->GetCapacityBytes(), ImageSectors * SectorSizeBytes);
	ASSERT_EQ(image->ReadSector(FirstLba + 1, data).bytes_transferred,
	          data.size());
	EXPECT_EQ(data.front(), FirstLba + 1);
	data.fill(WrittenByte);
	ASSERT_EQ(image->WriteSector(ImageSectors, data).bytes_transferred,
	          data.size());
	EXPECT_EQ(image->GetCapacityBytes(), (ImageSectors + 1) * SectorSizeBytes);
	ASSERT_EQ(image->ReadSector(ImageSectors, data).bytes_transferred,
	          data.size());
	EXPECT_EQ(data.front(), WrittenByte);
}

TEST_F(RawDiskImageTest, CallbackRunsAfterSeekAndBeforeTransfer)
{
	auto image = OpenImage();
	ASSERT_TRUE(image);
	Sector data = {};
	data.fill(UnreadByte);
	constexpr auto TargetLba = ImageSectors - 1;
	auto callback_count      = 0;
	const auto result        = image->ReadSector(TargetLba, data, [&] {
		++callback_count;
		EXPECT_EQ(data.front(), UnreadByte);
	});
	EXPECT_EQ(callback_count, 1);
	EXPECT_EQ(result.bytes_transferred, data.size());
	EXPECT_EQ(data.front(), TargetLba);
	// The callback supplies the bytes that the subsequent transfer writes.
	ASSERT_EQ(image->WriteSector(TargetLba,
	                             data,
	                             [&] {
		                             ++callback_count;
		                             data.fill(WrittenByte);
	                             })
	                  .bytes_transferred,
	          data.size());
	EXPECT_EQ(callback_count, 2);
	ASSERT_EQ(image->ReadSector(TargetLba, data).bytes_transferred, data.size());
	EXPECT_EQ(data.front(), WrittenByte);
}

TEST_F(RawDiskImageTest, InvalidOffsetsDoNotTransferOrRunCallback)
{
	auto image = OpenImage();
	ASSERT_TRUE(image);
	Sector data                = {};
	auto called                = false;
	const auto callback        = [&] { called = true; };
	constexpr auto NegativeLba = -1;
	constexpr auto OverflowLba = std::numeric_limits<int64_t>::max();
	EXPECT_EQ(image->ReadSector(NegativeLba, data, callback).error,
	          DiskImageError::InvalidRequest);
	EXPECT_EQ(image->WriteSector(OverflowLba, data, callback).error,
	          DiskImageError::InvalidRequest);
	EXPECT_EQ(image->ReadSector(0, {}, callback).error,
	          DiskImageError::InvalidRequest);
	EXPECT_FALSE(called);
	EXPECT_EQ(image->GetCapacityBytes(), ImageSectors * SectorSizeBytes);
}

TEST_F(RawDiskImageTest, ReadOnlyModeIsReportedAndStillRunsTransferCallback)
{
	auto image = OpenImage(true);
	ASSERT_TRUE(image);
	EXPECT_TRUE(image->IsReadOnly());
	auto called       = false;
	Sector data       = {};
	const auto result = image->WriteSector(0, data, [&] { called = true; });
	EXPECT_TRUE(called);
	EXPECT_EQ(result.bytes_transferred, 0);
	EXPECT_EQ(image->ReadSector(0, data).bytes_transferred, data.size());
}

TEST_F(RawDiskImageTest, ReadCallbackCanReadAnotherSectorWithoutRedirectingOuterRead)
{
	auto image = OpenImage();
	ASSERT_TRUE(image);
	constexpr auto OuterLba  = 1;
	constexpr auto NestedLba = ImageSectors - 2;
	Sector outer             = {};
	Sector nested            = {};
	const auto result        = image->ReadSector(OuterLba, outer, [&] {
		EXPECT_EQ(image->ReadSector(NestedLba, nested).bytes_transferred,
		          nested.size());
	});
	EXPECT_EQ(result.error, DiskImageError::None);
	EXPECT_EQ(result.bytes_transferred, outer.size());
	for (const auto byte : outer) {
		EXPECT_EQ(byte, OuterLba);
	}
	for (const auto byte : nested) {
		EXPECT_EQ(byte, NestedLba);
	}
}

TEST_F(RawDiskImageTest, WriteCallbackCanReadAnotherSectorWithoutRedirectingOuterWrite)
{
	auto image = OpenImage();
	ASSERT_TRUE(image);
	constexpr auto OuterLba  = 1;
	constexpr auto NestedLba = ImageSectors - 2;
	Sector written           = {};
	written.fill(WrittenByte);
	Sector nested     = {};
	const auto result = image->WriteSector(OuterLba, written, [&] {
		EXPECT_EQ(image->ReadSector(NestedLba, nested).bytes_transferred,
		          nested.size());
	});
	EXPECT_EQ(result.error, DiskImageError::None);
	EXPECT_EQ(result.bytes_transferred, written.size());
	Sector read = {};
	ASSERT_EQ(image->ReadSector(OuterLba, read).bytes_transferred, read.size());
	EXPECT_EQ(read, written);
	ASSERT_EQ(image->ReadSector(NestedLba + 1, read).bytes_transferred,
	          read.size());
	for (const auto byte : read) {
		EXPECT_EQ(byte, NestedLba + 1);
	}
}

TEST_F(RawDiskImageTest, CapacityQueryInCallbackDoesNotCorruptPositionCache)
{
	auto image = OpenImage();
	ASSERT_TRUE(image);
	std::array<uint8_t, sizeof(uint8_t)> data = {};
	constexpr auto LastByteOfFirstSector      = SectorSizeBytes - 1;
	ASSERT_EQ(image->ReadSector(LastByteOfFirstSector,
	                            data,
	                            [&] {
		                            EXPECT_EQ(image->GetCapacityBytes(),
		                                      ImageSectors * SectorSizeBytes);
	                            })
	                  .bytes_transferred,
	          data.size());
	ASSERT_EQ(image->ReadSector(0, data).bytes_transferred, data.size());
	EXPECT_EQ(data.front(), 0);
}

struct BackendState {
	DiskImageIoResult result = {};
	int close_count          = 0;
	int64_t lba              = 0;
	size_t sector_size_bytes = 0;
};

class TestDiskImage final : public DiskImage {
public:
	explicit TestDiskImage(std::shared_ptr<BackendState> state)
	        : state(std::move(state))
	{}
	~TestDiskImage() override
	{
		++state->close_count;
	}
	DiskImageIoResult ReadSector(const int64_t lba, const std::span<uint8_t> data,
	                             const BeforeTransfer& before_transfer) override
	{
		return Transfer(lba, data.size(), before_transfer);
	}
	DiskImageIoResult WriteSector(const int64_t lba,
	                              const std::span<const uint8_t> data,
	                              const BeforeTransfer& before_transfer) override
	{
		return Transfer(lba, data.size(), before_transfer);
	}
	std::optional<int64_t> GetCapacityBytes() const override
	{
		return {};
	}
	bool IsReadOnly() const override
	{
		return false;
	}
	std::optional<DiskImageGeometry> GetGeometry() const override
	{
		return {};
	}

private:
	DiskImageIoResult Transfer(const int64_t lba, const size_t sector_size_bytes,
	                           const BeforeTransfer& before_transfer)
	{
		state->lba               = lba;
		state->sector_size_bytes = sector_size_bytes;
		if (state->result.error == DiskImageError::None) {
			before_transfer();
		}
		return state->result;
	}
	std::shared_ptr<BackendState> state = {};
};

TEST(EmulatedDiskBackend, PreservesPartialTransferAndFailureStatusMapping)
{
	const auto state = std::make_shared<BackendState>();
	EmulatedDisk disk(std::make_unique<TestDiskImage>(state), "test", 0, true);
	Sector data                         = {};
	constexpr auto PartialTransferBytes = SectorSizeBytes / 2;
	constexpr uint8_t IoFailure         = 0xff;
	state->result.bytes_transferred     = PartialTransferBytes;
	EXPECT_EQ(disk.Write_AbsoluteSector(0, data.data()), Success);
	state->result.bytes_transferred = 0;
	EXPECT_EQ(disk.Read_AbsoluteSector(0, data.data()), Success);
	EXPECT_EQ(disk.Write_AbsoluteSector(0, data.data()), WriteFailure);
	state->result.error = DiskImageError::SeekFailed;
	EXPECT_EQ(disk.Read_AbsoluteSector(0, data.data()), IoFailure);
	EXPECT_EQ(disk.Write_AbsoluteSector(0, data.data()), IoFailure);
	state->result.error = DiskImageError::ReadFailed;
	EXPECT_EQ(disk.Read_AbsoluteSector(0, data.data()), IoFailure);
	state->result.error = DiskImageError::WriteFailed;
	EXPECT_EQ(disk.Write_AbsoluteSector(0, data.data()), WriteFailure);
}

TEST(EmulatedDiskBackend, SharedDiskClosesBackendOnlyAfterLastReference)
{
	const auto state = std::make_shared<BackendState>();
	auto disk        = std::make_shared<EmulatedDisk>(
	        std::make_unique<TestDiskImage>(state), "test", 0, true);
	auto alias = disk;
	disk.reset();
	EXPECT_EQ(state->close_count, 0);
	alias.reset();
	EXPECT_EQ(state->close_count, 1);
}

TEST(EmulatedDiskBackend, DelegatesChsTranslationAndConfiguredSectorSize)
{
	const auto state = std::make_shared<BackendState>();
	EmulatedDisk disk(std::make_unique<TestDiskImage>(state), "test", 0, true);
	disk.Set_Geometry(Heads, Cylinders, SectorsPerTrack, SmallSectorSizeBytes);
	Sector data                 = {};
	constexpr auto Head         = Heads - 1;
	constexpr auto Cylinder     = Cylinders - 1;
	constexpr auto SectorNumber = SectorsPerTrack;
	constexpr auto LastLba      = ImageSectors - 1;
	EXPECT_EQ(disk.Read_Sector(Head, Cylinder, SectorNumber, data.data()),
	          Success);
	EXPECT_EQ(state->lba, LastLba);
	EXPECT_EQ(state->sector_size_bytes, SmallSectorSizeBytes);
	state->result.bytes_transferred = SmallSectorSizeBytes;
	EXPECT_EQ(disk.Write_Sector(Head, Cylinder, SectorNumber, data.data()),
	          Success);
	EXPECT_EQ(state->lba, LastLba);
	EXPECT_EQ(state->sector_size_bytes, SmallSectorSizeBytes);
}

} // namespace
