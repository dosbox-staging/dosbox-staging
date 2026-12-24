// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "dos/programs/xcopy.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <system_error>
#include <utility>

#include "dos/drives.h"
#include "dos/programs/mount.h"
#include "dosbox_test_fixture.h"
#include "shell/command_line.h"
#include "utils/string_utils.h"

// The exit code of the last internal program, which DOS turns into the
// ERRORLEVEL when the program terminates
extern unsigned int result_errorcode;

namespace {

namespace std_fs = std::filesystem;

class XCopyTest : public DOSBoxTestFixture {
protected:
	static std_fs::path test_file_path;

	// stdin, stdout and stderr
	static constexpr uint16_t NumStandardHandles = 3;

	void SetUp() override
	{
		DOSBoxTestFixture::SetUp();

		// Set up PSP for the program
		DOS_PSP psp(DOS_FIRST_SHELL);
		psp.MakeNew(0);
		dos.psp(DOS_FIRST_SHELL);

		// Reserve the three standard handles stdin, stdout and stderr
		// so that XCOPY doesn't take one of them. Stdin reads from NUL,
		// so that a prompt nobody expects fails the test instead of
		// waiting for a keypress forever.
		for (const auto device : {"NUL", "CON", "CON"}) {
			uint16_t handle = 0;
			DOS_OpenFile(device, OPEN_READWRITE, &handle);
		}

		// The drive manager outlives the DOS module, so drop any drives
		// left behind by other tests to keep the tests independent
		UnmountAllDrives();

		std_fs::create_directories(test_file_path);

		Mount('C', test_file_path);

		DosChangeDrive('C');
	}

	void TearDown() override
	{
		UnmountAllDrives();

		for (uint16_t handle = 0; handle < NumStandardHandles; ++handle) {
			DOS_CloseFile(handle);
		}

		// Every test starts from an empty drive
		std::error_code ec;
		std_fs::remove_all(test_file_path, ec);

		DOSBoxTestFixture::TearDown();
	}

	static void Mount(const char drive, const std_fs::path& path)
	{
		const auto args = format_str("%c \"%s\"", drive, path.string().c_str());

		auto mount = std::make_unique<MOUNT>();
		delete mount->cmd;
		mount->cmd = new CommandLine("Z:\\MOUNT.COM", args);

		ASSERT_TRUE(mount->ProcessArguments(mount->cmd).has_value());
	}

	static void UnmountAllDrives()
	{
		for (auto drive = 0; drive < DOS_DRIVES; ++drive) {
			if (!DriveManager::GetFilesystemImages(drive).empty()) {
				DriveManager::UnmountDrive(drive);
			}
		}
	}

	static std::set<std::string> ListDirectory(const std_fs::path& path)
	{
		std::set<std::string> entries = {};
		for (const auto& entry : std_fs::directory_iterator(path)) {
			auto name = entry.path().filename().string();
			if (entry.is_directory()) {
				name += '\\';
			}
			entries.insert(name);
		}
		return entries;
	}

	static void WriteFile(const std_fs::path& path, const std::string& content)
	{
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		out << content;
	}

	static std::string ReadFile(const std_fs::path& path)
	{
		std::ifstream in(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(in),
		        std::istreambuf_iterator<char>()};
	}

	static void EmptyDriveCache()
	{
		// Mounting caches the directory listings, so the files the test
		// created afterwards on the host would be invisible to DOS.
		// Drop the caches like RESCAN /A does.
		for (const auto& drive : Drives) {
			if (drive) {
				drive->EmptyCache();
			}
		}
	}

	// Runs XCOPY with the given parameters and returns its exit code
	static XCopyError XCopy(const std::string& command_params)
	{
		auto program = std::make_unique<XCOPY>();

		// Program owns its command line and deletes it on destruction,
		// so replace the one built from the DOS PSP rather than passing
		// an unowned one.
		delete program->cmd;
		program->cmd = new CommandLine("Z:\\XCOPY.EXE", command_params);

		// DOS clears the exit code before executing a program.
		result_errorcode = 0;

		program->Run();

		return static_cast<XCopyError>(result_errorcode);
	}

