// SPDX-FileCopyrightText:  2027-2027 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_TESTS_TEMP_DIR_H
#define DOSBOX_TESTS_TEMP_DIR_H

#include <string>

#include "misc/std_filesystem.h"

// Creates a uniquely named temporary directory under `tests/`, and deletes it
// with all its contents when the object is destroyed.
//
// CTest runs every test in its own process, potentially in parallel, so tests
// must never share a directory they write to or delete. Make this a non-static
// member of the test fixture to give every test its own directory.
//
class TempDir {
public:
	// The name of the directory will be `<random>_<suffix>`. Throws an
	// exception if the directory can't be created.
	explicit TempDir(const std::string& suffix);
	~TempDir();

	TempDir(const TempDir&)            = delete;
	TempDir& operator=(const TempDir&) = delete;

	// Absolute path of the directory
	const std_fs::path& GetPath() const
	{
		return path;
	}

private:
	std_fs::path path = {};
};

#endif // DOSBOX_TESTS_TEMP_DIR_H
