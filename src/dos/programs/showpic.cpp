// SPDX-FileCopyrightText:  2025-2025 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "showpic.h"

#include <algorithm>
#include <array>
#include <climits>
#include <iterator>
#include <optional>
#include <vector>

#include "cpu/callback.h"
#include "dos/dos.h"
#include "dos/dos_windows.h"
#include "dos/drives.h"
#include "hardware/memory.h"
#include "hardware/pic.h"
#include "hardware/port.h"
#include "hardware/timer.h"
#include "hardware/video/vga.h"
#include "ints/int10.h"
#include "misc/dos_rwops.h"
#include "more_output.h"
#include "utils/checks.h"
#include "utils/rgb666.h"
#include "utils/rgb888.h"

#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>

CHECK_NARROWING();

using Showpic::CgaColorSet;
using Showpic::CgaPalette;

// SDL3 provides palette values as 24-bit RGB, but the VGA DAC and the emulated
// EGA & CGA colours are 18-bit (6-bit per channel)
static Rgb666 to_rgb666(const SDL_Color color)
{
	return Rgb666::FromRgb888({color.r, color.g, color.b});
}

static void set_vga_palette(const SDL_Palette& palette)
{
	// Ensure the 4 CGA colours are mapped to the first 4 VGA palette
	// indices and the 16 EGA colours to the first 16 indices
	for (uint8_t i = 0; i < NumCgaColors; ++i) {
		INT10_SetSinglePaletteRegister(i, i);
	}

	for (auto i = 0; i < palette.ncolors; ++i) {
		const auto rgb666 = to_rgb666(palette.colors[i]);

		INT10_SetSingleDACRegister(check_cast<uint8_t>(i),
		                           rgb666.red,
		                           rgb666.green,
		                           rgb666.blue);
	}
}

static int get_color_distance(const Rgb666 a, const Rgb666 b)
{
	const auto red_diff   = a.red - b.red;
	const auto green_diff = a.green - b.green;
	const auto blue_diff  = a.blue - b.blue;

	return red_diff * red_diff + green_diff * green_diff + blue_diff * blue_diff;
}

int Showpic::FindClosestColor(std::span<const Rgb666> colors, const Rgb666 color)
{
	assert(!colors.empty());

	const auto closest = std::ranges::min_element(colors, {}, [&](const Rgb666 c) {
		return get_color_distance(c, color);
	});
	return check_cast<int>(std::distance(colors.begin(), closest));
}

// The colours the EGA palette register values select. The 200-line modes drive
// the monitor in CGA-compatible mode where only 16 of the 64 colours are
// distinct.
static const std::vector<Rgb666>& get_ega_colors(const VideoModeBlock& video_mode)
{
	return (video_mode.sheight == 200) ? palette.cga64 : palette.ega;
}

// Sets the palette registers to the colours closest to the first 16 colours
// of the image
static void set_ega_palette(const SDL_Palette& image_palette,
                            const VideoModeBlock& video_mode)
{
	const auto& ega_colors = get_ega_colors(video_mode);
	const auto num_colors  = std::min(image_palette.ncolors, NumCgaColors);

	for (auto i = 0; i < num_colors; ++i) {
		const auto color = to_rgb666(image_palette.colors[i]);
		const auto ega_color = Showpic::FindClosestColor(ega_colors, color);

		INT10_SetSinglePaletteRegister(check_cast<uint8_t>(i),
		                               check_cast<uint8_t>(ega_color));
	}
}