	static void DosChangeDrive(const char drive)
	{
		ASSERT_TRUE(DOS_SetDrive(drive_index(drive)));
	}

	static void DosChangeDirectory(const char* path)
	{
		ASSERT_TRUE(DOS_ChangeDir(path));
	}

	static void DosSetAttributes(const char* path,
	                             const FatAttributeFlags attributes)
	{
		ASSERT_TRUE(DOS_SetFileAttr(path, attributes));
	}

	static uint8_t DosGetAttributes(const char* path)
	{
		FatAttributeFlags attributes = {};
		EXPECT_TRUE(DOS_GetFileAttr(path, &attributes));
		return attributes._data;
	}

	// Date and time, packed as DOS stores them
	using Timestamp = std::pair<uint16_t, uint16_t>;

	static Timestamp DosMakeTimestamp(const uint16_t year,
	                                  const uint16_t month, const uint16_t day,
	                                  const uint16_t hour   = 0,
	                                  const uint16_t minute = 0)
	{
		return {DOS_PackDate(year, month, day),
		        DOS_PackTime(hour, minute, 0)};
	}

	static void DosSetTimestamp(const char* path, const Timestamp& timestamp)
	{
		uint16_t handle = 0;
		ASSERT_TRUE(DOS_OpenFile(path, OPEN_READWRITE, &handle));
		EXPECT_TRUE(DOS_SetFileDate(handle, timestamp.second, timestamp.first));
		DOS_CloseFile(handle);
	}

	static Timestamp DosGetTimestamp(const char* path)
	{
		Timestamp timestamp = {};
		uint16_t handle     = 0;
		if (!DOS_OpenFile(path, OPEN_READ, &handle)) {
			ADD_FAILURE() << "Cannot open " << path;
			return timestamp;
		}
		DOS_GetFileDate(handle, &timestamp.second, &timestamp.first);
		DOS_CloseFile(handle);
		return timestamp;
	}
};

// Use unique test file paths, otherwise when running tests in parallel chunks
// with the -j option (e.g. -j 16) the teardown and the setup steps of two
// chunks can overlap and cause test failures.
std_fs::path XCopyTest::test_file_path = [] {
	const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
	                         std::chrono::system_clock::now().time_since_epoch())
	                         .count();

	// Anchored to this source file's location rather than the
	// process's CWD
	return std_fs::path(__FILE__).parent_path() /
	       (std::to_string(now) + "_xcopy_test_files");
}();

TEST_F(XCopyTest, OnlySourceCopiesToCurrentDir)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	DosChangeDirectory("DST");

	const auto error = XCopy("C:\\SRC");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, BaselineCopySucceeds)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, NoArgsIsFailure)
{
	const auto error = XCopy("");

	EXPECT_EQ(error, XCopyError::Failure);
}

TEST_F(XCopyTest, ThreeOperandsIsFailure)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST EXTRA");

	EXPECT_EQ(error, XCopyError::Failure);
}

TEST_F(XCopyTest, UnknownSwitchLetterIsFailure)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST /Q");

	EXPECT_EQ(error, XCopyError::Failure);
}

TEST_F(XCopyTest, SwitchBeforeOperandsIsSupported)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("/S SRC DST");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, SemicolonDelimitsOperands)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC;DST");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, CommaDelimitsOperands)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC,DST");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, SourceDirectoryImpliesWildcard)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "B.TXT", "second");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          (std::set<std::string>{"A.TXT", "B.TXT"}));
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "B.TXT"), "second");
}

TEST_F(XCopyTest, SourceNonexistentFileIsFileNotFound)
{
	std_fs::create_directories(test_file_path / "DST");
	EmptyDriveCache();

	const auto error = XCopy("NOSUCH.XYZ DST");

	EXPECT_EQ(error, XCopyError::FileNotFound);
	EXPECT_EQ(ListDirectory(test_file_path / "DST"), std::set<std::string>{});
}

