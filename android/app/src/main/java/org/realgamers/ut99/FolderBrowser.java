package org.realgamers.ut99;

import android.app.Activity;
import android.app.AlertDialog;
import android.os.Build;
import android.os.Environment;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;
import android.widget.ArrayAdapter;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.TextView;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

/**
 * "Choose folder": the folders of device storage (internal, an SD card, a USB drive) in a dialog, for the setup screen's data location.
 * The engine opens files by their paths, so this lists paths; the system folder picker answers with document addresses, which it
 * cannot take. Needs "All files access" (the setup screen asks for it first).
 */
final class FolderBrowser {
    interface Chosen { void folder(File folder); }
    /** Whether a folder looks like the game's data folder (shown under the path). */
    interface Looks { boolean gameFolder(File folder); }

    private static final String UP = "\u2191  Up";

    private final Activity mActivity;
    private final Chosen mChosen;
    private final Looks mLooks;
    private final String mWanted;
    private final List<File> mVolumes = new ArrayList<>();
    private final List<File> mEntries = new ArrayList<>();
    private ArrayAdapter<String> mAdapter;
    private TextView mPath;
    private File mFolder;           // null: the list of storages

    FolderBrowser(Activity activity, String wanted, Looks looks, Chosen chosen) {
        mActivity = activity; mWanted = wanted; mLooks = looks; mChosen = chosen;
        findVolumes();
    }

    private void findVolumes() {
        if (Build.VERSION.SDK_INT >= 30) {
            StorageManager manager = mActivity.getSystemService(StorageManager.class);
            for (StorageVolume volume : manager.getStorageVolumes())
                if (volume.getDirectory() != null) mVolumes.add(volume.getDirectory());
        } else {
            mVolumes.add(Environment.getExternalStorageDirectory());
            // A card's root, from the app folder on it: <root>/Android/data/<package>/files.
            for (File own : mActivity.getExternalFilesDirs(null)) {
                File root = own;
                for (int level = 0; level < 4 && root != null; level++) root = root.getParentFile();
                if (root != null && !mVolumes.contains(root)) mVolumes.add(root);
            }
        }
        if (mVolumes.isEmpty()) mVolumes.add(Environment.getExternalStorageDirectory());
    }

    /** Opens at start, or at the nearest folder above it that there is. */
    void show(File start) {
        LinearLayout layout = new LinearLayout(mActivity);
        layout.setOrientation(LinearLayout.VERTICAL);
        mPath = new TextView(mActivity);
        int padding = (int) (16 * mActivity.getResources().getDisplayMetrics().density);
        mPath.setPadding(padding, 0, padding, padding / 2);
        layout.addView(mPath);
        ListView list = new ListView(mActivity);
        mAdapter = new ArrayAdapter<>(mActivity, android.R.layout.simple_list_item_1, new ArrayList<String>());
        list.setAdapter(mAdapter);
        layout.addView(list);

        AlertDialog dialog = new AlertDialog.Builder(mActivity)
            .setTitle("Choose the game data folder")
            .setView(layout)
            .setPositiveButton("Use this folder", (which, button) -> { if (mFolder != null) mChosen.folder(mFolder); })
            .setNegativeButton("Cancel", null)
            .create();
        list.setOnItemClickListener((parent, view, position, id) -> {
            open(mEntries.get(position));
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(mFolder != null);
        });

        // Not inside Android/, where the folders above cannot be listed: the player's own are at the top of the storage.
        File folder = start.getAbsolutePath().contains("/Android/") ? Environment.getExternalStorageDirectory() : start;
        while (folder != null && !folder.isDirectory()) folder = folder.getParentFile();
        if (folder == null || folder.listFiles() == null) folder = Environment.getExternalStorageDirectory();
        dialog.show();
        open(folder);
    }

    private void open(File folder) {
        mFolder = folder;
        mEntries.clear();
        List<String> names = new ArrayList<>();
        if (folder == null) {
            for (File volume : mVolumes) { mEntries.add(volume); names.add(volume.getAbsolutePath()); }
            mPath.setText("Storage");
        } else {
            boolean top = mVolumes.contains(folder) || folder.getParentFile() == null;
            if (!top || mVolumes.size() > 1) { mEntries.add(top ? null : folder.getParentFile()); names.add(UP); }
            File[] files = folder.listFiles();
            List<File> folders = new ArrayList<>();
            if (files != null)
                for (File file : files)
                    if (file.isDirectory() && !file.getName().startsWith(".")) folders.add(file);
            folders.sort((a, b) -> a.getName().compareToIgnoreCase(b.getName()));
            for (File entry : folders) { mEntries.add(entry); names.add(entry.getName() + "/"); }
            mPath.setText(folder.getAbsolutePath() + (mLooks.gameFolder(folder) ? "\nThe game files are here." : "\nChoose the folder " + mWanted));
        }
        mAdapter.clear();
        mAdapter.addAll(names);
    }
}
