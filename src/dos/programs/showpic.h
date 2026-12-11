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