CgaPalette Showpic::FindClosestCgaPalette(std::span<const Rgb666> image_colors,
                                          std::span<const Rgb666> cga_colors)
{
	assert(cga_colors.size() == NumCgaColors);

	struct ColorSet {
		CgaColorSet color_set = {};

		// Indices of the normal intensity CGA colours; the bright
		// colours come 8 indices later
		std::array<size_t, 3> color_indices = {};
	};

	// The BIOS default comes first so it wins ties
	constexpr std::array ColorSets = {
	        ColorSet{CgaColorSet::CyanMagentaWhite, {3, 5, 7}},
	        ColorSet{  CgaColorSet::GreenRedYellow, {2, 4, 6}},
	        ColorSet{    CgaColorSet::CyanRedWhite, {3, 4, 7}},
	};

	constexpr size_t NumColors   = 4;
	constexpr size_t BrightShift = 8;

	const auto colors = image_colors.first(
	        std::min(image_colors.size(), NumColors));

	CgaPalette best_palette = {};
	if (colors.empty()) {
		return best_palette;
	}

	// The background can be any of the 16 colours
	best_palette.background_color = FindClosestColor(cga_colors, colors[0]);

	const auto foreground_colors = colors.subspan(1);

	const auto get_distance = [&](const ColorSet& color_set,
	                              const bool is_bright) {
		auto distance = 0;

		for (size_t i = 0; i < foreground_colors.size(); ++i) {
			const auto index = color_set.color_indices[i] +
			                   (is_bright ? BrightShift : 0);

			distance += get_color_distance(foreground_colors[i],
			                               cga_colors[index]);
		}
		return distance;
	};

	auto best_distance = INT_MAX;

	for (const auto& color_set : ColorSets) {
		for (const auto is_bright : {true, false}) {
			const auto distance = get_distance(color_set, is_bright);

			if (distance < best_distance) {
				best_palette.color_set = color_set.color_set;
				best_palette.is_bright = is_bright;
				best_distance          = distance;
			}
		}
	}

	return best_palette;
}

static std::vector<Rgb666> get_image_colors(const SDL_Palette& image_palette)
{
	std::vector<Rgb666> colors = {};

	for (auto i = 0; i < image_palette.ncolors; ++i) {
		colors.emplace_back(to_rgb666(image_palette.colors[i]));
	}
	return colors;
}

static CgaPalette find_closest_cga_palette(const SDL_Palette& image_palette)
{
	return Showpic::FindClosestCgaPalette(get_image_colors(image_palette),
	                                      palette.cga16);
}

static uint16_t get_cga_bios_mode(const CgaColorSet color_set)
{
	return (color_set == CgaColorSet::CyanRedWhite) ? 0x05 : 0x04;
}

// Selects the colour set in mode 04h; it has no effect in mode 05h
static uint8_t get_cga_palette_id(const CgaColorSet color_set)
{
	return (color_set == CgaColorSet::GreenRedYellow) ? 0 : 1;
}

static void set_cga_palette(const CgaPalette& cga_palette)
{
	// Bit 4 of the background colour selects the bright colour set
	constexpr auto BrightBit = 0x10;

	const auto background = cga_palette.background_color |
	                        (cga_palette.is_bright ? BrightBit : 0);

	INT10_SetBackgroundBorder(check_cast<uint8_t>(background));
	INT10_SetColorSelect(get_cga_palette_id(cga_palette.color_set));
}

static VideoModeBlock get_hercules_graphics_mode()
{
	// This mode has no BIOS mode number
	VideoModeBlock mode = {};

	mode.type    = M_HERC_GFX;
	mode.swidth  = 720;
	mode.sheight = 348;

	return mode;
}

static void set_hercules_graphics_mode()
{
	// Allow graphics mode; we only use the first page
	IO_WriteB(0x3bf, 0x01);

	// Graphics mode with the video output disabled while setting up the
	// CRTC
	IO_WriteB(0x3b8, 0x02);

	constexpr std::array<uint8_t, 12> CrtcValues_720x348 = {
	        0x35, 0x2d, 0x2e, 0x07, 0x5b, 0x02, 0x57, 0x57, 0x02, 0x03, 0x00, 0x00};

	for (size_t i = 0; i < CrtcValues_720x348.size(); ++i) {
		IO_WriteB(0x3b4, check_cast<uint8_t>(i));
		IO_WriteB(0x3b5, CrtcValues_720x348[i]);
	}

	// Enable the video output
	IO_WriteB(0x3b8, 0x0a);
}