TEST_F(XCopyTest, SourceNonexistentDirectoryIsFailure)
{
	std_fs::create_directories(test_file_path / "DST");
	EmptyDriveCache();

	// The trailing slash is important otherwise XCOPY thinks it's a file
	// and produces a FileNotFound error
	const auto error = XCopy("NODIR\\ DST");

	EXPECT_EQ(error, XCopyError::Failure);
	EXPECT_EQ(ListDirectory(test_file_path / "DST"), std::set<std::string>{});
}

TEST_F(XCopyTest, SourceHiddenFileIsSkipped)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "H.TXT", "hidden");
	EmptyDriveCache();

	DosSetAttributes("C:\\SRC\\H.TXT",
	                 FatAttributeFlags::Hidden | FatAttributeFlags::Archive);

	const auto error = XCopy("SRC DST");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"A.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, SourceReadOnlyFileIsCopied)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	DosSetAttributes("C:\\SRC\\A.TXT",
	                 FatAttributeFlags::ReadOnly | FatAttributeFlags::Archive);

	const auto error = XCopy("SRC DST");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
	EXPECT_EQ(DosGetAttributes("C:\\DST\\A.TXT"), FatAttributeFlags::Archive);
}

TEST_F(XCopyTest, SourceSingleFileIsCopied)
{
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "A.TXT", "first");
	WriteFile(test_file_path / "B.TXT", "second");
	EmptyDriveCache();

	const auto error = XCopy("A.TXT DST");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"A.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, SourceDotRelativePathIsSupported)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy(".\\SRC\\A.TXT DST");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, SourceParentRelativePathIsSupported)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "A.TXT", "first");
	EmptyDriveCache();

	DosChangeDirectory("SRC");

	const auto error = XCopy("..\\A.TXT ..\\DST");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, SourceEmptyDirectoryIsFileNotFound)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST");

	EXPECT_EQ(error, XCopyError::FileNotFound);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"), std::set<std::string>{});
}

// Unlike the /a, /m and /d filters, the search itself leaves out hidden
// files, so XCOPY finds nothing at all.
TEST_F(XCopyTest, SourceOnlyHiddenFilesIsFileNotFound)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "H.TXT", "hidden");
	EmptyDriveCache();

	DosSetAttributes("C:\\SRC\\H.TXT",
	                 FatAttributeFlags::Hidden | FatAttributeFlags::Archive);

	const auto error = XCopy("SRC DST");

	EXPECT_EQ(error, XCopyError::FileNotFound);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"), std::set<std::string>{});
}

TEST_F(XCopyTest, SourceWildcardMatchingNothingIsFileNotFound)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "B.TXT", "second");
	EmptyDriveCache();

	const auto error = XCopy("SRC\\*.BAK DST");

	EXPECT_EQ(error, XCopyError::FileNotFound);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"), std::set<std::string>{});
}

TEST_F(XCopyTest, SourceInvalidDriveIsFailure)
{
	std_fs::create_directories(test_file_path / "DST");
	EmptyDriveCache();

	const auto error = XCopy("W: DST");

	EXPECT_EQ(error, XCopyError::Failure);
}

TEST_F(XCopyTest, SourceReservedDeviceIsFailure)
{
	std_fs::create_directories(test_file_path / "DST");
	EmptyDriveCache();

	const auto error = XCopy("NUL DST");

	EXPECT_EQ(error, XCopyError::Failure);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"), std::set<std::string>{});
}

TEST_F(XCopyTest, DestFolderCreatedSilently)
{
	std_fs::create_directories(test_file_path / "SRC");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	// Without the trailing slash XCOPY brings up the F/D prompt
	const auto error = XCopy("SRC NEW\\SUB\\DIR\\");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ReadFile(test_file_path / "NEW" / "SUB" / "DIR" / "A.TXT"), "first");
}

