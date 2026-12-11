// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "dos/programs/showpic.h"

#include <gtest/gtest.h>

#include <vector>

using namespace Showpic;

static VideoModeBlock make_mode(const uint16_t mode_number,
                                const uint16_t width, const uint16_t height)
{
	VideoModeBlock mode = {};

	mode.mode    = mode_number;
	mode.swidth  = width;
	mode.sheight = height;

	return mode;
}

static const std::vector<VideoModeBlock> Modes = {make_mode(0x0d, 320, 200),
                                                  make_mode(0x0e, 640, 200),
                                                  make_mode(0x10, 640, 350),
                                                  make_mode(0x12, 640, 480)};

TEST(ShowpicTest, FindClosestVideoMode_ExactMatch)
{
	const auto mode = FindClosestVideoMode(Modes, 640, 350);

	ASSERT_TRUE(mode);
	EXPECT_EQ(mode->mode, 0x10);
}

TEST(ShowpicTest, FindClosestVideoMode_SmallestModeThatFits)
{
	const auto mode = FindClosestVideoMode(Modes, 300, 180);

	ASSERT_TRUE(mode);
	EXPECT_EQ(mode->mode, 0x0d);
}

TEST(ShowpicTest, FindClosestVideoMode_SkipsModesTooShort)
{
	// Narrow enough for the 640x200 mode, but too tall
	const auto mode = FindClosestVideoMode(Modes, 400, 300);

	ASSERT_TRUE(mode);
	EXPECT_EQ(mode->mode, 0x10);
}

TEST(ShowpicTest, FindClosestVideoMode_FirstModeWinsOnTies)
{
	const std::vector<VideoModeBlock> modes = {make_mode(0x04, 320, 200),
	                                           make_mode(0x0d, 320, 200)};

	const auto exact_match = FindClosestVideoMode(modes, 320, 200);
	ASSERT_TRUE(exact_match);
	EXPECT_EQ(exact_match->mode, 0x04);

	const auto closest_match = FindClosestVideoMode(modes, 300, 180);
	ASSERT_TRUE(closest_match);
	EXPECT_EQ(closest_match->mode, 0x04);
}

TEST(ShowpicTest, FindClosestVideoMode_ImageTooLarge)
{
	EXPECT_FALSE(FindClosestVideoMode(Modes, 800, 600));
	EXPECT_FALSE(FindClosestVideoMode(Modes, 660, 200));
}

TEST(ShowpicTest, FindClosestVideoMode_NoModes)
{
	EXPECT_FALSE(FindClosestVideoMode({}, 320, 200));
}

static const std::vector<Rgb666> Colors = {
        {0x00, 0x00, 0x00},
        {0x00, 0x00, 0x2a},
        {0x2a, 0x2a, 0x2a},
        {0x3f, 0x3f, 0x3f}
};

TEST(ShowpicTest, FindClosestColor_ExactMatch)
{
	EXPECT_EQ(FindClosestColor(Colors, {0x00, 0x00, 0x2a}), 1);
	EXPECT_EQ(FindClosestColor(Colors, {0x3f, 0x3f, 0x3f}), 3);
}

TEST(ShowpicTest, FindClosestColor_ClosestMatch)
{
	EXPECT_EQ(FindClosestColor(Colors, {0x01, 0x02, 0x03}), 0);
	EXPECT_EQ(FindClosestColor(Colors, {0x05, 0x00, 0x25}), 1);
	EXPECT_EQ(FindClosestColor(Colors, {0x30, 0x30, 0x30}), 2);
}

TEST(ShowpicTest, FindClosestColor_FirstColorWinsOnTies)
{
	const std::vector<Rgb666> colors = {
	        {0x10, 0x00, 0x00},
                {0x00, 0x10, 0x00},
                {0x00, 0x10, 0x00}
        };

	// Equally far from all three colours
	EXPECT_EQ(FindClosestColor(colors, {0x00, 0x00, 0x00}), 0);

	// Equally far from the last two colours
	EXPECT_EQ(FindClosestColor(colors, {0x00, 0x20, 0x00}), 1);
}

// The canonical 16 CGA colours
static const std::vector<Rgb666> CgaColors = {
        {0x00, 0x00, 0x00},
        {0x00, 0x00, 0x2a},
        {0x00, 0x2a, 0x00},
        {0x00, 0x2a, 0x2a},
        {0x2a, 0x00, 0x00},
        {0x2a, 0x00, 0x2a},
        {0x2a, 0x15, 0x00},
        {0x2a, 0x2a, 0x2a},
        {0x15, 0x15, 0x15},
        {0x15, 0x15, 0x3f},
        {0x15, 0x3f, 0x15},
        {0x15, 0x3f, 0x3f},
        {0x3f, 0x15, 0x15},
        {0x3f, 0x15, 0x3f},
        {0x3f, 0x3f, 0x15},
        {0x3f, 0x3f, 0x3f}
};

