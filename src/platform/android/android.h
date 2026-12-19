// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_PLATFORM_ANDROID_H
#define DOSBOX_PLATFORM_ANDROID_H

#include <SDL3/SDL_events.h>

namespace Android {

// Sets up logging and the config and data directories. Must be called first
// thing in main(), before the config directory is initialised.
void Init();

// Handles Android-specific events (back button, in-app menu, on-screen
// keyboard text, controller menu combo). Returns true if the event has been
// consumed.
bool HandleEvent(const SDL_Event& event);

} // namespace Android

#endif // DOSBOX_PLATFORM_ANDROID_H
