// SPDX-FileCopyrightText:  2025-2025 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_PROGRAM_SHOWPIC_H
#define DOSBOX_PROGRAM_SHOWPIC_H

#include <optional>
#include <span>

#include "dos/programs.h"
#include "ints/int10.h"
#include "misc/help_util.h"
#include "utils/rgb666.h"

namespace Showpic {

// Returns the video mode closest in size that can fit an image of the given
// dimensions. On ties, the mode that comes first wins.
std::optional<VideoModeBlock> FindClosestVideoMode(std::span<const VideoModeBlock> modes,
                                                   const int width,
                                                   const int height);

// Returns the index of the closest colour. On ties, the colour that comes
// first wins.
int FindClosestColor(std::span<const Rgb666> colors, const Rgb666 color);

// The fixed sets of colours 1 to 3 in the 320x200 4-colour CGA mode. In
// normal intensity, white is light grey and yellow is brown.
enum class CgaColorSet {
	CyanMagentaWhite,
	GreenRedYellow,

	// Only available in mode 05h
	CyanRedWhite
};

// Defaults to the palette the BIOS sets up for mode 04h
struct CgaPalette {
	CgaColorSet color_set = CgaColorSet::CyanMagentaWhite;

	bool is_bright = true;

	// Index of one of the 16 CGA colours
	int background_color = 0;

	bool operator==(const CgaPalette&) const = default;
};

// Returns the CGA palette closest to the first 4 image colours. `cga_colors`
// are the 16 colours of the CGA.
CgaPalette FindClosestCgaPalette(std::span<const Rgb666> image_colors,
                                 std::span<const Rgb666> cga_colors);

// Returns the offset of the byte holding the pixel in the first page of the
// 720x348 Hercules graphics mode
int GetHerculesPixelOffset(const int x, const int y);

} // namespace Showpic

class SHOWPIC final : public Program {
public:
	SHOWPIC()
	{
		AddMessages();
		help_detail = {HELP_Filter::Common,
		               HELP_Category::Misc,
		               HELP_CmdType::Program,
		               "SHOWPIC"};
	}

	void Run(void) override;

private:
	static void AddMessages();
};

#endif // DOSBOX_PROGRAM_SHOWPIC_H