TEST_F(XCopyTest, DestFolderNotCreatedWhenNothingMatches)
{
	std_fs::create_directories(test_file_path / "SRC");
	EmptyDriveCache();

	const auto error = XCopy("SRC\\NOSUCH.* NEW\\");

	EXPECT_EQ(error, XCopyError::FileNotFound);

	EXPECT_EQ(ListDirectory(test_file_path), std::set<std::string>{"SRC\\"});
}

TEST_F(XCopyTest, DestWildcardRenamesFiles)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "B.TXT", "second");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST\\*.BAK");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          (std::set<std::string>{"A.BAK", "B.BAK"}));
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.BAK"), "first");
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "B.BAK"), "second");
}

TEST_F(XCopyTest, DestQuestionMarkTemplateKeepsCharacter)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "B.TXT", "second");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST\\?X*.*");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          (std::set<std::string>{"AX.TXT", "BX.TXT"}));
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "AX.TXT"), "first");
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "BX.TXT"), "second");
}

TEST_F(XCopyTest, NoSwitchIgnoresSubdirectories)
{
	std_fs::create_directories(test_file_path / "SRC" / "FULL");
	std_fs::create_directories(test_file_path / "SRC" / "EMPTY");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "FULL" / "B.TXT", "second");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST");

	EXPECT_EQ(error, XCopyError::NoError);
	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"A.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, SSwitchRecursesButSkipsEmptyDirectories)
{
	std_fs::create_directories(test_file_path / "SRC" / "FULL");
	std_fs::create_directories(test_file_path / "SRC" / "EMPTY");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "FULL" / "B.TXT", "second");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST /s");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          (std::set<std::string>{"A.TXT", "FULL\\"}));
	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "FULL"),
	          std::set<std::string>{"B.TXT"});

	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "FULL" / "B.TXT"), "second");
}

TEST_F(XCopyTest, ESwitchAloneImpliesS)
{
	std_fs::create_directories(test_file_path / "SRC" / "FULL");
	std_fs::create_directories(test_file_path / "SRC" / "EMPTY");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "FULL" / "B.TXT", "second");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST /e");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          (std::set<std::string>{"A.TXT", "EMPTY\\", "FULL\\"}));
	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "FULL"),
	          std::set<std::string>{"B.TXT"});
	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "EMPTY"),
	          std::set<std::string>{});

	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "FULL" / "B.TXT"), "second");
}

TEST_F(XCopyTest, SAndETogetherAreSupported)
{
	std_fs::create_directories(test_file_path / "SRC" / "FULL");
	std_fs::create_directories(test_file_path / "SRC" / "EMPTY");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "FULL" / "B.TXT", "second");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST /s /e");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          (std::set<std::string>{"A.TXT", "EMPTY\\", "FULL\\"}));
	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "FULL"),
	          std::set<std::string>{"B.TXT"});
	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "EMPTY"),
	          std::set<std::string>{});

	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "FULL" / "B.TXT"), "second");
}

TEST_F(XCopyTest, PatternAppliesAtEveryLevel)
{
	std_fs::create_directories(test_file_path / "SRC" / "SUB");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.DAT", "data");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "SUB" / "B.DAT", "data");
	WriteFile(test_file_path / "SRC" / "SUB" / "B.TXT", "second");
	EmptyDriveCache();

	const auto error = XCopy("SRC\\*.TXT DST /s");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          (std::set<std::string>{"A.TXT", "SUB\\"}));
	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "SUB"),
	          std::set<std::string>{"B.TXT"});
}

TEST_F(XCopyTest, ESwitchCreatesDirectoryEmptiedByFilter)
{
	std_fs::create_directories(test_file_path / "SRC" / "OLD");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "OLD" / "B.TXT", "second");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\A.TXT", DosMakeTimestamp(1993, 1, 19));
	DosSetTimestamp("C:\\SRC\\OLD\\B.TXT", DosMakeTimestamp(1993, 1, 1));

	const auto error = XCopy("SRC DST /e /d:01-18-1993");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          (std::set<std::string>{"A.TXT", "OLD\\"}));
	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "OLD"),
	          std::set<std::string>{});
}

