// SPDX-FileCopyrightText:  2020-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "shell/shell.h"

#include <string>
#include <utility>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "dosbox_test_fixture.h"
#include "shell/shell_cmds.cpp"
#include "utils/string_utils.h"

namespace {

using namespace testing;

class DosShell_CMDSTest : public DOSBoxTestFixture {};

class MockDosShell : public DosShell {
public:
	/**
	 * NOTE: If we need to call the actual object, we use this. By
	 * default, the mocked functions return whatever we tell it to
	 * (if given a .WillOnce(Return(...)), or a default value
	 * (false).
	 *
	 * MockDosShell()
	 * {
	 * 	// delegate call to the real object.
	 * 	ON_CALL(*this, ExecuteShellCommand)
	 * 	        .WillByDefault([this](char *name, char *arguments) {
	 * 		        return real_.ExecuteShellCommand(name,
	 * arguments);
	 * 	        });
	 * }
	 */
	MOCK_METHOD(bool, ExecuteShellCommand,
	            (const char* const name, char* arguments), (override));

	void WriteToConsole(const std::string& str) override
	{
		output += str;
	}

	// Returns the console output written since the last call
	std::string GetOutput()
	{
		return std::exchange(output, {});
	}

private:
	DosShell real_; // Keeps an instance of the real in the mock.

