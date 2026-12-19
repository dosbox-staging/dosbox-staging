// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "platform/android/android.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include <android/log.h>
#include <jni.h>
#include <unistd.h>

#include <SDL3/SDL.h>

#include "dosbox.h"
#include "gui/common.h"
#include "gui/mapper.h"
#include "hardware/input/keyboard.h"
#include "misc/std_filesystem.h"

#include "utils/checks.h"

CHECK_NARROWING();

namespace Android {

constexpr auto LogTag = "DOSBox";

// Must match the constants in DosboxActivity.java
enum class MenuAction {
	ToggleKeyboard = 0,
	OpenMapper     = 1,
	TogglePause    = 2,
	Quit           = 3,
};

static Uint32 menu_event_type = 0;

static bool is_back_held  = false;
static bool is_start_held = false;

// Android discards stdout and stderr, so forward them to logcat
static void redirect_output_to_logcat()
{
	std::array<int, 2> pipe_fds = {};
	if (pipe(pipe_fds.data()) != 0) {
		return;
	}
	setvbuf(stdout, nullptr, _IOLBF, 0);
	setvbuf(stderr, nullptr, _IONBF, 0);
	dup2(pipe_fds[1], STDOUT_FILENO);
	dup2(pipe_fds[1], STDERR_FILENO);

	const auto read_fd = pipe_fds[0];

	std::thread([read_fd] {
		std::string line             = {};
		std::array<char, 512> buffer = {};

		ssize_t num_read = 0;
		while ((num_read = read(read_fd, buffer.data(), buffer.size())) > 0) {
			for (const auto c :
			     std::string_view(buffer.data(),
			                      static_cast<size_t>(num_read))) {
				if (c == '\n') {
					__android_log_write(ANDROID_LOG_INFO,
					                    LogTag,
					                    line.c_str());
					line.clear();
				} else {
					line += c;
				}
			}
		}
	}).detach();
}

// Keeps the config in app-private storage and lets the resource lookup find
// the resources the launcher extracted there (see `LauncherActivity.java`).
static void set_up_directories()
{
	const auto internal_dir = SDL_GetAndroidInternalStoragePath();
	if (!internal_dir) {
		__android_log_write(ANDROID_LOG_ERROR, LogTag, SDL_GetError());
		return;
	}
	const std_fs::path base_dir = internal_dir;

	constexpr auto Overwrite = 1;
	setenv("HOME", base_dir.c_str(), Overwrite);
	setenv("XDG_CONFIG_HOME", (base_dir / "config").c_str(), Overwrite);
	setenv("XDG_DATA_HOME", (base_dir / "data").c_str(), Overwrite);
}

void Init()
{
	redirect_output_to_logcat();
	set_up_directories();

	// The back button opens the in-app menu instead of closing the app
	SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");

	// Open game controllers as gamepads too, so the menu button combo
	// can be detected by button name
	SDL_InitSubSystem(SDL_INIT_GAMEPAD);

	menu_event_type = SDL_RegisterEvents(1);
}

static void show_menu()
{
	auto env      = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
	auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
	if (!env || !activity) {
		return;
	}
	auto activity_class = env->GetObjectClass(activity);
	auto method_id = env->GetMethodID(activity_class, "showMenu", "()V");
	if (method_id) {
		env->CallVoidMethod(activity, method_id);
	}
	env->DeleteLocalRef(activity_class);
	env->DeleteLocalRef(activity);
}

static void toggle_keyboard()
{
	auto window = SDL_GetKeyboardFocus();
	if (!window) {
		return;
	}
	if (SDL_TextInputActive(window)) {
		SDL_StopTextInput(window);
	} else {
		SDL_StartTextInput(window);
	}
}

static void handle_menu_action(const MenuAction action)
{
	switch (action) {
	case MenuAction::ToggleKeyboard: toggle_keyboard(); break;

	case MenuAction::OpenMapper: MAPPER_Run(false); break;

	case MenuAction::TogglePause:
		if (DOSBOX_IsPaused() || DOSBOX_IsPauseRequested()) {
			DOSBOX_RequestUserResume();
		} else {
			DOSBOX_RequestUserPause();
		}
		break;

	case MenuAction::Quit: GFX_RequestExit(true); break;
	}
}

struct TypedKey {
	KBD_KEYS key    = KBD_NONE;
	bool with_shift = false;
};

// Maps a character from the on-screen keyboard to a key on the US layout
static std::optional<TypedKey> to_typed_key(const char c)
{
	if (c >= 'a' && c <= 'z') {
		constexpr std::string_view Letters = "qwertyuiopasdfghjklzxcvbnm";
		const auto index = static_cast<int>(Letters.find(c));
		return TypedKey{static_cast<KBD_KEYS>(KBD_q + index), false};
	}
	if (c >= 'A' && c <= 'Z') {
		auto typed_key = to_typed_key(static_cast<char>(c - 'A' + 'a'));
		typed_key->with_shift = true;
		return typed_key;
	}
	if (c >= '1' && c <= '9') {
		return TypedKey{static_cast<KBD_KEYS>(KBD_1 + (c - '1')), false};
	}

	constexpr std::string_view Unshifted = "0 -=[];'\\,./`\t";
	constexpr std::string_view Shifted   = ")_+{}:\"|<>?~!@#$%^&*(";

	constexpr std::array<KBD_KEYS, 14> UnshiftedKeys = {KBD_0,
	                                                    KBD_space,
	                                                    KBD_minus,
	                                                    KBD_equals,
	                                                    KBD_leftbracket,
	                                                    KBD_rightbracket,
	                                                    KBD_semicolon,
	                                                    KBD_quote,
	                                                    KBD_backslash,
	                                                    KBD_comma,
	                                                    KBD_period,
	                                                    KBD_slash,
	                                                    KBD_grave,
	                                                    KBD_tab};

	constexpr std::array<KBD_KEYS, 21> ShiftedKeys = {KBD_0,
	                                                  KBD_minus,
	                                                  KBD_equals,
	                                                  KBD_leftbracket,
	                                                  KBD_rightbracket,
	                                                  KBD_semicolon,
	                                                  KBD_quote,
	                                                  KBD_backslash,
	                                                  KBD_comma,
	                                                  KBD_period,
	                                                  KBD_slash,
	                                                  KBD_grave,
	                                                  KBD_1,
	                                                  KBD_2,
	                                                  KBD_3,
	                                                  KBD_4,
	                                                  KBD_5,
	                                                  KBD_6,
	                                                  KBD_7,
	                                                  KBD_8,
	                                                  KBD_9};

	if (const auto i = Unshifted.find(c); i != std::string_view::npos) {
		return TypedKey{UnshiftedKeys[i], false};
	}
	if (const auto i = Shifted.find(c); i != std::string_view::npos) {
		return TypedKey{ShiftedKeys[i], true};
	}
	return {};
}

// The Android on-screen keyboard mostly sends text rather than key presses
static void type_text(const std::string_view text)
{
	for (const auto c : text) {
		const auto typed_key = to_typed_key(c);
		if (!typed_key) {
			continue;
		}
		constexpr auto Translation = KeyTranslation::UsKeyboard;
		if (typed_key->with_shift) {
			KEYBOARD_AddKey(KBD_leftshift, true, Translation);
		}
		KEYBOARD_AddKey(typed_key->key, true, Translation);
		KEYBOARD_AddKey(typed_key->key, false, Translation);
		if (typed_key->with_shift) {
			KEYBOARD_AddKey(KBD_leftshift, false, Translation);
		}
	}
}

static void handle_gamepad_device(const SDL_GamepadDeviceEvent& event)
{
	if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
		SDL_OpenGamepad(event.which);
	} else if (auto gamepad = SDL_GetGamepadFromID(event.which); gamepad) {
		SDL_CloseGamepad(gamepad);
	}
}

