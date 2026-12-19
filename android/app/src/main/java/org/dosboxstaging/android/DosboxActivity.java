// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

package org.dosboxstaging.android;

import android.app.AlertDialog;

import org.libsdl.app.SDLActivity;

// Runs the emulator. Started by LauncherActivity with the games folder to
// mount as drive C: (optional).
public class DosboxActivity extends SDLActivity {

    public static final String EXTRA_GAMES_DIR = "games_dir";

    // Must match `Android::MenuAction` in src/platform/android/android.cpp
    private static final int MENU_TOGGLE_KEYBOARD = 0;
    private static final int MENU_OPEN_MAPPER = 1;
    private static final int MENU_TOGGLE_PAUSE = 2;
    private static final int MENU_QUIT = 3;

    private AlertDialog menuDialog;

    public static native void nativeMenuAction(int action);

    @Override
    protected String[] getLibraries() {
        // SDL is linked statically into libmain.so
        return new String[] {"main"};
    }

    @Override
    protected String[] getArguments() {
        final String gamesDir = getIntent().getStringExtra(EXTRA_GAMES_DIR);
        if (gamesDir == null || gamesDir.isEmpty()) {
            return new String[0];
        }
        // A directory passed on the command line is mounted as drive C:
        return new String[] {gamesDir};
    }

    // Called from native code when the back button or the controller's
    // Select + Start combo is pressed
    public void showMenu() {
        runOnUiThread(() -> {
            if (menuDialog != null && menuDialog.isShowing()) {
                return;
            }
            final String[] items = {
                getString(R.string.menu_keyboard),
                getString(R.string.menu_mapper),
                getString(R.string.menu_pause),
                getString(R.string.menu_quit),
            };
            final int[] actions = {
                MENU_TOGGLE_KEYBOARD, MENU_OPEN_MAPPER, MENU_TOGGLE_PAUSE, MENU_QUIT,
            };
            menuDialog = new AlertDialog.Builder(this)
                    .setTitle(R.string.app_name)
                    .setItems(items, (dialog, which) -> nativeMenuAction(actions[which]))
                    .setNegativeButton(android.R.string.cancel, null)
                    .create();
            menuDialog.show();
        });
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();

        // The emulator's global state can't be reinitialised within the
        // same process, so end it once the emulator has shut down
        if (isFinishing()) {
            System.exit(0);
        }
    }
}