TEST_F(XCopyTest, SSwitchDoesNotCreateDestWhenNothingMatches)
{
	std_fs::create_directories(test_file_path / "SRC" / "EMPTY");
	EmptyDriveCache();

	const auto error = XCopy("SRC\\*.TXT NEW\\ /s");

	EXPECT_EQ(error, XCopyError::FileNotFound);

	EXPECT_EQ(ListDirectory(test_file_path), std::set<std::string>{"SRC\\"});
}

TEST_F(XCopyTest, ESwitchCreatesDestEvenWhenNothingMatches)
{
	std_fs::create_directories(test_file_path / "SRC" / "EMPTY");
	EmptyDriveCache();

	const auto error = XCopy("SRC\\*.TXT NEW\\ /e");

	EXPECT_EQ(error, XCopyError::FileNotFound);

	EXPECT_EQ(ListDirectory(test_file_path),
	          (std::set<std::string>{"NEW\\", "SRC\\"}));
	EXPECT_EQ(ListDirectory(test_file_path / "NEW"),
	          std::set<std::string>{"EMPTY\\"});
	EXPECT_EQ(ListDirectory(test_file_path / "NEW" / "EMPTY"),
	          std::set<std::string>{});
}

TEST_F(XCopyTest, DestinationSubtreeConflictIsOverwritten)
{
	std_fs::create_directories(test_file_path / "SRC" / "SUB");
	std_fs::create_directories(test_file_path / "DST" / "SUB");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "SUB" / "B.TXT", "second");
	WriteFile(test_file_path / "SRC" / "SUB" / "OLD.TXT", "new");
	WriteFile(test_file_path / "DST" / "SUB" / "OLD.TXT", "old");
	EmptyDriveCache();

	// XCOPY silently overwrites if operating non-interactively
	const auto error = XCopy("SRC DST /s");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          (std::set<std::string>{"A.TXT", "SUB\\"}));
	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "SUB"),
	          (std::set<std::string>{"B.TXT", "OLD.TXT"}));

	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "SUB" / "B.TXT"), "second");
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "SUB" / "OLD.TXT"), "new");
}

TEST_F(XCopyTest, DestinationDoesNotInheritReadOnly)
{
	constexpr auto ReadOnlyArchive = FatAttributeFlags::ReadOnly |
	                                 FatAttributeFlags::Archive;

	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	DosSetAttributes("C:\\SRC\\A.TXT", ReadOnlyArchive);

	const auto error = XCopy("SRC DST");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"A.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
	EXPECT_EQ(DosGetAttributes("C:\\DST\\A.TXT"), FatAttributeFlags::Archive);
}

TEST_F(XCopyTest, TimestampsArePreservedAcrossRecursion)
{
	const auto timestamp = DosMakeTimestamp(1987, 6, 5);

	std_fs::create_directories(test_file_path / "SRC" / "SUB");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "SUB" / "B.TXT", "second");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\SUB\\B.TXT", timestamp);

	const auto error = XCopy("SRC DST /s");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "SUB"),
	          std::set<std::string>{"B.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "SUB" / "B.TXT"), "second");
	EXPECT_EQ(DosGetTimestamp("C:\\DST\\SUB\\B.TXT"), timestamp);
}

TEST_F(XCopyTest, ReadOnlyDestinationFileIsFailure)
{
	constexpr auto ReadOnlyArchive = FatAttributeFlags::ReadOnly |
	                                 FatAttributeFlags::Archive;

	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "new");
	WriteFile(test_file_path / "DST" / "A.TXT", "old");
	EmptyDriveCache();

	DosSetAttributes("C:\\DST\\A.TXT", ReadOnlyArchive);

	const auto error = XCopy("SRC DST /s");

	EXPECT_EQ(error, XCopyError::Failure);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"A.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "old");
	// Does not clear read only on failure
	EXPECT_EQ(DosGetAttributes("C:\\DST\\A.TXT"), ReadOnlyArchive);
}

