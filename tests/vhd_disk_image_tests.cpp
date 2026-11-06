// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ints/vhd_disk_image.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "utils/env_utils.h"

namespace {

// Independent fixture layout, assembled using Python struct's big-endian
// format. The checksum is a known constant, not the production checksum routine.
constexpr auto SectorSizeBytes           = 512;
constexpr auto FooterSizeBytes           = 512;
constexpr auto ImageSectors              = 8;
constexpr auto CapacityBytes             = ImageSectors * SectorSizeBytes;
constexpr auto OriginalSizeBytes         = CapacityBytes * 2;
constexpr auto FeaturesOffset            = 8;
constexpr auto VersionOffset             = 12;
constexpr auto DataOffsetOffset          = 16;
constexpr auto OriginalSizeOffset        = 40;
constexpr auto CurrentSizeOffset         = 48;
constexpr auto CylindersOffset           = 56;
constexpr auto HeadsOffset               = 58;
constexpr auto SectorsOffset             = 59;
constexpr auto TypeOffset                = 60;
constexpr auto ChecksumOffset            = 64;
constexpr auto UuidOffset                = 68;
constexpr auto SavedStateOffset          = 84;
constexpr auto ReservedOffset            = 85;
constexpr auto BitsPerByte               = 8;
constexpr auto ByteMask                  = 0xff;
constexpr uint8_t FirstSectorByte        = 0x30;
constexpr uint8_t UnreadByte             = 0xa5;
constexpr uint8_t WrittenByte            = 0x6b;
constexpr uint32_t FixtureTimestamp      = 0x12345678;
constexpr uint32_t FixtureCreatorVersion = 0x01020304;
constexpr auto FixtureCylinders          = 1;
constexpr auto FixtureHeads              = 2;
constexpr auto FixtureSectorsPerTrack    = 4;
constexpr std::array<uint8_t, 16> FixtureUuid =
        {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
constexpr std::array<uint8_t, ReservedOffset> GoldenMetadata = {
        0x63, 0x6f, 0x6e, 0x65, 0x63, 0x74, 0x69, 0x78, 0x00, 0x00, 0x00,
        0x02, 0x00, 0x01, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
        0xff, 0xff, 0x12, 0x34, 0x56, 0x78, 0x54, 0x45, 0x53, 0x54, 0x01,
        0x02, 0x03, 0x04, 0x57, 0x69, 0x32, 0x6b, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10,
        0x00, 0x00, 0x01, 0x02, 0x04, 0x00, 0x00, 0x00, 0x02, 0xff, 0xff,
        0xf0, 0x2b, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
        0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x00};

using Bytes  = std::array<uint8_t, FooterSizeBytes>;
using Sector = std::array<uint8_t, SectorSizeBytes>;
using File   = std::unique_ptr<FILE, decltype(&fclose)>;

Bytes golden_footer()
{
	Bytes bytes = {};
	std::ranges::copy(GoldenMetadata, bytes.begin());
	return bytes;
}

vhd::Footer creation_metadata()
{
	vhd::Footer footer         = {};
	footer.timestamp           = FixtureTimestamp;
	footer.creator_application = {'T', 'E', 'S', 'T'};
	footer.creator_version     = FixtureCreatorVersion;
	footer.creator_host_os     = {'W', 'i', '2', 'k'};
	footer.original_size_bytes = OriginalSizeBytes;
	footer.current_size_bytes  = CapacityBytes;
	footer.geometry = {FixtureCylinders, FixtureHeads, FixtureSectorsPerTrack};
	footer.uuid = FixtureUuid;
	return footer;
}

void put_be(Bytes& bytes, const size_t offset, const size_t width, const uint64_t value)
{
	for (size_t index = 0; index < width; ++index) {
		const auto shift      = (width - index - 1) * BitsPerByte;
		bytes[offset + index] = static_cast<uint8_t>((value >> shift) &
		                                             ByteMask);
	}
}

void update_fixture_checksum(Bytes& bytes)
{
	std::fill_n(bytes.begin() + ChecksumOffset, sizeof(uint32_t), 0);
	uint32_t sum = 0;
	for (const auto byte : bytes) {
		sum += byte;
	}
	put_be(bytes, ChecksumOffset, sizeof(uint32_t), ~sum);
}

TEST(VhdFooter, ParsesIndependentGoldenBytes)
{
	const auto footer = vhd::ParseFooter(golden_footer());
	ASSERT_TRUE(footer);
	EXPECT_EQ(footer->features, vhd::RequiredFeatures);
	EXPECT_EQ(footer->format_version, vhd::FormatVersion);
	EXPECT_EQ(footer->data_offset, vhd::NoDataOffset);
	EXPECT_EQ(footer->timestamp, FixtureTimestamp);
	EXPECT_EQ(footer->creator_application,
	          creation_metadata().creator_application);
	EXPECT_EQ(footer->creator_version, FixtureCreatorVersion);
	EXPECT_EQ(footer->creator_host_os, creation_metadata().creator_host_os);
	EXPECT_EQ(footer->original_size_bytes, OriginalSizeBytes);
	EXPECT_EQ(footer->current_size_bytes, CapacityBytes);
	EXPECT_EQ(footer->geometry.cylinders, FixtureCylinders);
	EXPECT_EQ(footer->geometry.heads, FixtureHeads);
	EXPECT_EQ(footer->geometry.sectors_per_track, FixtureSectorsPerTrack);
	EXPECT_EQ(footer->disk_type, vhd::DiskType::Fixed);
	EXPECT_EQ(footer->uuid, FixtureUuid);
	EXPECT_FALSE(footer->saved_state);
}

TEST(VhdFooter, SerializationMatchesIndependentGoldenBytes)
{
	const auto bytes = vhd::SerializeFooter(creation_metadata());
	ASSERT_TRUE(bytes);
	EXPECT_EQ(*bytes, golden_footer());
}

TEST(VhdFooter, RejectsLegacyAndOtherWrongFooterLengths)
{
	const auto bytes = golden_footer();
	const auto span  = std::span<const uint8_t>(bytes);
	EXPECT_EQ(vhd::ParseFooter(span.first(FooterSizeBytes - 1)).error(),
	          vhd::Error::InvalidFooterSize);
	EXPECT_EQ(vhd::ParseFooter({}).error(), vhd::Error::InvalidFooterSize);
}

TEST(VhdFooter, RejectsBadCookieAndChecksum)
{
	auto bytes = golden_footer();
	bytes.front() ^= ByteMask;
	EXPECT_EQ(vhd::ParseFooter(bytes).error(), vhd::Error::InvalidCookie);
	bytes = golden_footer();
	bytes[ChecksumOffset] ^= ByteMask;
	EXPECT_EQ(vhd::ParseFooter(bytes).error(), vhd::Error::InvalidChecksum);
}

TEST(VhdFooter, RejectsMalformedFieldsEvenWithValidChecksum)
{
	struct Mutation {
		size_t offset    = 0;
		size_t width     = 0;
		uint64_t value   = 0;
		vhd::Error error = {};
	};
	constexpr uint32_t UnknownFeatures = 0x80000002;
	constexpr uint32_t UnknownVersion  = 0x00020000;
	constexpr uint32_t UnknownDiskType = 5;
	constexpr uint64_t UnalignedSize   = CapacityBytes + 1;
	constexpr uint64_t ExcessiveSize = std::numeric_limits<uint64_t>::max();
	constexpr uint8_t InvalidSavedState = 2;
	const std::array mutations          = {
	        Mutation{    FeaturesOffset,sizeof(uint32_t),     0, vhd::Error::UnsupportedFeatures                                                              },
	        Mutation{    FeaturesOffset,
	                 sizeof(uint32_t),
	                 UnknownFeatures, vhd::Error::UnsupportedFeatures                                              },
	        Mutation{     VersionOffset,
	                 sizeof(uint32_t),
	                 UnknownVersion,  vhd::Error::UnsupportedVersion                                               },
	        Mutation{        TypeOffset, sizeof(uint32_t),         UnknownDiskType,     vhd::Error::InvalidDiskType},
	        Mutation{ CurrentSizeOffset, sizeof(uint64_t),                       0,         vhd::Error::InvalidSize},
	        Mutation{ CurrentSizeOffset,
	                 sizeof(uint64_t),
	                 UnalignedSize,         vhd::Error::InvalidSize	                                        },
	        Mutation{ CurrentSizeOffset,
	                 sizeof(uint64_t),
	                 ExcessiveSize,         vhd::Error::InvalidSize	                                        },
	        Mutation{OriginalSizeOffset, sizeof(uint64_t),                       0,         vhd::Error::InvalidSize},
	        Mutation{OriginalSizeOffset,
	                 sizeof(uint64_t),
	                 UnalignedSize,         vhd::Error::InvalidSize	                                        },
	        Mutation{   CylindersOffset, sizeof(uint16_t),                       0,     vhd::Error::InvalidGeometry},
	        Mutation{       HeadsOffset,  sizeof(uint8_t),                       0,     vhd::Error::InvalidGeometry},
	        Mutation{     SectorsOffset,  sizeof(uint8_t),                       0,     vhd::Error::InvalidGeometry},
	        Mutation{     SectorsOffset,  sizeof(uint8_t),                ByteMask,     vhd::Error::InvalidGeometry},
	        Mutation{  DataOffsetOffset, sizeof(uint64_t),                       0,   vhd::Error::InvalidDataOffset},
	        Mutation{  SavedStateOffset,
	                 sizeof(uint8_t),
	                 InvalidSavedState,   vhd::Error::InvalidSavedState                                            },
	        Mutation{    ReservedOffset,  sizeof(uint8_t),                       1, vhd::Error::InvalidReservedData}
        };
	for (const auto& mutation : mutations) {
		SCOPED_TRACE(mutation.offset);
		auto bytes = golden_footer();
		put_be(bytes, mutation.offset, mutation.width, mutation.value);
		update_fixture_checksum(bytes);
		const auto result = vhd::ParseFooter(bytes);
		ASSERT_FALSE(result);
		EXPECT_EQ(result.error(), mutation.error);
	}
	auto bytes = golden_footer();
	std::fill_n(bytes.begin() + UuidOffset, FixtureUuid.size(), 0);
	update_fixture_checksum(bytes);
	EXPECT_EQ(vhd::ParseFooter(bytes).error(), vhd::Error::InvalidUuid);
}

TEST(VhdFooter, SerializerRejectsUnrepresentableGeometryAndInvalidIdentity)
{
	auto footer                     = creation_metadata();
	constexpr auto TooManyCylinders = 65536;
	constexpr auto TooManyHeads     = 17;
	constexpr auto TooManySectors   = 256;
	footer.geometry.cylinders       = TooManyCylinders;
	EXPECT_EQ(vhd::SerializeFooter(footer).error(), vhd::Error::InvalidGeometry);
	footer                = creation_metadata();
	footer.geometry.heads = TooManyHeads;
	EXPECT_EQ(vhd::SerializeFooter(footer).error(), vhd::Error::InvalidGeometry);
	footer                            = creation_metadata();
	footer.geometry.sectors_per_track = TooManySectors;
	EXPECT_EQ(vhd::SerializeFooter(footer).error(), vhd::Error::InvalidGeometry);
	footer                    = creation_metadata();
	footer.geometry.cylinders = -1;
	EXPECT_EQ(vhd::SerializeFooter(footer).error(), vhd::Error::InvalidGeometry);
	footer = creation_metadata();
	footer.uuid.fill(0);
	EXPECT_EQ(vhd::SerializeFooter(footer).error(), vhd::Error::InvalidUuid);
}

TEST(VhdFooter, AcceptsZeroCylindersForSmallDisksOnly)
{
	for (const auto sectors : {1, ImageSectors, 67, 68, 128}) {
		SCOPED_TRACE(sectors);
		auto bytes = golden_footer();
		put_be(bytes, CurrentSizeOffset, sizeof(uint64_t), sectors * SectorSizeBytes);
		put_be(bytes, CylindersOffset, sizeof(uint16_t), 0);
		bytes[HeadsOffset]   = 4;
		bytes[SectorsOffset] = 17;
		update_fixture_checksum(bytes);
		const auto parsed = vhd::ParseFooter(bytes);
		if (sectors >= 68) {
			ASSERT_FALSE(parsed);
			EXPECT_EQ(parsed.error(), vhd::Error::InvalidGeometry);
		} else {
			ASSERT_TRUE(parsed);
			const auto serialized = vhd::SerializeFooter(*parsed);
			ASSERT_TRUE(serialized);
			EXPECT_EQ(*serialized, bytes);
		}
	}
}

TEST(VhdFooter, AcceptsSpecificationUnusedOffsetButWritesCanonical64BitSentinel)
{
	auto bytes = golden_footer();
	put_be(bytes, DataOffsetOffset, sizeof(uint64_t), vhd::SpecificationNoDataOffset);
	update_fixture_checksum(bytes);
	const auto footer = vhd::ParseFooter(bytes);
	ASSERT_TRUE(footer);
	EXPECT_EQ(footer->data_offset, vhd::SpecificationNoDataOffset);
	const auto serialized = vhd::SerializeFooter(*footer);
	ASSERT_TRUE(serialized);
	EXPECT_EQ(*serialized, golden_footer());
}

TEST(VhdFooter, Preserves64BitSizesAndRoundedGeometry)
{
	auto footer                           = creation_metadata();
	constexpr uint64_t LargeCapacityBytes = uint64_t{1} << 33;
	footer.current_size_bytes             = LargeCapacityBytes;
	footer.original_size_bytes            = LargeCapacityBytes / 2;
	const auto bytes                      = vhd::SerializeFooter(footer);
	ASSERT_TRUE(bytes);
	const auto parsed = vhd::ParseFooter(*bytes);
	ASSERT_TRUE(parsed);
	EXPECT_EQ(parsed->current_size_bytes, LargeCapacityBytes);
	EXPECT_EQ(parsed->original_size_bytes, footer.original_size_bytes);
	EXPECT_EQ(parsed->geometry.cylinders, FixtureCylinders);
}

TEST(VhdFooter, ValidatesCapacityLimitWithoutAllocatingImageData)
{
	auto footer               = creation_metadata();
	footer.current_size_bytes = vhd::MaxCapacityBytes;
	const auto bytes          = vhd::SerializeFooter(footer);
	ASSERT_TRUE(bytes);
	const auto parsed = vhd::ParseFooter(*bytes);
	ASSERT_TRUE(parsed);
	EXPECT_EQ(parsed->current_size_bytes, vhd::MaxCapacityBytes);
	footer.current_size_bytes += SectorSizeBytes;
	EXPECT_EQ(vhd::SerializeFooter(footer).error(), vhd::Error::InvalidSize);
}

TEST(VhdFooter, AcceptsSaturatedGeometryUsedToForceFooterCapacity)
{
	auto footer                       = creation_metadata();
	constexpr auto SaturatedCylinders = 65535;
	constexpr auto SaturatedHeads     = 16;
	constexpr auto SaturatedSectors   = 255;
	footer.geometry = {SaturatedCylinders, SaturatedHeads, SaturatedSectors};
	const auto bytes = vhd::SerializeFooter(footer);
	ASSERT_TRUE(bytes);
	const auto parsed = vhd::ParseFooter(*bytes);
	ASSERT_TRUE(parsed);
	EXPECT_EQ(parsed->current_size_bytes, CapacityBytes);
	EXPECT_EQ(parsed->geometry.cylinders, SaturatedCylinders);
}

TEST(VhdFooter, PreservesSavedStateAndTemporaryFlagWithoutDeletingImage)
{
	auto footer        = creation_metadata();
	footer.saved_state = true;
	footer.features |= vhd::TemporaryFeature;
	const auto bytes = vhd::SerializeFooter(footer);
	ASSERT_TRUE(bytes);
	const auto parsed = vhd::ParseFooter(*bytes);
	ASSERT_TRUE(parsed);
	EXPECT_TRUE(parsed->saved_state);
	EXPECT_EQ(parsed->features, footer.features);
}

TEST(VhdFooter, ParsesOtherDiskTypesWithoutImplementingTheirBackends)
{
	for (const auto type : {vhd::DiskType::Dynamic, vhd::DiskType::Differencing}) {
		auto bytes = golden_footer();
		put_be(bytes, TypeOffset, sizeof(uint32_t), static_cast<uint32_t>(type));
		put_be(bytes, DataOffsetOffset, sizeof(uint64_t), FooterSizeBytes);
		update_fixture_checksum(bytes);
		const auto parsed = vhd::ParseFooter(bytes);
		ASSERT_TRUE(parsed);
		EXPECT_EQ(parsed->disk_type, type);
		EXPECT_EQ(parsed->data_offset, FooterSizeBytes);
		EXPECT_EQ(vhd::SerializeFooter(*parsed).value(), bytes);
	}
}

class VhdFixedImageTest : public testing::Test {
protected:
	void SetUp() override
	{
		const auto stamp =
		        std::chrono::steady_clock::now().time_since_epoch().count();
		path = std::filesystem::temp_directory_path() /
		       (std::string("fixed-vhd-") + std::to_string(stamp) + ".vhd");
		WriteImage(golden_footer());
	}

	void TearDown() override
	{
		std::error_code error = {};
		std::filesystem::remove(path, error);
		EXPECT_FALSE(error);
	}

	void WriteImage(const Bytes& footer, const int sectors = ImageSectors)
	{
		File file(fopen(path.string().c_str(), "wb"), fclose);
		ASSERT_TRUE(file);
		for (auto lba = 0; lba < sectors; ++lba) {
			Sector data = {};
			data.fill(static_cast<uint8_t>(FirstSectorByte + lba));
			ASSERT_EQ(fwrite(data.data(),
			                 sizeof(uint8_t),
			                 data.size(),
			                 file.get()),
			          data.size());
		}
		ASSERT_EQ(fwrite(footer.data(), sizeof(uint8_t), footer.size(), file.get()),
		          footer.size());
	}

	std::expected<std::unique_ptr<VhdDiskImage>, vhd::Error> Open(
	        const bool read_only = false)
	{
		return VhdDiskImage::Open(fopen(path.string().c_str(),
		                                read_only ? "rb" : "rb+"),
		                          read_only);
	}

	Bytes ReadFooter() const
	{
		File file(fopen(path.string().c_str(), "rb"), fclose);
		Bytes bytes = {};
		EXPECT_TRUE(file);
		if (file) {
			EXPECT_EQ(fseek(file.get(), -FooterSizeBytes, SEEK_END), 0);
			EXPECT_EQ(fread(bytes.data(),
			                sizeof(uint8_t),
			                bytes.size(),
			                file.get()),
			          bytes.size());
		}
		return bytes;
	}

	std::filesystem::path path = {};
};

TEST_F(VhdFixedImageTest, ReadsIndependentDataAndUsesFooterMetadata)
{
	auto result = Open();
	ASSERT_TRUE(result);
	const auto& image = *result;
	EXPECT_EQ(image->GetCapacityBytes(), CapacityBytes);
	ASSERT_TRUE(image->GetGeometry());
	EXPECT_EQ(image->GetGeometry()->cylinders, FixtureCylinders);
	EXPECT_EQ(image->GetGeometry()->heads, FixtureHeads);
	EXPECT_EQ(image->GetGeometry()->sectors_per_track, FixtureSectorsPerTrack);
	EXPECT_FALSE(image->IsReadOnly());
	for (auto lba = ImageSectors - 1; lba >= 0; --lba) {
		Sector data   = {};
		const auto io = image->ReadSector(lba, data);
		EXPECT_EQ(io.error, DiskImageError::None);
		EXPECT_EQ(io.bytes_transferred, data.size());
		for (const auto byte : data) {
			EXPECT_EQ(byte, FirstSectorByte + lba);
		}
	}
}

TEST_F(VhdFixedImageTest, WritesReopensAndPreservesFooter)
{
	Sector written = {};
	written.fill(WrittenByte);
	{
		auto result = Open();
		ASSERT_TRUE(result);
		for (const auto lba : {0, ImageSectors - 1}) {
			const auto io = (*result)->WriteSector(lba, written);
			EXPECT_EQ(io.error, DiskImageError::None);
			EXPECT_EQ(io.bytes_transferred, written.size());
		}
	}
	auto result = Open();
	ASSERT_TRUE(result);
	Sector read = {};
	for (const auto lba : {0, ImageSectors - 1}) {
		ASSERT_EQ((*result)->ReadSector(lba, read).error,
		          DiskImageError::None);
		EXPECT_EQ(read, written);
	}
	EXPECT_EQ(ReadFooter(), golden_footer());
	EXPECT_EQ(std::filesystem::file_size(path), CapacityBytes + FooterSizeBytes);
}

TEST_F(VhdFixedImageTest, ReadsWritesAndReopensSmallDiskWithZeroCylinders)
{
	auto bytes = golden_footer();
	put_be(bytes, CylindersOffset, sizeof(uint16_t), 0);
	bytes[HeadsOffset]   = 4;
	bytes[SectorsOffset] = 17;
	update_fixture_checksum(bytes);
	WriteImage(bytes);
	Sector written = {};
	written.fill(WrittenByte);
	{
		auto result = Open();
		ASSERT_TRUE(result);
		EXPECT_EQ((*result)->GetCapacityBytes(), CapacityBytes);
		ASSERT_TRUE((*result)->GetGeometry());
		EXPECT_EQ((*result)->GetGeometry()->cylinders, 0);
		Sector data = {};
		ASSERT_EQ((*result)->ReadSector(ImageSectors - 1, data).error,
		          DiskImageError::None);
		EXPECT_EQ(data.front(), FirstSectorByte + ImageSectors - 1);
		ASSERT_EQ((*result)->WriteSector(ImageSectors - 1, written).error,
		          DiskImageError::None);
	}
	auto result = Open();
	ASSERT_TRUE(result);
	Sector data = {};
	ASSERT_EQ((*result)->ReadSector(ImageSectors - 1, data).error,
	          DiskImageError::None);
	EXPECT_EQ(data, written);
	EXPECT_EQ(ReadFooter(), bytes);
}

TEST_F(VhdFixedImageTest, CreatesSmallDiskWithZeroCylinders)
{
	auto footer     = creation_metadata();
	footer.geometry = {0, 4, 17};
	auto result = VhdDiskImage::CreateFixed(fopen(path.string().c_str(), "wb+"),
	                                        footer);
	ASSERT_TRUE(result);
	EXPECT_EQ((*result)->GetCapacityBytes(), CapacityBytes);
	Sector data = {};
	data.fill(UnreadByte);
	ASSERT_EQ((*result)->ReadSector(ImageSectors - 1, data).error,
	          DiskImageError::None);
	EXPECT_EQ(data, Sector{});
}

TEST_F(VhdFixedImageTest, RejectsFooterSectorNegativeLbaAndWrongSectorSizes)
{
	auto result = Open();
	ASSERT_TRUE(result);
	Sector data = {};
	data.fill(UnreadByte);
	auto called         = false;
	const auto callback = [&] { called = true; };
	for (const auto lba : {int64_t{-1},
	                       int64_t{ImageSectors},
	                       std::numeric_limits<int64_t>::max()}) {
		EXPECT_EQ((*result)->ReadSector(lba, data, callback).error,
		          DiskImageError::InvalidRequest);
		EXPECT_EQ((*result)->WriteSector(lba, data, callback).error,
		          DiskImageError::InvalidRequest);
	}
	const auto short_sector = std::span<uint8_t>(data).first(SectorSizeBytes - 1);
	EXPECT_EQ((*result)->ReadSector(0, short_sector, callback).error,
	          DiskImageError::InvalidRequest);
	EXPECT_EQ((*result)->WriteSector(0, {}, callback).error,
	          DiskImageError::InvalidRequest);
	EXPECT_FALSE(called);
	for (const auto byte : data) {
		EXPECT_EQ(byte, UnreadByte);
	}
	EXPECT_EQ(ReadFooter(), golden_footer());
}

TEST_F(VhdFixedImageTest, ReadOnlyWritesFailAndPreservePayload)
{
	auto result = Open(true);
	ASSERT_TRUE(result);
	EXPECT_TRUE((*result)->IsReadOnly());
	Sector data = {};
	data.fill(WrittenByte);
	auto called   = false;
	const auto io = (*result)->WriteSector(0, data, [&] { called = true; });
	EXPECT_TRUE(called);
	EXPECT_EQ(io.error, DiskImageError::WriteFailed);
	EXPECT_EQ(io.bytes_transferred, 0);
	ASSERT_EQ((*result)->ReadSector(0, data).error, DiskImageError::None);
	for (const auto byte : data) {
		EXPECT_EQ(byte, FirstSectorByte);
	}
}

TEST_F(VhdFixedImageTest, RestoresPositionAndDirectionAfterCallback)
{
	auto result = Open();
	ASSERT_TRUE(result);
	Sector outer             = {};
	Sector nested            = {};
	constexpr auto OuterLba  = 1;
	constexpr auto NestedLba = ImageSectors - 2;
	const auto callback      = [&] {
		EXPECT_EQ((*result)->ReadSector(NestedLba, nested).error,
		          DiskImageError::None);
		EXPECT_EQ((*result)->GetCapacityBytes(), CapacityBytes);
	};
	ASSERT_EQ((*result)->ReadSector(OuterLba, outer, callback).error,
	          DiskImageError::None);
	EXPECT_EQ(outer.front(), FirstSectorByte + OuterLba);
	outer.fill(WrittenByte);
	ASSERT_EQ((*result)->WriteSector(OuterLba, outer, callback).error,
	          DiskImageError::None);
	ASSERT_EQ((*result)->ReadSector(OuterLba, nested).error,
	          DiskImageError::None);
	EXPECT_EQ(nested, outer);
	ASSERT_EQ((*result)->ReadSector(NestedLba + 1, nested).error,
	          DiskImageError::None);
	EXPECT_EQ(nested.front(), FirstSectorByte + NestedLba + 1);
}

TEST_F(VhdFixedImageTest, ReportsTruncatedPayloadRead)
{
	auto result = Open();
	ASSERT_TRUE(result);
	constexpr auto TruncatedSizeBytes = CapacityBytes - SectorSizeBytes;
	std::filesystem::resize_file(path, TruncatedSizeBytes);
	Sector data = {};
	data.fill(UnreadByte);
	EXPECT_EQ((*result)->ReadSector(ImageSectors - 1, data).error,
	          DiskImageError::ReadFailed);
	EXPECT_EQ(std::filesystem::file_size(path), TruncatedSizeBytes);
	for (const auto byte : data) {
		EXPECT_EQ(byte, UnreadByte);
	}
}

TEST_F(VhdFixedImageTest, ReportsShortReadAfterTruncationDuringCallback)
{
	auto result = Open();
	ASSERT_TRUE(result);
	constexpr auto PartialSectorBytes = SectorSizeBytes / 2;
	Sector data                       = {};
	data.fill(UnreadByte);
	const auto io = (*result)->ReadSector(ImageSectors - 1, data, [&] {
		std::filesystem::resize_file(path, CapacityBytes - PartialSectorBytes);
	});
	EXPECT_EQ(io.error, DiskImageError::ReadFailed);
	EXPECT_EQ(io.bytes_transferred, PartialSectorBytes);
	for (auto index = 0; index < SectorSizeBytes; ++index) {
		EXPECT_EQ(data[index],
		          index < PartialSectorBytes
		                  ? FirstSectorByte + ImageSectors - 1
		                  : UnreadByte);
	}
}

TEST_F(VhdFixedImageTest, PropagatesActualHostWriteFailure)
{
	auto result = VhdDiskImage::Open(fopen(path.string().c_str(), "rb"), false);
	ASSERT_TRUE(result);
	Sector data = {};
	EXPECT_EQ((*result)->WriteSector(0, data).error, DiskImageError::WriteFailed);
}

TEST_F(VhdFixedImageTest, HostWriteFailureDoesNotPoisonSubsequentReads)
{
	// A read-only host stream deterministically supplies a failed host
	// write. A later independent read must report its own result, not stale
	// ferror.
	auto result = VhdDiskImage::Open(fopen(path.string().c_str(), "rb"), false);
	ASSERT_TRUE(result);
	Sector data = {};
	EXPECT_EQ((*result)->WriteSector(0, data).error, DiskImageError::WriteFailed);
	data.fill(UnreadByte);
	const auto read = (*result)->ReadSector(0, data);
	EXPECT_EQ(read.error, DiskImageError::None);
	EXPECT_EQ(read.bytes_transferred, data.size());
	for (const auto byte : data) {
		EXPECT_EQ(byte, FirstSectorByte);
	}
}

TEST_F(VhdFixedImageTest, NestedHostWriteFailureDoesNotPoisonOuterRead)
{
	auto result = VhdDiskImage::Open(fopen(path.string().c_str(), "rb"), false);
	ASSERT_TRUE(result);
	Sector data     = {};
	Sector nested   = {};
	const auto read = (*result)->ReadSector(0, data, [&] {
		EXPECT_EQ((*result)->WriteSector(0, nested).error,
		          DiskImageError::WriteFailed);
	});
	EXPECT_EQ(read.error, DiskImageError::None);
	EXPECT_EQ(read.bytes_transferred, data.size());
	for (const auto byte : data) {
		EXPECT_EQ(byte, FirstSectorByte);
	}
}

TEST_F(VhdFixedImageTest, SequentialTransfersAndDirectionChangesPreserveData)
{
	auto result = Open();
	ASSERT_TRUE(result);
	Sector data = {};
	for (auto lba = 0; lba < ImageSectors; ++lba) {
		data.fill(static_cast<uint8_t>(WrittenByte + lba));
		ASSERT_EQ((*result)->WriteSector(lba, data).error,
		          DiskImageError::None);
	}
	for (auto lba = 0; lba < ImageSectors; ++lba) {
		Sector expected = {};
		expected.fill(static_cast<uint8_t>(WrittenByte + lba));
		ASSERT_EQ((*result)->ReadSector(lba, data).error,
		          DiskImageError::None);
		EXPECT_EQ(data, expected);
	}
	// Switching direction at the current offset still requires positioning
	// on an update stream. Each operation below ends where the next starts.
	ASSERT_EQ((*result)->ReadSector(0, data).error, DiskImageError::None);
	data.fill(WrittenByte);
	ASSERT_EQ((*result)->WriteSector(1, data).error, DiskImageError::None);
	ASSERT_EQ((*result)->ReadSector(2, data).error, DiskImageError::None);
	EXPECT_EQ(data.front(), WrittenByte + 2);
	ASSERT_EQ((*result)->ReadSector(1, data).error, DiskImageError::None);
	EXPECT_EQ(data.front(), WrittenByte);
	EXPECT_EQ(ReadFooter(), golden_footer());
}

TEST_F(VhdFixedImageTest, RestoresReadAfterNestedWriteAtSameOffset)
{
	auto result = Open();
	ASSERT_TRUE(result);
	Sector written = {};
	written.fill(WrittenByte);
	Sector data = {};
	// The nested write ends at the outer read's offset, but changes the
	// stream direction. Restoring just the cached offset is insufficient.
	ASSERT_EQ((*result)
	                  ->ReadSector(1,
	                               data,
	                               [&] {
		                               ASSERT_EQ((*result)
		                                                 ->WriteSector(0, written)
		                                                 .error,
		                                         DiskImageError::None);
	                               })
	                  .error,
	          DiskImageError::None);
	EXPECT_EQ(data.front(), FirstSectorByte + 1);
	ASSERT_EQ((*result)->ReadSector(0, data).error, DiskImageError::None);
	EXPECT_EQ(data, written);
}

TEST_F(VhdFixedImageTest, RejectsTruncatedPayloadAndExtraDataOnOpen)
{
	WriteImage(golden_footer(), ImageSectors - 1);
	EXPECT_EQ(Open().error(), vhd::Error::FileSizeMismatch);
	WriteImage(golden_footer(), ImageSectors + 1);
	EXPECT_EQ(Open().error(), vhd::Error::FileSizeMismatch);
}

TEST_F(VhdFixedImageTest, RejectsLegacy511ByteFooter)
{
	std::filesystem::resize_file(path, CapacityBytes + FooterSizeBytes - 1);
	EXPECT_EQ(Open().error(), vhd::Error::InvalidSize);
}

TEST_F(VhdFixedImageTest, RejectsCorruptFooterWithoutRawFallbackOrModification)
{
	auto bytes = golden_footer();
	bytes[ChecksumOffset] ^= ByteMask;
	WriteImage(bytes);
	EXPECT_EQ(Open().error(), vhd::Error::InvalidChecksum);
	EXPECT_EQ(ReadFooter(), bytes);
}

TEST_F(VhdFixedImageTest, RejectsUnsupportedVariantsWithoutModification)
{
	for (const auto type : {vhd::DiskType::Dynamic, vhd::DiskType::Differencing}) {
		auto bytes = golden_footer();
		put_be(bytes, TypeOffset, sizeof(uint32_t), static_cast<uint32_t>(type));
		put_be(bytes, DataOffsetOffset, sizeof(uint64_t), FooterSizeBytes);
		update_fixture_checksum(bytes);
		WriteImage(bytes);
		EXPECT_EQ(Open().error(), vhd::Error::UnsupportedDiskType);
		EXPECT_EQ(ReadFooter(), bytes);
	}
}

TEST_F(VhdFixedImageTest, CreatesZeroedFixedImageWithIndependentFooterBytes)
{
	auto result = VhdDiskImage::CreateFixed(fopen(path.string().c_str(), "wb+"),
	                                        creation_metadata());
	ASSERT_TRUE(result);
	EXPECT_EQ((*result)->GetCapacityBytes(), CapacityBytes);
	EXPECT_FALSE((*result)->IsReadOnly());
	Sector data = {};
	for (auto lba = 0; lba < ImageSectors; ++lba) {
		data.fill(UnreadByte);
		ASSERT_EQ((*result)->ReadSector(lba, data).error,
		          DiskImageError::None);
		EXPECT_EQ(data, Sector{});
	}
	EXPECT_EQ(ReadFooter(), golden_footer());
	EXPECT_EQ(std::filesystem::file_size(path), CapacityBytes + FooterSizeBytes);
}

TEST_F(VhdFixedImageTest, CreationVerifiesOutputBeforePublishingImage)
{
	std::filesystem::resize_file(path, 0);
	// Append streams ignore fseek for writes. Returning a usable image here
	// would claim success for a file containing only one byte and a footer.
	const auto result = VhdDiskImage::CreateFixed(fopen(path.string().c_str(),
	                                                    "ab+"),
	                                              creation_metadata());
	EXPECT_FALSE(result);
}

TEST_F(VhdFixedImageTest, RefusesCreationOverNonemptyTarget)
{
	const auto result = VhdDiskImage::CreateFixed(fopen(path.string().c_str(),
	                                                    "rb+"),
	                                              creation_metadata());
	ASSERT_FALSE(result);
	EXPECT_EQ(result.error(), vhd::Error::TargetNotEmpty);
	EXPECT_EQ(ReadFooter(), golden_footer());
	EXPECT_EQ(std::filesystem::file_size(path), CapacityBytes + FooterSizeBytes);
}

TEST_F(VhdFixedImageTest, ValidatesCreationMetadataBeforeWriting)
{
	auto footer               = creation_metadata();
	footer.current_size_bytes = 0;
	const auto result = VhdDiskImage::CreateFixed(fopen(path.string().c_str(),
	                                                    "wb+"),
	                                              footer);
	ASSERT_FALSE(result);
	EXPECT_EQ(result.error(), vhd::Error::InvalidSize);
	EXPECT_EQ(std::filesystem::file_size(path), 0);
}

TEST_F(VhdFixedImageTest, RejectsMissingInputAndUnwritableCreationStream)
{
	EXPECT_EQ(VhdDiskImage::Open(nullptr, true).error(), vhd::Error::ReadFailed);
	EXPECT_EQ(VhdDiskImage::CreateFixed(nullptr, creation_metadata()).error(),
	          vhd::Error::WriteFailed);
	std::filesystem::resize_file(path, 0);
	const auto result = VhdDiskImage::CreateFixed(fopen(path.string().c_str(), "rb"),
	                                              creation_metadata());
	ASSERT_FALSE(result);
	EXPECT_EQ(result.error(), vhd::Error::WriteFailed);
	EXPECT_EQ(std::filesystem::file_size(path), 0);
}

// Explicit opt-in interoperability checks; normal CI uses the small independent
// fixture above and does not need an external VHD producer or a hypervisor.
TEST(VhdInteroperability, ExternalFixedReadWriteReopen)
{
	const auto input_path = get_env_var("DOSBOX_TEST_VHD_INPUT");
	if (input_path.empty()) {
		GTEST_SKIP() << "Set DOSBOX_TEST_VHD_INPUT to a disposable independently created fixed VHD";
	}
	Sector written = {};
	written.fill(WrittenByte);
	{
		auto image = VhdDiskImage::Open(fopen(input_path.c_str(), "rb+"),
		                                false);
		ASSERT_TRUE(image);
		const auto last_lba = *(*image)->GetCapacityBytes() / SectorSizeBytes -
		                      1;
		Sector read = {};
		ASSERT_EQ((*image)->ReadSector(last_lba, read).error,
		          DiskImageError::None);
		ASSERT_EQ((*image)->WriteSector(last_lba, written).error,
		          DiskImageError::None);
	}
	auto image = VhdDiskImage::Open(fopen(input_path.c_str(), "rb"), true);
	ASSERT_TRUE(image);
	const auto last_lba = *(*image)->GetCapacityBytes() / SectorSizeBytes - 1;
	Sector read = {};
	ASSERT_EQ((*image)->ReadSector(last_lba, read).error, DiskImageError::None);
	EXPECT_EQ(read, written);
}

TEST(VhdInteroperability, ExportFixedImageForIndependentInspection)
{
	const auto output_path = get_env_var("DOSBOX_TEST_VHD_OUTPUT");
	if (output_path.empty()) {
		GTEST_SKIP() << "Set DOSBOX_TEST_VHD_OUTPUT to a new output path";
	}
	auto footer                          = creation_metadata();
	constexpr auto ExportCapacityBytes   = 4 * 1024 * 1024;
	constexpr auto ExportCylinders       = 120;
	constexpr auto ExportHeads           = 4;
	constexpr auto ExportSectorsPerTrack = 17;
	footer.current_size_bytes            = ExportCapacityBytes;
	footer.original_size_bytes           = ExportCapacityBytes;
	footer.geometry = {ExportCylinders, ExportHeads, ExportSectorsPerTrack};
	auto image = VhdDiskImage::CreateFixed(fopen(output_path.c_str(), "wb+x"),
	                                       footer);
	ASSERT_TRUE(image);
	Sector data = {};
	data.fill(WrittenByte);
	ASSERT_EQ((*image)->WriteSector(0, data).error, DiskImageError::None);
	constexpr auto LastLba = ExportCapacityBytes / SectorSizeBytes - 1;
	ASSERT_EQ((*image)->WriteSector(LastLba, data).error, DiskImageError::None);
}

} // namespace