// Pressing Back (Select) and Start together opens the in-app menu
static void handle_gamepad_button(const SDL_GamepadButtonEvent& event)
{
	const auto is_down = event.down;

	if (event.button == SDL_GAMEPAD_BUTTON_BACK) {
		is_back_held = is_down;
	} else if (event.button == SDL_GAMEPAD_BUTTON_START) {
		is_start_held = is_down;
	} else {
		return;
	}
	if (is_down && is_back_held && is_start_held) {
		show_menu();
	}
}

bool HandleEvent(const SDL_Event& event)
{
	if (event.type == menu_event_type) {
		handle_menu_action(static_cast<MenuAction>(event.user.code));
		return true;
	}

	switch (event.type) {
	case SDL_EVENT_KEY_DOWN:
	case SDL_EVENT_KEY_UP:
		if (event.key.scancode == SDL_SCANCODE_AC_BACK) {
			if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
				show_menu();
			}
			return true;
		}
		return false;

	case SDL_EVENT_TEXT_INPUT:
		if (event.text.text) {
			type_text(event.text.text);
		}
		return true;

	case SDL_EVENT_GAMEPAD_ADDED:
	case SDL_EVENT_GAMEPAD_REMOVED:
		handle_gamepad_device(event.gdevice);
		// Let the mapper see device changes too
		return false;

	case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
	case SDL_EVENT_GAMEPAD_BUTTON_UP:
		handle_gamepad_button(event.gbutton);
		return true;

	default: return false;
	}
}

} // namespace Android

// Called from the in-app menu in DosboxActivity.java (on the UI thread)
extern "C" JNIEXPORT void JNICALL
Java_org_dosboxstaging_android_DosboxActivity_nativeMenuAction(JNIEnv*, jclass,
                                                               jint action)
{
	SDL_Event event = {};
	event.type      = Android::menu_event_type;
	event.user.code = action;
	SDL_PushEvent(&event);
}
