// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "image_compare.h"

#include <cstdio>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>
#include <png.h>

#include "utils/string_utils.h"

// Reads the image from `fp` into `raw` as 8-bit RGB or RGBA rows. Returns
// false on any libpng error.
//
// libpng reports errors by jumping back to the setjmp() below (longjmp),
// which skips destructors and leaves locals changed since the setjmp()
// with indeterminate values. So the buffers belong to the caller, and this
// function must not declare any objects that need destroying.
static bool read_png_rows(png_structp png_ptr, png_infop info_ptr, FILE* fp,
                          std::vector<uint8_t>& raw,
                          std::vector<png_bytep>& rows, png_uint_32& width,
                          png_uint_32& height, png_byte& channels)
{
	if (setjmp(png_jmpbuf(png_ptr))) {
		return false;
	}

	png_init_io(png_ptr, fp);

	// Read the PNG header chunks so we know the dimensions and format.
	png_read_info(png_ptr, info_ptr);

	width  = png_get_image_width(png_ptr, info_ptr);
	height = png_get_image_height(png_ptr, info_ptr);

	// Ask libpng to convert palette and greyscale images to RGB, expand
	// compact formats to 8 bits per channel, and scale 16-bit samples
	// down to 8 bits. The update call applies these settings, so the
	// channel and row size queries below are correct.
	png_set_palette_to_rgb(png_ptr);
	png_set_expand(png_ptr);
	png_set_scale_16(png_ptr);
	png_set_gray_to_rgb(png_ptr);
	png_read_update_info(png_ptr, info_ptr);

	// Expect 3 (RGB) or 4 (RGBA).
	constexpr auto NumRgbChannels = 3;

	channels = png_get_channels(png_ptr, info_ptr);

	if (channels < NumRgbChannels) {
		return false;
	}

	const auto row_bytes = png_get_rowbytes(png_ptr, info_ptr);

	// Decode into one contiguous buffer, with a table of per-row pointers
	// into it, which is what png_read_image() wants.
	raw.resize(row_bytes * height);
	rows.resize(height);

	for (size_t i = 0; i < height; ++i) {
		rows[i] = raw.data() + i * row_bytes;
	}

	png_read_image(png_ptr, rows.data());

	return true;
}

bool decode_png(const std_fs::path& path, DecodedImage& out)
{
	FILE* fp = fopen(path.string().c_str(), "rb");
	if (!fp) {
		return false;
	}

	// No custom error context, and libpng's default error and warning
	// handlers.
	constexpr png_voidp NoErrorContext               = nullptr;
	constexpr png_error_ptr UseDefaultErrorHandler   = nullptr;
	constexpr png_error_ptr UseDefaultWarningHandler = nullptr;

	// libpng needs a read struct (decoder state) and an info struct
	// (image metadata). Every exit below must destroy them and close
	// the file.
	png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING,
	                                             NoErrorContext,
	                                             UseDefaultErrorHandler,
	                                             UseDefaultWarningHandler);
	if (!png_ptr) {
		fclose(fp);
		return false;
	}

	// No info struct, or no "end" info struct, to destroy along with the
	// main struct.
	constexpr png_infopp NoInfoStruct    = nullptr;
	constexpr png_infopp NoEndInfoStruct = nullptr;

	png_infop info_ptr = png_create_info_struct(png_ptr);

	if (!info_ptr) {
		png_destroy_read_struct(&png_ptr, NoInfoStruct, NoEndInfoStruct);
		fclose(fp);
		return false;
	}

	std::vector<uint8_t> raw    = {};
	std::vector<png_bytep> rows = {};

	png_uint_32 width  = 0;
	png_uint_32 height = 0;
	png_byte channels  = 0;

	const auto was_read = read_png_rows(
	        png_ptr, info_ptr, fp, raw, rows, width, height, channels);

	png_destroy_read_struct(&png_ptr, &info_ptr, NoEndInfoStruct);
	fclose(fp);

	if (!was_read) {
		return false;
	}

	// Convert to Rgb888 pixels (drop alpha if present).
	out.width  = static_cast<int>(width);
	out.height = static_cast<int>(height);

	const auto pixel_count = static_cast<size_t>(width) * height;

	out.data.resize(pixel_count);

	// `raw` has `channels` bytes per pixel, so step by that. Only the
	// r, g, b bytes are used; a fourth (alpha) is ignored.
	//
	// Byte positions of each colour within an RGB(A) pixel as laid out by
	// libpng
	constexpr auto RedIndex   = 0;
	constexpr auto GreenIndex = 1;
	constexpr auto BlueIndex  = 2;

	for (size_t i = 0; i < pixel_count; ++i) {
		out.data[i] = Rgb888(raw[i * channels + RedIndex],
		                     raw[i * channels + GreenIndex],
		                     raw[i * channels + BlueIndex]);
	}

	return true;
}