int Showpic::GetHerculesPixelOffset(const int x, const int y)
{
	// The scanlines are interleaved across four 8 KB banks
	constexpr auto NumBanks     = 4;
	constexpr auto BankSize     = 8 * 1024;
	constexpr auto BytesPerLine = 720 / 8;

	return (y % NumBanks) * BankSize + (y / NumBanks) * BytesPerLine + x / 8;
}

static void put_hercules_pixel(const uint16_t x, const uint16_t y, const uint8_t color)
{
	constexpr uint16_t Segment = 0xb000;

	const auto offset = check_cast<uint16_t>(
	        Showpic::GetHerculesPixelOffset(x, y));
	const auto mask = check_cast<uint8_t>(0x80 >> (x % 8));

	const auto old_byte = real_readb(Segment, offset);
	const auto new_byte = (color & 1) ? (old_byte | mask) : (old_byte & ~mask);

	real_writeb(Segment, offset, check_cast<uint8_t>(new_byte));
}

static void put_pixel(const uint16_t x, const uint16_t y, const uint8_t color)
{
	if (is_machine_hercules()) {
		put_hercules_pixel(x, y, color);
	} else {
		constexpr uint8_t Page = 0;
		INT10_PutPixel(x, y, Page, color);
	}
}

static bool is_monochrome_mode(const VideoModeBlock& mode)
{
	constexpr auto Monochrome_640x200 = 0x06;
	constexpr auto Monochrome_640x350 = 0x0f;
	constexpr auto Monochrome_640x480 = 0x11;

	return mode.mode == Monochrome_640x200 ||
	       mode.mode == Monochrome_640x350 || mode.mode == Monochrome_640x480;
}

static bool has_enough_colors(const VGAModes mode_type, const int num_colors)
{
	switch (mode_type) {
	case M_CGA4: return num_colors <= 4;
	case M_EGA:
	case M_LIN4: return num_colors <= 16;
	case M_VGA:
	case M_LIN8: return true;
	default: return false;
	}
}

static std::vector<VideoModeBlock> filter_video_modes(
        const std::vector<VideoModeBlock>& modes, const auto& predicate)
{
	std::vector<VideoModeBlock> filtered_modes = {};
	std::ranges::copy_if(modes, std::back_inserter(filtered_modes), predicate);
	return filtered_modes;
}

static bool is_supported_adapter()
{
	switch (machine) {
	case MachineType::Hercules:
	case MachineType::CgaMono:
	case MachineType::CgaColor:
	case MachineType::Ega: return true;
	case MachineType::Vga: return svga_type == SvgaType::S3;
	default: return false;
	}
}

static std::vector<VideoModeBlock> get_candidate_video_modes(const int num_colors)
{
	switch (machine) {
	case MachineType::Hercules: return {get_hercules_graphics_mode()};

	case MachineType::CgaMono:
	case MachineType::CgaColor:
		// Use the 320x200 4-colour mode only; the 640x200 mode is
		// monochrome, and the list also contains Tandy and PCjr modes
		return filter_video_modes(ModeList_OTHER,
		                          [](const VideoModeBlock& mode) {
			                          return mode.mode == 0x04;
		                          });

	case MachineType::Ega:
		// Only the 16-colour modes are used, regardless of the number
		// of colours in the image
		return filter_video_modes(ModeList_EGA, [](const VideoModeBlock& mode) {
			return mode.type == M_EGA && !is_monochrome_mode(mode);
		});

	case MachineType::Vga:
		// Modes with fewer colours have lower mode numbers, so we'll
		// pick the mode that has just enough colours to display the
		// picture (e.g., a CGA mode if the image has only up to 4
		// colours).
		//
		return filter_video_modes(ModeList_VGA, [&](const VideoModeBlock& mode) {
			return !is_monochrome_mode(mode) &&
			       has_enough_colors(mode.type, num_colors);
		});

	default: assertm(false, "Unsupported machine type"); return {};
	}
}