TEST_F(XCopyTest, CyclicSelfCopyWithSSwitchIsFailure)
{
	std_fs::create_directories(test_file_path / "SRC");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC SRC /s");

	EXPECT_EQ(error, XCopyError::Failure);
	// Check that SRC is preserved
	EXPECT_EQ(ListDirectory(test_file_path / "SRC"),
	          std::set<std::string>{"A.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "SRC" / "A.TXT"), "first");
}

TEST_F(XCopyTest, CyclicCopyToCurrentDirWithSSwitchIsFailure)
{
	WriteFile(test_file_path / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("*.* . /s");

	EXPECT_EQ(error, XCopyError::Failure);
}

TEST_F(XCopyTest, DestinationBelowSourceWithoutSSwitchIsSupported)
{
	std_fs::create_directories(test_file_path / "SRC" / "SUB");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC SRC\\SUB");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "SRC" / "SUB"),
	          std::set<std::string>{"A.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "SRC" / "SUB" / "A.TXT"), "first");
}

TEST_F(XCopyTest, DestinationBelowSourceWithSSwitchIsFailure)
{
	std_fs::create_directories(test_file_path / "SRC" / "SUB");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC SRC\\SUB /s");

	EXPECT_EQ(error, XCopyError::Failure);

	EXPECT_EQ(ListDirectory(test_file_path / "SRC" / "SUB"),
	          std::set<std::string>{});
}

TEST_F(XCopyTest, InvalidDriveAsDestinationIsFailure)
{
	std_fs::create_directories(test_file_path / "SRC");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC W: /s");

	EXPECT_EQ(error, XCopyError::Failure);
}

TEST_F(XCopyTest, ASwitchCopiesOnlyArchiveSetFiles)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "N.TXT", "second");
	EmptyDriveCache();

	DosSetAttributes("C:\\SRC\\A.TXT", FatAttributeFlags::Archive);
	DosSetAttributes("C:\\SRC\\N.TXT", {});

	const auto error = XCopy("SRC DST /a");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"A.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, MSwitchClearsTheArchiveBit)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	DosSetAttributes("C:\\SRC\\A.TXT", FatAttributeFlags::Archive);

	const auto error = XCopy("SRC DST /m");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(DosGetAttributes("C:\\SRC\\A.TXT"), 0);
}

TEST_F(XCopyTest, MAndATogetherAreSupported)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	WriteFile(test_file_path / "SRC" / "M.TXT", "second");
	EmptyDriveCache();

	DosSetAttributes("C:\\SRC\\A.TXT", FatAttributeFlags::Archive);
	DosSetAttributes("C:\\SRC\\M.TXT", {});

	const auto error = XCopy("SRC DST /m /a");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"A.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
	EXPECT_EQ(DosGetAttributes("C:\\SRC\\A.TXT"), 0);
}

// XCOPY returns file not found only when it finds nothing in the source, not
// when it finds something and filters it.
TEST_F(XCopyTest, MSwitchSelectingNothingIsNoError)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "N.TXT", "second");
	EmptyDriveCache();

	DosSetAttributes("C:\\SRC\\N.TXT", {});

	const auto error = XCopy("SRC DST /m");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"), std::set<std::string>{});
}

TEST_F(XCopyTest, ASwitchSelectingNothingIsNoError)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "N.TXT", "second");
	EmptyDriveCache();

	DosSetAttributes("C:\\SRC\\N.TXT", {});

	const auto error = XCopy("SRC DST /a");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"), std::set<std::string>{});
}

TEST_F(XCopyTest, DSwitchIncludesTheBoundaryDate)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\A.TXT", DosMakeTimestamp(1993, 1, 18));

	const auto error = XCopy("SRC DST /d:01-18-1993");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"A.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "A.TXT"), "first");
}

