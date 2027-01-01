// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "dos/dos_system.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#if defined(WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#include "dos/dos.h"
#include "dosbox_test_fixture.h"
#include "misc/cross.h"

namespace {

namespace std_fs = std::filesystem;

int get_process_id()
{
#if defined(WIN32)
	return _getpid();
#else
	return getpid();
#endif
}

class DriveCacheTest : public DOSBoxTestFixture {
protected:
	// Unique per run, so parallel test runs don't clash. The timestamp
	// alone is not enough; the system clock might only have microsecond
	// resolution (e.g., on macOS).
	std_fs::path test_dir =
	        std_fs::path(__FILE__).parent_path() /
	        (std::to_string(
	                 std::chrono::system_clock::now().time_since_epoch().count()) +
	         "_" + std::to_string(get_process_id()) + "_drive_cache_test_files");

	void SetUp() override
	{
		DOSBoxTestFixture::SetUp();
		std_fs::create_directories(test_dir);
	}

	void TearDown() override
	{
		std_fs::remove_all(test_dir);
		DOSBoxTestFixture::TearDown();
	}

	void CreateHostFile(const std::string& name) const
	{
		std::ofstream file(test_dir / name);
	}

	std::string GetShortName(DOS_Drive_Cache& cache, const std::string& name) const
	{
		const auto full_path = (test_dir / name).string();

		char short_name[DOS_NAMELENGTH_ASCII] = {};
		if (!cache.GetShortName(full_path.c_str(), short_name)) {
			return "<not found>";
		}
		return short_name;
	}

	std::string BasePath() const
	{
		return test_dir.string() + CROSS_FILESPLIT;
	}

	// Short name of a host file that is alone in its directory
	std::string ShortNameOf(const std::string& name)
	{
		std_fs::remove_all(test_dir);
		std_fs::create_directories(test_dir);
		CreateHostFile(name);

		DOS_Drive_Cache cache(BasePath().c_str());
		return GetShortName(cache, name);
	}

	void ExpectDistinctShortNames(const std::vector<std::string>& names)
	{
		for (const auto& name : names) {
			CreateHostFile(name);
		}

		DOS_Drive_Cache cache(BasePath().c_str());

		std::set<std::string> short_names = {};
		for (const auto& name : names) {
			const auto short_name = GetShortName(cache, name);
			EXPECT_TRUE(short_name.starts_with("A_B~"))
			        << name << " -> " << short_name;
			short_names.insert(short_name);
		}
		EXPECT_EQ(short_names.size(), names.size());
	}
};

TEST_F(DriveCacheTest, LegalNamesAreKept)
{
	EXPECT_EQ(ShortNameOf("readme.txt"), "README.TXT");
	EXPECT_EQ(ShortNameOf("game"), "GAME");
	EXPECT_EQ(ShortNameOf("a_b"), "A_B");
}

// Examples from Windows 98, see issue #5159
TEST_F(DriveCacheTest, IllegalCharsBecomeUnderscores)
{
	EXPECT_EQ(ShortNameOf("test[[m"), "TEST__~1");
	EXPECT_EQ(ShortNameOf("te[st me"), "TE_STM~1");
	EXPECT_EQ(ShortNameOf("t["), "T_~1");
	EXPECT_EQ(ShortNameOf("Test.M[]"), "TEST~1.M__");
	EXPECT_EQ(ShortNameOf("t+"), "T_~1");
}

TEST_F(DriveCacheTest, SpacesAreStillRemoved)
{
	EXPECT_EQ(ShortNameOf("test me"), "TESTME~1");
}

TEST_F(DriveCacheTest, IllegalCharInExtensionOnly)
{
	EXPECT_EQ(ShortNameOf("a.b+"), "A~1.B_");
}

// Names that differ only in their illegal characters must not collide
TEST_F(DriveCacheTest, NamesDifferingOnlyInIllegalCharsStayDistinct)
{
	ExpectDistinctShortNames({"a,b", "a;b", "a=b", "a[b", "a]b", "a+b"});
}

#if !defined(WIN32)
// Some of these characters aren't allowed in Windows file names
TEST_F(DriveCacheTest, AllIllegalCharsStayDistinct)
{
	ExpectDistinctShortNames(
	        {"a,b", "a;b", "a=b", "a[b", "a]b", "a+b", "a\"b", "a*b", "a:b", "a<b", "a>b", "a|b"});
}
#endif

// From ~10 onwards, the short names no longer sort in numeric order
TEST_F(DriveCacheTest, TenOrMoreSimilarNamesStayDistinct)
{
	std::vector<std::string> names = {};
	for (auto num_spaces = 1; num_spaces <= 12; ++num_spaces) {
		names.emplace_back("a" + std::string(num_spaces, ' ') + "b");
	}
	for (const auto& name : names) {
		CreateHostFile(name);
	}

	DOS_Drive_Cache cache(BasePath().c_str());

	std::set<std::string> short_names = {};
	for (const auto& name : names) {
		short_names.insert(GetShortName(cache, name));
	}
	EXPECT_EQ(short_names.size(), names.size());
}

// A host name can look exactly like a generated short name
TEST_F(DriveCacheTest, ShortNameDoesNotReuseLiteralHostName)
{
	ExpectDistinctShortNames({"a_b~1", "a[b"});
}

} // namespace
