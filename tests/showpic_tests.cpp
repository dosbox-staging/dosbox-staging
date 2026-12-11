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
