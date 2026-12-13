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
#include <string>
#include <system_error>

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

} // namespace