bool encode_png(const std_fs::path& path, const DecodedImage& image)
{
	// The row writer below hands rows of Rgb888 straight to libpng, so it
	// must be exactly three tightly packed bytes (r, g, b).
	constexpr auto NumRgbChannels = 3;
	static_assert(sizeof(Rgb888) == NumRgbChannels);

	// Reject empty images and buffers whose size doesn't match the
	// stated dimensions.
	if (image.width <= 0 || image.height <= 0 ||
	    image.data.size() != static_cast<size_t>(image.width) * image.height) {
		return false;
	}

	FILE* fp = fopen(path.string().c_str(), "wb");
	if (!fp) {
		return false;
	}

	// Same setup as decode_png(), but with write structs.
	// Same as in decode_png().
	constexpr png_voidp NoErrorContext               = nullptr;
	constexpr png_error_ptr UseDefaultErrorHandler   = nullptr;
	constexpr png_error_ptr UseDefaultWarningHandler = nullptr;

	png_structp png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING,
	                                              NoErrorContext,
	                                              UseDefaultErrorHandler,
	                                              UseDefaultWarningHandler);
	if (!png_ptr) {
		fclose(fp);
		return false;
	}

	// No info struct to destroy along with the main struct.
	constexpr png_infopp NoInfoStruct = nullptr;

	png_infop info_ptr = png_create_info_struct(png_ptr);
	if (!info_ptr) {
		png_destroy_write_struct(&png_ptr, NoInfoStruct);
		fclose(fp);
		return false;
	}

	// libpng jumps back here on any error (see read_png_rows()).
	if (setjmp(png_jmpbuf(png_ptr))) {
		png_destroy_write_struct(&png_ptr, &info_ptr);
		fclose(fp);
		return false;
	}

	png_init_io(png_ptr, fp);

	// Describe the output: 8 bits per channel, RGB, no alpha, no
	// interlacing, default compression and filtering.

	// Output PNGs are 8-bit truecolour
	constexpr auto BitsPerChannel = 8;

	png_set_IHDR(png_ptr,
	             info_ptr,
	             static_cast<png_uint_32>(image.width),
	             static_cast<png_uint_32>(image.height),
	             BitsPerChannel,
	             PNG_COLOR_TYPE_RGB,
	             PNG_INTERLACE_NONE,
	             PNG_COMPRESSION_TYPE_DEFAULT,
	             PNG_FILTER_TYPE_DEFAULT);

	png_write_info(png_ptr, info_ptr);

	// Write one row at a time. An Rgb888 is three packed bytes (checked by
	// the static_assert above), so a row of Rgb888 is
	// already the byte layout libpng expects and needs no copying.
	//
	for (int y = 0; y < image.height; ++y) {
		const auto* row = image.data.data() +
		                  static_cast<size_t>(y) * image.width;

		png_write_row(png_ptr, reinterpret_cast<png_const_bytep>(row));
	}

	png_write_end(png_ptr, info_ptr);
	png_destroy_write_struct(&png_ptr, &info_ptr);
	fclose(fp);

	return true;
}