TEST_F(XCopyTest, DSwitchExcludesAnEarlierDate)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "NEW.TXT", "second");
	WriteFile(test_file_path / "SRC" / "OLD.TXT", "first");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\NEW.TXT", DosMakeTimestamp(1993, 1, 19));
	DosSetTimestamp("C:\\SRC\\OLD.TXT", DosMakeTimestamp(1993, 1, 17));

	const auto error = XCopy("SRC DST /d:01-18-1993");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"NEW.TXT"});
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "NEW.TXT"), "second");
}

TEST_F(XCopyTest, DSwitchExcludingEverythingIsNoError)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\A.TXT", DosMakeTimestamp(1993, 1, 18));

	const auto error = XCopy("SRC DST /d:01-01-2030");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"), std::set<std::string>{});
}

TEST_F(XCopyTest, MAndDAndESwitchesCombined)
{
	std_fs::create_directories(test_file_path / "SRC" / "SUB");
	std_fs::create_directories(test_file_path / "SRC" / "OLD");
	std_fs::create_directories(test_file_path / "SRC" / "EMPTY");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "ANEW.TXT", "first");
	WriteFile(test_file_path / "SRC" / "AOLD.TXT", "second");
	WriteFile(test_file_path / "SRC" / "NNEW.TXT", "third");
	WriteFile(test_file_path / "SRC" / "SUB" / "ANEW.TXT", "fourth");
	WriteFile(test_file_path / "SRC" / "OLD" / "AOLD.TXT", "fifth");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\ANEW.TXT", DosMakeTimestamp(1993, 1, 19));
	DosSetTimestamp("C:\\SRC\\AOLD.TXT", DosMakeTimestamp(1993, 1, 1));
	DosSetTimestamp("C:\\SRC\\NNEW.TXT", DosMakeTimestamp(1993, 1, 19));
	DosSetTimestamp("C:\\SRC\\SUB\\ANEW.TXT", DosMakeTimestamp(1993, 1, 19));
	DosSetTimestamp("C:\\SRC\\OLD\\AOLD.TXT", DosMakeTimestamp(1993, 1, 1));

	DosSetAttributes("C:\\SRC\\ANEW.TXT", FatAttributeFlags::Archive);
	DosSetAttributes("C:\\SRC\\AOLD.TXT", FatAttributeFlags::Archive);
	DosSetAttributes("C:\\SRC\\NNEW.TXT", {});
	DosSetAttributes("C:\\SRC\\SUB\\ANEW.TXT", FatAttributeFlags::Archive);
	DosSetAttributes("C:\\SRC\\OLD\\AOLD.TXT", FatAttributeFlags::Archive);

	const auto error = XCopy("SRC DST /m /d:01-18-1993 /e");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          (std::set<std::string>{"ANEW.TXT", "EMPTY\\", "OLD\\", "SUB\\"}));
	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "SUB"),
	          std::set<std::string>{"ANEW.TXT"});
	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "OLD"),
	          std::set<std::string>{});
	EXPECT_EQ(ListDirectory(test_file_path / "DST" / "EMPTY"),
	          std::set<std::string>{});

	EXPECT_EQ(ReadFile(test_file_path / "DST" / "ANEW.TXT"), "first");
	EXPECT_EQ(ReadFile(test_file_path / "DST" / "SUB" / "ANEW.TXT"), "fourth");

	// Only the files that were copied lose the archive bit
	EXPECT_EQ(DosGetAttributes("C:\\SRC\\ANEW.TXT"), 0);
	EXPECT_EQ(DosGetAttributes("C:\\SRC\\SUB\\ANEW.TXT"), 0);
	EXPECT_EQ(DosGetAttributes("C:\\SRC\\AOLD.TXT"), FatAttributeFlags::Archive);
	EXPECT_EQ(DosGetAttributes("C:\\SRC\\OLD\\AOLD.TXT"),
	          FatAttributeFlags::Archive);
}