static constexpr auto Black        = 0;
static constexpr auto Blue         = 1;
static constexpr auto Green        = 2;
static constexpr auto Cyan         = 3;
static constexpr auto Red          = 4;
static constexpr auto Magenta      = 5;
static constexpr auto Brown        = 6;
static constexpr auto LightGrey    = 7;
static constexpr auto LightGreen   = 10;
static constexpr auto LightCyan    = 11;
static constexpr auto LightRed     = 12;
static constexpr auto LightMagenta = 13;
static constexpr auto Yellow       = 14;
static constexpr auto White        = 15;

static std::vector<Rgb666> to_cga_colors(const std::vector<int>& color_indices)
{
	std::vector<Rgb666> colors = {};
	for (const auto index : color_indices) {
		colors.push_back(CgaColors[index]);
	}
	return colors;
}

TEST(ShowpicTest, FindClosestCgaPalette_BiosDefault)
{
	const auto image_colors = to_cga_colors(
	        {Black, LightCyan, LightMagenta, White});

	EXPECT_EQ(FindClosestCgaPalette(image_colors, CgaColors), CgaPalette{});
}

TEST(ShowpicTest, FindClosestCgaPalette_AllColorSets)
{
	const auto palette = [](const CgaColorSet color_set,
	                        const bool is_bright,
	                        const int background_color) {
		return CgaPalette{color_set, is_bright, background_color};
	};

	EXPECT_EQ(FindClosestCgaPalette(to_cga_colors({Blue, Cyan, Magenta, LightGrey}),
	                                CgaColors),
	          palette(CgaColorSet::CyanMagentaWhite, false, Blue));

	EXPECT_EQ(FindClosestCgaPalette(to_cga_colors({Blue, Green, Red, Brown}),
	                                CgaColors),
	          palette(CgaColorSet::GreenRedYellow, false, Blue));

	EXPECT_EQ(FindClosestCgaPalette(to_cga_colors({Black, LightGreen, LightRed, Yellow}),
	                                CgaColors),
	          palette(CgaColorSet::GreenRedYellow, true, Black));

	EXPECT_EQ(FindClosestCgaPalette(to_cga_colors({Black, Cyan, Red, LightGrey}),
	                                CgaColors),
	          palette(CgaColorSet::CyanRedWhite, false, Black));

	EXPECT_EQ(FindClosestCgaPalette(to_cga_colors({White, LightCyan, LightRed, White}),
	                                CgaColors),
	          palette(CgaColorSet::CyanRedWhite, true, White));
}

TEST(ShowpicTest, FindClosestCgaPalette_ClosestColors)
{
	// Dark blue, dull green, dull red, dark orange
	const std::vector<Rgb666> image_colors = {
	        {0x00, 0x00, 0x20},
	        {0x05, 0x25, 0x05},
	        {0x25, 0x05, 0x05},
	        {0x30, 0x18, 0x00}
        };

	EXPECT_EQ(FindClosestCgaPalette(image_colors, CgaColors),
	          (CgaPalette{CgaColorSet::GreenRedYellow, false, Blue}));
}

TEST(ShowpicTest, FindClosestCgaPalette_OnlyFirstFourColorsCount)
{
	const auto image_colors = to_cga_colors(
	        {Black, Cyan, Magenta, LightGrey, Green, Red, Brown, Yellow});

	EXPECT_EQ(FindClosestCgaPalette(image_colors, CgaColors),
	          (CgaPalette{CgaColorSet::CyanMagentaWhite, false, Black}));
}

TEST(ShowpicTest, FindClosestCgaPalette_FewerThanFourColors)
{
	EXPECT_EQ(FindClosestCgaPalette(to_cga_colors({Blue, LightGreen}), CgaColors),
	          (CgaPalette{CgaColorSet::GreenRedYellow, true, Blue}));

	// Any colour set matches, so the BIOS default wins
	EXPECT_EQ(FindClosestCgaPalette(to_cga_colors({Red}), CgaColors),
	          (CgaPalette{CgaColorSet::CyanMagentaWhite, true, Red}));

	EXPECT_EQ(FindClosestCgaPalette({}, CgaColors), CgaPalette{});
}

TEST(ShowpicTest, GetHerculesPixelOffset)
{
	// Each scanline of a group of four is in a different 8 KB bank
	EXPECT_EQ(GetHerculesPixelOffset(0, 0), 0x0000);
	EXPECT_EQ(GetHerculesPixelOffset(0, 1), 0x2000);
	EXPECT_EQ(GetHerculesPixelOffset(0, 2), 0x4000);
	EXPECT_EQ(GetHerculesPixelOffset(0, 3), 0x6000);
	EXPECT_EQ(GetHerculesPixelOffset(0, 4), 90);
	EXPECT_EQ(GetHerculesPixelOffset(0, 5), 0x2000 + 90);

	// 8 pixels per byte
	EXPECT_EQ(GetHerculesPixelOffset(7, 0), 0);
	EXPECT_EQ(GetHerculesPixelOffset(8, 0), 1);
	EXPECT_EQ(GetHerculesPixelOffset(719, 0), 89);

	EXPECT_EQ(GetHerculesPixelOffset(719, 347), 0x6000 + 86 * 90 + 89);
}