float compare_pixels(const DecodedImage& a, const DecodedImage& b)
{
	// compare_pixels() result for images of different sizes: treated as
	// every pixel differing.
	//
	constexpr auto AllPixelsDiffer = 1.0f;

	// Images of different sizes can't be compared pixel by pixel, so
	// report them as completely different.
	//
	if (a.width != b.width || a.height != b.height) {
		return AllPixelsDiffer;
	}

	size_t diff_pixels = 0;

	const auto pixel_count = static_cast<size_t>(a.width) * a.height;

	// A pixel counts as different if any of its r, g, b values differ.
	// The difference size doesn't matter, so this is a count of
	// differing pixels, not a measure of how far off they are.
	//
	for (size_t i = 0; i < pixel_count; ++i) {
		if (!(a.data[i] == b.data[i])) {
			++diff_pixels;
		}
	}

	return static_cast<float>(diff_pixels) / pixel_count;
}

void expect_matches_reference(const DecodedImage& actual,
                              const std_fs::path& expected_dir,
                              const std::string& reference_name, const float tolerance)
{
	// Reference image naming
	constexpr auto ReferenceExtension = ".png";
	constexpr auto ActualSuffix       = "-ACTUAL.png";

	// ANSI escape codes to print failure messages in red
	constexpr auto FgRed = "\033[31m";
	constexpr auto Reset = "\033[0m";

	const auto ref_path = expected_dir / (reference_name + ReferenceExtension);

	// No reference yet: save the produced image as the new reference and
	// fail, so a person looks at it before it's committed. The next run
	// finds the file and compares against it.
	//
	std::error_code ec;

	if (!std_fs::exists(ref_path, ec)) {
		std_fs::create_directories(ref_path.parent_path(), ec);

		ASSERT_TRUE(encode_png(ref_path, actual));

		SCOPED_TRACE(format_str("%sreference PNG missing — wrote new candidate to %s%s",
		                        FgRed,
		                        ref_path.string().c_str(),
		                        Reset));

		FAIL();
		return;
	}

	DecodedImage reference = {};

	ASSERT_TRUE(decode_png(ref_path, reference))
	        << "failed to decode reference PNG " << ref_path.string();

	const auto diff = compare_pixels(actual, reference);

	// Attached to any failure reported below, to show the measured
	// difference next to the allowed one.
	//
	constexpr auto PercentScale = 100.0f;

	SCOPED_TRACE(format_str("reference=%s diff=%.4f%% tolerance=%.4f%%",
	                        reference_name.c_str(),
	                        diff * PercentScale,
	                        tolerance * PercentScale));

	// Too different: save the produced image beside the reference, with
	// an "-ACTUAL.png" suffix, so the two can be opened and compared.
	//
	if (diff > tolerance) {
		const auto actual_path = ref_path.parent_path() /
		                         (ref_path.filename().string() + ActualSuffix);

		ASSERT_TRUE(encode_png(actual_path, actual));

		SCOPED_TRACE(format_str("%sexpected and actual images differ — wrote actual to %s%s",
		                        FgRed,
		                        actual_path.string().c_str(),
		                        Reset));

		FAIL();
		return;
	}

	// Within tolerance: record a passing assertion.
	EXPECT_LE(diff, tolerance);
}

void remove_stale_actual_images(const std_fs::path& expected_dir)
{
	// Nothing to clean up if the directory doesn't exist yet.
	std::error_code ec;
	if (!std_fs::is_directory(expected_dir, ec)) {
		return;
	}

	// Reference image naming
	constexpr auto ActualSuffix = "-ACTUAL.png";

	// Delete leftover "-ACTUAL.png" files from earlier failing runs.
	for (const auto& entry : std_fs::directory_iterator(expected_dir, ec)) {
		if (!entry.is_regular_file()) {
			continue;
		}
		if (entry.path().filename().string().ends_with(ActualSuffix)) {
			std_fs::remove(entry.path(), ec);
		}
	}
}