	std::string output = {};
};

void assert_DoCommand(std::string input, std::string expected_name,
                      std::string expected_args)
{
	MockDosShell shell;
	auto input_c_str = const_cast<char*>(input.c_str());
	EXPECT_CALL(shell,
	            ExecuteShellCommand(StrEq(expected_name), StrEq(expected_args)))
	        .Times(1)
	        .WillOnce(Return(true));
	EXPECT_NO_THROW({ shell.DoCommand(input_c_str); });
}

// Tests chars that separate command name from arguments
TEST_F(DosShell_CMDSTest, DoCommand_Separating_Chars)
{
	// These should all cause the parser to stop
	std::vector<char> end_chars{
	        32,
	        '/',
	        '\t',
	        '=',
	        '"',
	};
	for (auto end_chr : end_chars) {
		MockDosShell shell;
		std::string name  = "PATH";
		std::string args  = "";
		std::string input = name;
		input += end_chr;
		input += "ARG";
		args += end_chr;
		args += "ARG";
		assert_DoCommand(input, name, args);
	}
}

TEST_F(DosShell_CMDSTest, DoCommand_All_Cmds_Do_Valid_Execute)
{
	MockDosShell shell;
	for (std::pair<std::string, SHELL_Cmd> cmd : shell_cmds) {
		std::string input = cmd.first;
		assert_DoCommand(input, input, "");
	}
}

TEST_F(DosShell_CMDSTest, DoCommand_Trim_Space)
{
	assert_DoCommand(" PATH ", "PATH", "");
}

TEST_F(DosShell_CMDSTest, DoCommand_Splits_Cmd_and_Args)
{
	// NOTE: It does not strip the arguments!
	assert_DoCommand("DIR *.*", "DIR", " *.*");
}

TEST_F(DosShell_CMDSTest, DoCommand_Doesnt_Split_Colon)
{
	// ensure we don't split on colon ...
	assert_DoCommand("C:", "C:", "");
	// ... but it does split on slash
	assert_DoCommand("C:\\", "C:", "\\");
}

TEST_F(DosShell_CMDSTest, DoCommand_Nospace_Dot_Handling)
{
	assert_DoCommand("DIR.EXE", "DIR", ".EXE");
	assert_DoCommand("CD..", "CD", "..");
	assert_DoCommand("CD....", "CD", "....");
}

TEST_F(DosShell_CMDSTest, DoCommand_Nospace_Slash_Handling)
{
	assert_DoCommand("CD\\DIRECTORY", "CD", "\\DIRECTORY");
	assert_DoCommand("CD\\", "CD", "\\");
}

TEST_F(DosShell_CMDSTest, DoCommand_Nospace_Echo_DoubleQuotes)
{
	assert_DoCommand("ECHO\"", "ECHO", "\"");
	assert_DoCommand("ECHO\"\"", "ECHO", "\"\"");
}

TEST_F(DosShell_CMDSTest, DoCommand_Nospace_If_DoubleQuotes)
{
	assert_DoCommand("IF\"1\"==\"1\"", "IF", "\"1\"==\"1\"");
}

TEST_F(DosShell_CMDSTest, CMD_ECHO_off_on)
{
	MockDosShell shell;
	EXPECT_TRUE(shell.echo); // should be the default

	EXPECT_NO_THROW({ shell.CMD_ECHO(const_cast<char*>("OFF")); });
	EXPECT_FALSE(shell.echo);
	EXPECT_NO_THROW({ shell.CMD_ECHO(const_cast<char*>("ON")); });
	EXPECT_TRUE(shell.echo);
	EXPECT_EQ(shell.GetOutput(), "");
}

TEST_F(DosShell_CMDSTest, CMD_ECHO_space_handling)
{
	MockDosShell shell;

	EXPECT_TRUE(shell.echo);
	// this DOES NOT trigger ECHO OFF (trailing space causes it to not)
	EXPECT_NO_THROW({ shell.CMD_ECHO(const_cast<char*>(" OFF ")); });
	EXPECT_TRUE(shell.echo);
	EXPECT_EQ(shell.GetOutput(), "OFF \r\n");

	// this DOES NOT trigger ECHO OFF (initial 'O' gets stripped)
	EXPECT_NO_THROW({ shell.CMD_ECHO(const_cast<char*>("OFF ")); });
	EXPECT_TRUE(shell.echo);
	EXPECT_EQ(shell.GetOutput(), "FF \r\n");

	// no trailing space, echo off should work
	EXPECT_NO_THROW({ shell.CMD_ECHO(const_cast<char*>(" OFF")); });
	// check that OFF worked properly, despite spaces
	EXPECT_FALSE(shell.echo);
	EXPECT_EQ(shell.GetOutput(), "");

	// NOTE: the expected string here is missing the leading char of the
	// input to ECHO. the first char is stripped as it's assumed it will be
	// a space, period or slash.
	EXPECT_NO_THROW({ shell.CMD_ECHO(const_cast<char*>(".    HI ")); });
	EXPECT_EQ(shell.GetOutput(), "    HI \r\n");
}

TEST_F(DosShell_CMDSTest, CMD_DELETE_IsParentDirRef)
{
	EXPECT_TRUE(is_parent_dir_ref(".."));
	EXPECT_TRUE(is_parent_dir_ref(".. "));
	EXPECT_TRUE(is_parent_dir_ref("..   "));
	EXPECT_TRUE(is_parent_dir_ref("C:\\.."));
	EXPECT_TRUE(is_parent_dir_ref("C:\\.. "));
	EXPECT_TRUE(is_parent_dir_ref("C:.."));
	EXPECT_TRUE(is_parent_dir_ref("SUB\\.."));
	EXPECT_TRUE(is_parent_dir_ref("C:\\PARENT\\CHILD\\ .."));
	EXPECT_TRUE(is_parent_dir_ref("C:\\ .."));
	EXPECT_TRUE(is_parent_dir_ref(". ."));
	EXPECT_FALSE(is_parent_dir_ref("."));
	EXPECT_FALSE(is_parent_dir_ref(""));
	EXPECT_FALSE(is_parent_dir_ref("SUBDIR"));
	EXPECT_FALSE(is_parent_dir_ref("..\\SUB"));
	EXPECT_FALSE(is_parent_dir_ref(".. \\SUB"));
	EXPECT_FALSE(is_parent_dir_ref("X.."));
	EXPECT_FALSE(is_parent_dir_ref("..."));
}

TEST_F(DosShell_CMDSTest, CMD_DELETE_JoinEntryPath)
{
	EXPECT_EQ(join_entry_path("C:\\DIR", "FILE.TXT"), "C:\\DIR\\FILE.TXT");
	EXPECT_EQ(join_entry_path("C:\\DIR\\", "FILE.TXT"),
	          "C:\\DIR\\FILE.TXT");
	EXPECT_EQ(join_entry_path("C:\\", "FILE.TXT"), "C:\\FILE.TXT");

	const std::string long_dir(63, 'A');
	const auto fits = join_entry_path("C:\\" + long_dir, "ABCDEFGH.TXT");
	EXPECT_LT(fits.size(), DOS_PATHLENGTH);

	const std::string longer_dir(64, 'A');
	const auto overflows = join_entry_path("C:\\" + longer_dir,
	                                        "ABCDEFGH.TXT");
	EXPECT_GE(overflows.size(), DOS_PATHLENGTH);
}

TEST_F(DosShell_CMDSTest, CMD_DELETE_DosRelativeLen)
{
	EXPECT_EQ(dos_relative_len("C:\\DIR\\*.*"), 8);
	EXPECT_EQ(dos_relative_len("C:\\"), 1);
	EXPECT_EQ(dos_relative_len("DIR\\*.*"), 7);
}

TEST_F(DosShell_CMDSTest, CMD_DELETE_LongDirSearchPattern)
{
	const std::string long_dir(73, 'A');
	const std::string dir_path = "C:\\" + long_dir;
	EXPECT_EQ(dir_path.size(), 76);

	const auto pattern = join_entry_path(dir_path, "*.*");
	EXPECT_EQ(pattern.size(), DOS_PATHLENGTH);
	EXPECT_LT(dos_relative_len(pattern), DOS_PATHLENGTH);

	const auto entry_path = join_entry_path(dir_path, "X");
	EXPECT_LT(entry_path.size(), DOS_PATHLENGTH);
}

TEST_F(DosShell_CMDSTest, CMD_DELETE_LongEntryPathDriveRelative)
{
	const std::string long_dir(73, 'A');
	const std::string dir_path = "C:\\" + long_dir;
	EXPECT_EQ(dir_path.size(), 76);

	const auto short_entry = join_entry_path(dir_path, "XYZ");
	EXPECT_EQ(short_entry.size(), DOS_PATHLENGTH);
	EXPECT_LT(dos_relative_len(short_entry), DOS_PATHLENGTH);

	const auto long_entry = join_entry_path(dir_path, "ABCDE");
	EXPECT_GT(long_entry.size(), DOS_PATHLENGTH);
	EXPECT_GE(dos_relative_len(long_entry), DOS_PATHLENGTH);

	const std::string longer_dir(75, 'A');
	const std::string longer_path = "C:\\" + longer_dir;
	EXPECT_EQ(longer_path.size(), 78);
	const auto over_pattern = join_entry_path(longer_path, "*.*");
	EXPECT_EQ(over_pattern.size(), 82);
	EXPECT_GE(dos_relative_len(over_pattern), DOS_PATHLENGTH);
}

TEST_F(DosShell_CMDSTest, CMD_FOR_basic)
{
	MockDosShell shell = {};

	EXPECT_CALL(shell, ExecuteShellCommand(StrEq("ECHO"), StrEq(" ONE")))
	        .Times(1)
	        .WillOnce(Return(true));
	EXPECT_CALL(shell, ExecuteShellCommand(StrEq("ECHO"), StrEq(" TWO")))
	        .Times(1)
	        .WillOnce(Return(true));
	EXPECT_NO_THROW({
		shell.CMD_FOR(const_cast<char*>(" %C IN (ONE TWO) DO ECHO %C"));
	});
}

TEST_F(DosShell_CMDSTest, CMD_FOR_delimiters)
{
	MockDosShell shell = {};

	static constexpr auto delimeters = ",;= \t";
	// TODO: C++20: Use std::format();
	const auto input = format_str("%s%%C%sIN%s(%sONE%sTWO%s)%sDO%sECHO %%C",
	                              delimeters,
	                              delimeters,
	                              delimeters,
	                              delimeters,
	                              delimeters,
	                              delimeters,
	                              delimeters,
	                              delimeters); // ):

	EXPECT_CALL(shell, ExecuteShellCommand(StrEq("ECHO"), StrEq(" ONE")))
	        .Times(1)
	        .WillOnce(Return(true));
	EXPECT_CALL(shell, ExecuteShellCommand(StrEq("ECHO"), StrEq(" TWO")))
	        .Times(1)
	        .WillOnce(Return(true));
	EXPECT_NO_THROW({ shell.CMD_FOR(const_cast<char*>(input.c_str())); });
}

TEST_F(DosShell_CMDSTest, CMD_FOR_missing_do)
{
	MockDosShell shell = {};

	EXPECT_CALL(shell, ExecuteShellCommand(_, _)).Times(0);
	EXPECT_NO_THROW({
		shell.CMD_FOR(const_cast<char*>(" %C IN (ONE TWO) ECHO %C"));
	});
}

TEST_F(DosShell_CMDSTest, CMD_FOR_missing_in)
{
	MockDosShell shell = {};

	EXPECT_CALL(shell, ExecuteShellCommand(_, _)).Times(0);
	EXPECT_NO_THROW({
		shell.CMD_FOR(const_cast<char*>(" %C (ONE TWO) DO ECHO %C"));
	});
}

TEST_F(DosShell_CMDSTest, CMD_FOR_missing_var)
{
	MockDosShell shell = {};

	EXPECT_CALL(shell, ExecuteShellCommand(_, _)).Times(0);
	EXPECT_NO_THROW({
		shell.CMD_FOR(const_cast<char*>(" IN (ONE TWO) DO ECHO %C"));
	});
}

TEST_F(DosShell_CMDSTest, CMD_FOR_missing_parens)
{
	MockDosShell shell = {};

	EXPECT_CALL(shell, ExecuteShellCommand(_, _)).Times(0);
	EXPECT_NO_THROW({
		shell.CMD_FOR(const_cast<char*>(" %C IN ONE TWO DO ECHO %C"));
	});
}

TEST_F(DosShell_CMDSTest, CMD_FOR_missing_command)
{
	MockDosShell shell = {};

	EXPECT_CALL(shell, ExecuteShellCommand(_, _)).Times(0);
	EXPECT_NO_THROW(
	        { shell.CMD_FOR(const_cast<char*>(" %C IN (ONE TWO) DO")); });
}

TEST_F(DosShell_CMDSTest, CMD_FOR_for_not_allowed)
{
	MockDosShell shell = {};

	EXPECT_CALL(shell, ExecuteShellCommand(_, _)).Times(0);
	EXPECT_NO_THROW({
		shell.CMD_FOR(const_cast<char*>(
		        " %C IN (ONE TWO) DO FOR %D IN (THREE FOUR) DO ECHO %D"));
	});
}

TEST_F(DosShell_CMDSTest, ExecuteProgram_Relative_Path_Without_Extension)
{
	VFILE_Register("AA.BAT", nullptr, 0, "");
	auto& z_drive      = Drives.at(drive_index('Z'));
	MockDosShell shell = {};

	safe_strcpy(z_drive->curdir, "SUB");
	EXPECT_TRUE(shell.ExecuteProgram("..\\AA.BAT", ""));
	EXPECT_EQ(shell.GetOutput(), "");
	EXPECT_TRUE(shell.ExecuteProgram("..\\AA", ""));
	EXPECT_EQ(shell.GetOutput(), "");

	safe_strcpy(z_drive->curdir, "SUB1\\SUB2");
	EXPECT_TRUE(shell.ExecuteProgram("..\\..\\AA", ""));
	EXPECT_EQ(shell.GetOutput(), "");

	safe_strcpy(z_drive->curdir, "");
	VFILE_Remove("AA.BAT");
}

TEST_F(DosShell_CMDSTest, ExecuteProgram_Prefers_Executable_Over_Extensionless_File)
{
	VFILE_Register("AB", nullptr, 0, "");
	VFILE_Register("AB.BAT", nullptr, 0, "");
	MockDosShell shell = {};

	EXPECT_TRUE(shell.ExecuteProgram("AB", ""));
	EXPECT_EQ(shell.GetOutput(), "");
	EXPECT_TRUE(shell.ExecuteProgram("AB.BAT", ""));
	EXPECT_EQ(shell.GetOutput(), "");

	VFILE_Remove("AB.BAT");
	VFILE_Remove("AB");
}

} // namespace