std::optional<VideoModeBlock> Showpic::FindClosestVideoMode(
        std::span<const VideoModeBlock> modes, const int width, const int height)
{
	std::optional<VideoModeBlock> best_mode = {};

	int best_distance = INT_MAX;

	for (const auto& mode : modes) {
		if (mode.swidth == width && mode.sheight == height) {
			// Perfect match; no need to look further
			return mode;
		}

		if (mode.swidth < width || mode.sheight < height) {
			// Video mode dimensions smaller than the image dimensions
			continue;
		}

		// Pick the video mode with dimensions closest to our image
		// dimensions
		const auto new_distance = (mode.swidth - width) +
		                          (mode.sheight - height);

		if (new_distance < best_distance) {
			best_mode = mode;
			best_distance = new_distance;
		}
	}

	return best_mode;
}

static void display_image(const SDL_Surface& surface, const int screen_width,
                          const int screen_height)
{
	auto pixel_data = reinterpret_cast<uint8_t*>(surface.pixels);

	// Center image to the screen
	assert(screen_width >= surface.w);
	assert(screen_height >= surface.h);

	const auto xoffs = (screen_width - surface.w) / 2;
	const auto yoffs = (screen_height - surface.h) / 2;

	for (auto y = 0; y < surface.h; ++y) {
		for (auto x = 0; x < surface.w; ++x) {
			put_pixel(check_cast<uint16_t>(xoffs + x),
			          check_cast<uint16_t>(yoffs + y),
			          pixel_data[x]);
		}
		pixel_data += surface.pitch;
	}
}

static void clear_screen(const uint16_t screen_width, const uint16_t screen_height)
{
	for (uint16_t y = 0; y < screen_height; ++y) {
		for (uint16_t x = 0; x < screen_width; ++x) {
			put_pixel(x, y, 0);
		}
	}
}

static void wait_for_ticks(const uint32_t num_ticks)
{
	const auto ticks_start = PIC_Ticks;

	while (PIC_Ticks - ticks_start < num_ticks) {
		if (CALLBACK_Idle()) {
			break;
		}
	}
}

static void wait_for_keypress()
{
	uint8_t c;
	uint16_t n = 1;
	DOS_ReadFile(STDIN, &c, &n);
}

static void set_video_mode(const VideoModeBlock& video_mode, const SDL_Palette& palette)
{
	// We wait 10 ms after the mode changes to avoid screen flicker caused
	// by writing into the video memory before the mode change is completed.
	switch (machine) {
	case MachineType::Hercules:
		set_hercules_graphics_mode();
		wait_for_ticks(10);
		break;

	case MachineType::CgaMono:
	case MachineType::CgaColor: {
		// The palette determines whether we need mode 04h or 05h; both
		// are 320x200 4-colour modes
		const auto cga_palette = find_closest_cga_palette(palette);

		INT10_SetVideoMode(get_cga_bios_mode(cga_palette.color_set));
		wait_for_ticks(10);
		set_cga_palette(cga_palette);
	} break;

	case MachineType::Ega:
		INT10_SetVideoMode(video_mode.mode);
		wait_for_ticks(10);
		set_ega_palette(palette, video_mode);
		break;

	case MachineType::Vga:
		INT10_SetVideoMode(video_mode.mode);
		wait_for_ticks(10);
		set_vga_palette(palette);
		break;

	default: assertm(false, "Unsupported machine type");
	}
}

