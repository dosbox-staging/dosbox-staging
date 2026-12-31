// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_TESTS_IMAGE_COMPARE_H
#define DOSBOX_TESTS_IMAGE_COMPARE_H

// Golden-image comparison support for tests.
//
// Tests produce an image, then compare it against a checked-in reference
// PNG with ExpectMatchesReference():
//
//  - If the reference is missing, the produced image is written to the
//    expected location as the reference image AND the test fails: inspect the
//    new reference visually, then commit it. The next run will then pass.
//
//  - If the images differ beyond the tolerance, the produced image is
//    written next to the reference with an `-ACTUAL.png` suffix and the test
//    fails.
//
// Tests run with the project root as the working directory
// (gtest_discover_tests sets WORKING_DIRECTORY), so data directories are
// referenced as "tests/<name>_data/...".

#include <cstdint>
#include <string>
#include <vector>

#include "misc/std_filesystem.h"
#include "utils/rgb888.h"

struct DecodedImage {
	int width  = 0;
	int height = 0;

	// One Rgb888 per pixel, row-major, top-left origin, no row padding
	std::vector<Rgb888> data = {};
};

// Decode a PNG into a flat RGB buffer (palette expanded, alpha channel
// dropped). Returns false on failure.
//
bool decode_png(const std_fs::path& path, DecodedImage& out);

// Write the image as an 8-bit truecolour PNG. Returns false on failure.
bool encode_png(const std_fs::path& path, const DecodedImage& image);

// Compare two decoded images. Returns the fraction of pixels that differ (0.0
// = identical, 1.0 = every pixel differs). Returns 1.0 (worst) on dimension
// mismatch.
float compare_pixels(const DecodedImage& a, const DecodedImage& b);

// Compare a produced image against `expected_dir/<reference_name>.png`; see
// the comment at the top of this header for the workflow. `tolerance` is the
// accepted fraction of differing pixels (0.0f = exact match).
//
void expect_matches_reference(const DecodedImage& actual,
                              const std_fs::path& expected_dir,
                              const std::string& reference_name,
                              const float tolerance);

// Remove the `-ACTUAL.png` image a prior run left for `reference_name`, so it
// doesn't confuse inspection after a later pass. Call it from the fixture's
// `SetUp()`. Other references' images are kept, as they may belong to tests
// running in other processes.
//
void remove_stale_actual_image(const std_fs::path& expected_dir,
                               const std::string& reference_name);

#endif // DOSBOX_TESTS_IMAGE_COMPARE_H
