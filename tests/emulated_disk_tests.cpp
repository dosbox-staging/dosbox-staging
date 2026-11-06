// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ints/bios_disk.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>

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
		                                           true);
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

} // namespace
