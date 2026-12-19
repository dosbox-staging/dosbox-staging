// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

package org.dosboxstaging.android;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.util.Log;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

// First screen: unpacks the bundled resources, lets the user pick the games
// folder, and starts the emulator.
public class LauncherActivity extends Activity {

    private static final String TAG = "DOSBox";

    private static final String PREFS = "launcher";
    private static final String PREF_GAMES_DIR = "games_dir";
    private static final String PREF_RESOURCES_VERSION = "resources_version";

    private static final int REQUEST_PICK_FOLDER = 1;
    private static final int REQUEST_STORAGE_PERMISSION = 2;

    private TextView folderText;
    private Button startButton;
    private SharedPreferences prefs;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        prefs = getSharedPreferences(PREFS, MODE_PRIVATE);

        final LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setGravity(Gravity.CENTER);
        final int padding = (int) (24 * getResources().getDisplayMetrics().density);
        layout.setPadding(padding, padding, padding, padding);

        final TextView title = new TextView(this);
        title.setText(R.string.app_name);
        title.setTextSize(28);
        title.setGravity(Gravity.CENTER);
        layout.addView(title);

        folderText = new TextView(this);
        folderText.setGravity(Gravity.CENTER);
        folderText.setPadding(0, padding, 0, padding);
        layout.addView(folderText);

        startButton = new Button(this);
        startButton.setText(R.string.start);
        startButton.setOnClickListener(v -> startEmulator());
        layout.addView(startButton);

        final Button pickButton = new Button(this);
        pickButton.setText(R.string.choose_folder);
        pickButton.setOnClickListener(v -> chooseFolder());
        layout.addView(pickButton);

        setContentView(layout);
        updateFolderText();
        startButton.requestFocus();

        startButton.setEnabled(false);
        new Thread(() -> {
            extractResourcesIfNeeded();
            runOnUiThread(() -> startButton.setEnabled(true));
        }).start();
    }

    private String getGamesDir() {
        return prefs.getString(PREF_GAMES_DIR, "");
    }

    private void updateFolderText() {
        final String dir = getGamesDir();
        folderText.setText(dir.isEmpty() ? getString(R.string.no_folder)
                                         : getString(R.string.games_folder, dir));
    }

    private void startEmulator() {
        final Intent intent = new Intent(this, DosboxActivity.class);
        final String dir = getGamesDir();
        if (!dir.isEmpty() && hasStorageAccess()) {
            intent.putExtra(DosboxActivity.EXTRA_GAMES_DIR, dir);
        }
        startActivity(intent);
        finish();
    }

    // DOSBox reads games with normal file paths, which needs "All files
    // access" on Android 11 and later
    private boolean hasStorageAccess() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            return Environment.isExternalStorageManager();
        }
        return checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
    }

    private void chooseFolder() {
        if (hasStorageAccess()) {
            openFolderPicker();
            return;
        }
        new AlertDialog.Builder(this)
                .setTitle(R.string.storage_title)
                .setMessage(R.string.storage_message)
                .setPositiveButton(android.R.string.ok, (d, w) -> requestStorageAccess())
                .setNegativeButton(android.R.string.cancel, null)
                .show();
    }

    private void requestStorageAccess() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            final Intent intent = new Intent(
                    Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName()));
            startActivityForResult(intent, REQUEST_STORAGE_PERMISSION);
        } else {
            requestPermissions(new String[] {Manifest.permission.WRITE_EXTERNAL_STORAGE},
                               REQUEST_STORAGE_PERMISSION);
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions,
                                           int[] results) {
        if (requestCode == REQUEST_STORAGE_PERMISSION && hasStorageAccess()) {
            openFolderPicker();
        }
    }

    private void openFolderPicker() {
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE),
                               REQUEST_PICK_FOLDER);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);

        if (requestCode == REQUEST_STORAGE_PERMISSION && hasStorageAccess()) {
            openFolderPicker();
            return;
        }
        if (requestCode != REQUEST_PICK_FOLDER || resultCode != RESULT_OK
                || data == null || data.getData() == null) {
            return;
        }
        final String path = treeUriToPath(data.getData());
        if (path == null) {
            new AlertDialog.Builder(this)
                    .setMessage(R.string.unsupported_folder)
                    .setPositiveButton(android.R.string.ok, null)
                    .show();
            return;
        }
        prefs.edit().putString(PREF_GAMES_DIR, path).apply();
        updateFolderText();
    }

    // Turns a folder picked in the system picker into a file path, e.g.
    // "primary:Games/DOS" into "/storage/emulated/0/Games/DOS" and
    // "1234-ABCD:DOS" (an SD card) into "/storage/1234-ABCD/DOS".
    static String treeUriToPath(Uri treeUri) {
        if (!"com.android.externalstorage.documents".equals(treeUri.getAuthority())) {
            return null;
        }
        final String docId = DocumentsContract.getTreeDocumentId(treeUri);
        final int colon = docId.indexOf(':');
        if (colon < 0) {
            return null;
        }
        final String volume = docId.substring(0, colon);
        final String relative = docId.substring(colon + 1);

        final String root = "primary".equals(volume)
                ? Environment.getExternalStorageDirectory().getPath()
                : "/storage/" + volume;
        return relative.isEmpty() ? root : root + "/" + relative;
    }

    // Copies the bundled resources (fonts, keyboard layouts, shaders, etc.)
    // to where DOSBox looks for them; only after the app is installed or
    // updated.
    private void extractResourcesIfNeeded() {
        final long version;
        try {
            final PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            version = info.lastUpdateTime;
        } catch (PackageManager.NameNotFoundException e) {
            return;
        }
        if (prefs.getLong(PREF_RESOURCES_VERSION, 0) == version) {
            return;
        }
        final File target = new File(getFilesDir(), "data/dosbox-staging");
        try {
            copyAssetDir(getAssets(), "resources", target);
            prefs.edit().putLong(PREF_RESOURCES_VERSION, version).apply();
        } catch (IOException e) {
            Log.e(TAG, "Failed to extract resources", e);
        }
    }

    private static void copyAssetDir(AssetManager assets, String assetPath, File target)
            throws IOException {
        final String[] children = assets.list(assetPath);
        if (children == null || children.length == 0) {
            copyAssetFile(assets, assetPath, target);
            return;
        }
        if (!target.isDirectory() && !target.mkdirs()) {
            throw new IOException("Cannot create " + target);
        }
        for (String child : children) {
            copyAssetDir(assets, assetPath + "/" + child, new File(target, child));
        }
    }

    private static void copyAssetFile(AssetManager assets, String assetPath, File target)
            throws IOException {
        try (InputStream in = assets.open(assetPath);
             OutputStream out = new FileOutputStream(target)) {
            final byte[] buffer = new byte[64 * 1024];
            int count;
            while ((count = in.read(buffer)) > 0) {
                out.write(buffer, 0, count);
            }
        }
    }
}
