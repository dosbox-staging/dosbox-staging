// SPDX-FileCopyrightText:  2027-2027 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "temp_dir.h"

#include <random>
#include <stdexcept>
#include <system_error>

TempDir::TempDir(const std::string& suffix)
{
	// Anchored to this source file's location rather than the process's
	// working directory
	const auto tests_dir = std_fs::path(__FILE__).parent_path().parent_path();

	std::random_device random = {};

	constexpr auto MaxAttempts = 100;

	for (auto i = 0; i < MaxAttempts; ++i) {
		const auto candidate = tests_dir /
		                       (std::to_string(random()) + "_" + suffix);

		// Only returns true if this call has created the directory, so
		// two processes can never end up using the same one, even if
		// they pick the same name. Throws on errors.
		if (std_fs::create_directory(candidate)) {
			path = candidate;
			return;
		}
	}
	throw std::runtime_error("Could not create a unique temporary directory");
}

TempDir::~TempDir()
{
	std::error_code ec = {};
	std_fs::remove_all(path, ec);
}