void SHOWPIC::Run(void)
{
	// Print usage
	if (HelpRequested()) {
		MoreOutputStrings output(*this);
		output.AddString(MSG_Get("PROGRAM_SHOWPIC_HELP"));
		output.AddString("\n");
		output.AddString(MSG_Get("PROGRAM_SHOWPIC_HELP_LONG"));
		output.Display();
		return;
	}

	if (!is_supported_adapter()) {
		WriteOut(MSG_Get("PROGRAM_SHOWPIC_UNSUPPORTED_ADAPTER"));
		return;
	}

	// Check if Windows is running
	if (WINDOWS_IsStarted()) {
		WriteOut(MSG_Get("SHELL_CANT_RUN_UNDER_WINDOWS"));
		return;
	}

	// Load & show image
	const auto args = cmd->GetArguments();
	if (args.empty()) {
		WriteOut(MSG_Get("SHELL_MISSING_PARAMETER"));
		return;
	}

	const auto& filename = args[0];

	char path[DOS_PATHLENGTH];
	if (!DOS_Canonicalize(filename.c_str(), path)) {
		WriteOut(MSG_Get("SHELL_ILLEGAL_PATH"));
		return;
	}

	uint16_t handle = 0;
	if (!DOS_OpenFile(path, 0, &handle)) {
		WriteOut(MSG_Get("SHELL_FILE_NOT_FOUND"), path);
		return;
	}

	auto surface = IMG_Load_IO(create_sdl_rwops_for_dos_file(handle), 1);
	if (!surface) {
		WriteOut(MSG_Get("PROGRAM_SHOWPIC_LOAD_ERROR"), path);
		return;
	}

	auto palette = SDL_GetSurfacePalette(surface);

	const auto is_paletted_image = (palette != nullptr);
	if (!is_paletted_image) {
		WriteOut(MSG_Get("PROGRAM_SHOWPIC_NOT_PALETTED_IMAGE"));
		SDL_DestroySurface(surface);
		return;
	}

	const auto last_video_mode = VGA_GetCurrentVideoMode().bios_mode_number;

	const auto maybe_video_mode = Showpic::FindClosestVideoMode(
	        get_candidate_video_modes(palette->ncolors), surface->w, surface->h);
	if (!maybe_video_mode) {
		WriteOut(MSG_Get("PROGRAM_SHOWPIC_IMAGE_TOO_LARGE"));
		SDL_DestroySurface(surface);
		return;
	}
	const auto& video_mode = *maybe_video_mode;

	set_video_mode(video_mode, *palette);
	display_image(*surface, video_mode.swidth, video_mode.sheight);
	wait_for_keypress();

	// To avoid flicker when switching back to text mode
	clear_screen(video_mode.swidth, video_mode.sheight);

	INT10_SetVideoMode(last_video_mode);
	SDL_DestroySurface(surface);
}

void SHOWPIC::AddMessages()
{
	MSG_Add("PROGRAM_SHOWPIC_HELP", "Display an image file.\n");

	MSG_Add("PROGRAM_SHOWPIC_HELP_LONG",
	        "Usage:\n"
	        "  [color=light-green]showpic[reset] [color=light-cyan]FILE[reset]\n"
	        "\n"
	        "Parameters:\n"
	        "  [color=light-cyan]FILE[reset]  name of a BMP, GIF, IFF/LBM, PCX, or PNG image file to display\n"
	        "\n"
	        "Notes:\n"
	        "  - A Hercules, CGA, EGA, or S3 SVGA display adapter is required.\n"
	        "  - Only paletted images are supported.\n"
	        "  - Hercules, CGA, and EGA adapters can only show the first 2, 4, and 16 colours\n"
	        "    of the image, respectively. CGA and EGA use the closest colours they can\n"
	        "    display; Hercules shows the first colour as black and the second as lit.\n"
	        "  - Press any key to exit the program.\n"
	        "  - You can use the program to view raw PNG screenshots created by DOSBox\n"
	        "    Staging, except for screenshots taken with composite emulation enabled, and\n"
	        "    screenshots taken on a CGA adapter when viewed on a CGA adapter.\n"
	        "\n"
	        "Examples:\n"
	        "  [color=light-green]showpic[reset] [color=light-cyan]image1.png[reset]\n"
	        "  [color=light-green]showpic[reset] [color=light-cyan]d:\\pics\\gods.iff[reset]\n");

	MSG_Add("PROGRAM_SHOWPIC_UNSUPPORTED_ADAPTER",
	        "This program requires a Hercules, CGA, EGA, or S3 SVGA adapter.\n");

	MSG_Add("PROGRAM_SHOWPIC_LOAD_ERROR", "Error loading image '%s'\n");

	MSG_Add("PROGRAM_SHOWPIC_NOT_PALETTED_IMAGE",
	        "Only paletted images are supported.");

	MSG_Add("PROGRAM_SHOWPIC_IMAGE_TOO_LARGE", "Image dimensions are too large.");
}