TEST_F(XCopyTest, DSwitchAcceptsSlashSeparator)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\A.TXT", DosMakeTimestamp(1993, 1, 18));

	const auto error = XCopy("SRC DST /d:01/18/93");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"A.TXT"});
}

TEST_F(XCopyTest, DSwitchAcceptsDotSeparator)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\A.TXT", DosMakeTimestamp(1993, 1, 18));

	const auto error = XCopy("SRC DST /d:01.18.93");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"A.TXT"});
}

TEST_F(XCopyTest, DSwitchAcceptsDashSeparator)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\A.TXT", DosMakeTimestamp(1993, 1, 18));

	const auto error = XCopy("SRC DST /d:01-18-93");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"A.TXT"});
}

TEST_F(XCopyTest, DSwitchTwoDigitYear80Is1980)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "NEW.TXT", "second");
	WriteFile(test_file_path / "SRC" / "OLD.TXT", "first");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\NEW.TXT", DosMakeTimestamp(1980, 6, 1));
	DosSetTimestamp("C:\\SRC\\OLD.TXT", DosMakeTimestamp(1980, 1, 1));

	const auto error = XCopy("SRC DST /d:06-01-80");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"NEW.TXT"});
}

TEST_F(XCopyTest, DSwitchTwoDigitYear95Is1995)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "NEW.TXT", "second");
	WriteFile(test_file_path / "SRC" / "OLD.TXT", "first");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\NEW.TXT", DosMakeTimestamp(1995, 1, 1));
	DosSetTimestamp("C:\\SRC\\OLD.TXT", DosMakeTimestamp(1994, 12, 31));

	const auto error = XCopy("SRC DST /d:01-01-95");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"NEW.TXT"});
}

TEST_F(XCopyTest, DSwitchTwoDigitYear79Is2079)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "NEW.TXT", "second");
	WriteFile(test_file_path / "SRC" / "OLD.TXT", "first");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\NEW.TXT", DosMakeTimestamp(2079, 1, 1));
	DosSetTimestamp("C:\\SRC\\OLD.TXT", DosMakeTimestamp(2078, 12, 31));

	const auto error = XCopy("SRC DST /d:01-01-79");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"NEW.TXT"});
}

TEST_F(XCopyTest, DSwitchTwoDigitYear05Is2005)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "NEW.TXT", "second");
	WriteFile(test_file_path / "SRC" / "OLD.TXT", "first");
	EmptyDriveCache();

	DosSetTimestamp("C:\\SRC\\NEW.TXT", DosMakeTimestamp(2005, 1, 1));
	DosSetTimestamp("C:\\SRC\\OLD.TXT", DosMakeTimestamp(2004, 12, 31));

	const auto error = XCopy("SRC DST /d:01-01-05");

	EXPECT_EQ(error, XCopyError::NoError);

	EXPECT_EQ(ListDirectory(test_file_path / "DST"),
	          std::set<std::string>{"NEW.TXT"});
}

TEST_F(XCopyTest, DSwitchWithoutValueIsFailure)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST /d");

	EXPECT_EQ(error, XCopyError::Failure);
}

TEST_F(XCopyTest, DSwitchWithEmptyValueIsFailure)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST /d:");

	EXPECT_EQ(error, XCopyError::Failure);
}

TEST_F(XCopyTest, DSwitchWithInvalidDateIsFailure)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST /d:99-99-99");

	EXPECT_EQ(error, XCopyError::Failure);
}

TEST_F(XCopyTest, DSwitchYear1979IsFailure)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST /d:01-01-1979");

	EXPECT_EQ(error, XCopyError::Failure);
}

TEST_F(XCopyTest, DSwitchYear2100IsFailure)
{
	std_fs::create_directories(test_file_path / "SRC");
	std_fs::create_directories(test_file_path / "DST");
	WriteFile(test_file_path / "SRC" / "A.TXT", "first");
	EmptyDriveCache();

	const auto error = XCopy("SRC DST /d:01-01-2100");

	EXPECT_EQ(error, XCopyError::Failure);
}

} // namespace
