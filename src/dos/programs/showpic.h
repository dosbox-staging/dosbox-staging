// SPDX-FileCopyrightText:  2025-2025 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_PROGRAM_SHOWPIC_H
#define DOSBOX_PROGRAM_SHOWPIC_H

#include "dos/programs.h"
#include "misc/help_util.h"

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
