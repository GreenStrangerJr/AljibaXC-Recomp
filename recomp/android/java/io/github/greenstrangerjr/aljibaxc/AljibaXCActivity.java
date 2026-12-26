// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo),
// profiles/mhp3rd/packaging/android/java/io/github/teamgdb/yakumo/YakumoActivity.java at commit 0a506b8;
// full license text: licenses/Yakumo-MIT.txt.
// AljibaXC: renamed; the custom message box and the orientation override are left
// out (SDL's own are used, landscape comes from the manifest and SDL's hint);
// the on-screen touch controls (TouchControls.kt) are added.
package io.github.greenstrangerjr.aljibaxc;

import android.app.AlertDialog;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.util.DisplayMetrics;
import android.util.Log;
import android.util.TypedValue;
import android.view.ContextThemeWrapper;
import android.view.DisplayCutout;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.RelativeLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.libsdl.app.SDLActivity;

import java.util.ArrayList;

/**
 * SDL's activity with what the host needs from Android and SDL does not
 * offer: the display cutout alone (SDL's safe area also counts the gesture
 * areas of hidden system bars), and the system's document picker for whole
 * folders, with the documents in them read and written through file
 * descriptors. The native side calls the static methods through JNI from the
 * game's thread; each picker call blocks that thread until the player has
 * chosen, never the UI thread.
 */
public class AljibaXCActivity extends SDLActivity {
    private static final int kPickTree = 0x44584301;
    private static final int kMaxDirectoryEntries = 100000;
    private static final Object sPickLock = new Object();
    private static boolean sPickDone;
    private static String sPickResult;

    /**
     * Lets the window cover a display cutout, whichever side it is on. The
     * theme asks for the short edges already; this makes sure of it, and
     * from Android 11 asks for every edge. SDL asks for the same when it
     * goes full screen, but only by changing the window's attributes without
     * applying them, so whether it took hold depended on a later change:
     * without it Android keeps the window beside the cutout and shows a black
     * strip there, on the left with the phone turned one way (#170).
     */
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        WindowManager.LayoutParams attributes = getWindow().getAttributes();
        attributes.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= 30
            ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
            : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setAttributes(attributes);
        // AljibaXC: the touch controls over SDL's surface (hidden until the host
        // has read settings.ini and calls setTouchControls).
        if (mLayout != null) TouchControls.attach(this, mLayout);
        hideSystemBars();
    }

    // AljibaXC: when to look whether the system bars are really gone, after the window got the focus (ms).
    private static final int[] kBarChecks = {250, 750, 1500, 3000};

    private final Runnable mCheckSystemBars = this::checkSystemBars;

    /**
     * AljibaXC: SDL asks once for hidden system bars. After relaunch() (another of
     * the disc's games) the new window opens while the old process's window is still
     * closing, and the status bar could stay for good (seen on Android 13).
     * So the bars are looked at again after each focus gain.
     */
    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        View view = getWindow().getDecorView();
        view.removeCallbacks(mCheckSystemBars);
        if (!hasFocus) return;
        hideSystemBars();
        for (int delay : kBarChecks) view.postDelayed(mCheckSystemBars, delay);
    }

    private void hideSystemBars() {
        if (Build.VERSION.SDK_INT < 30) return;   // Android 10: SDL's flags alone
        WindowInsetsController bars = getWindow().getInsetsController();
        if (bars == null) return;
        bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        bars.hide(WindowInsets.Type.systemBars());
    }

    private void checkSystemBars() {
        if (Build.VERSION.SDK_INT < 30 || !hasWindowFocus()) return;
        View view = getWindow().getDecorView();
        WindowInsets insets = view.getRootWindowInsets();
        WindowInsetsController bars = getWindow().getInsetsController();
        if (insets == null || bars == null) return;
        if (!insets.isVisible(WindowInsets.Type.statusBars())
            && !insets.isVisible(WindowInsets.Type.navigationBars())) return;
        Log.i("AljibaXC", "system bars still visible: asking again");
        // Android ignores a hide() it believes done already: show() first makes it a new request.
        bars.show(WindowInsets.Type.systemBars());
        view.postDelayed(this::hideSystemBars, 50);
    }

    /**
     * AljibaXC: the touch controls' settings, from the host's thread: settings.ini's
     * touch_controls (0 off, 1 on, 2 automatic), touch_vibration (0/1), touch_size
     * (-9..+9); preview: shown whatever the mode (GAME SETTINGS > TOUCHSCREEN open).
     */
    public static void setTouchControls(final int mode, final int vibration, final int size, final boolean preview) {
        if (mSingleton == null) return;
        mSingleton.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                TouchControls.configure(mode, vibration, size, preview);
            }
        });
    }

    private static TextView sTestLabel;

    /**
     * AljibaXC: the graphics test's label (graphics_test.cpp, only in a build made for it), from
     * the host's thread: at the top centre, drawn by Android over the game. Touches pass through.
     */
    public static void setTestLabel(final String text) {
        if (mSingleton == null) return;
        mSingleton.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (mSingleton == null || mLayout == null) return;
                if (sTestLabel == null || sTestLabel.getParent() != mLayout) {
                    TextView label = new TextView(mSingleton);
                    label.setTextColor(Color.WHITE);
                    label.setBackgroundColor(Color.BLACK);
                    label.setTypeface(Typeface.DEFAULT_BOLD);
                    label.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22);
                    int pad = Math.round(8 * mSingleton.getResources().getDisplayMetrics().density);
                    label.setPadding(2 * pad, pad, 2 * pad, pad);
                    RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                    params.addRule(RelativeLayout.ALIGN_PARENT_TOP);
                    params.addRule(RelativeLayout.CENTER_HORIZONTAL);
                    mLayout.addView(label, params);
                    sTestLabel = label;
                }
                sTestLabel.setText(text);
            }
        });
    }

    /** AljibaXC: a finger on the screen brings the touch controls back (automatic mode). */
    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        if (event.getActionMasked() == MotionEvent.ACTION_DOWN && event.getToolType(0) == MotionEvent.TOOL_TYPE_FINGER)
            TouchControls.onScreenTouched();
        return super.dispatchTouchEvent(event);
    }

    /** AljibaXC: a controller's (or a handheld's own) buttons put the touch controls aside. */
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getAction() == KeyEvent.ACTION_DOWN && fromController(event.getSource()))
            TouchControls.onControllerUsed();
        return super.dispatchKeyEvent(event);
    }

    /** AljibaXC: so do its sticks, once pushed well away from the middle. */
    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (fromController(event.getSource()) && event.getAction() == MotionEvent.ACTION_MOVE) {
            final int[] axes = {MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_Z, MotionEvent.AXIS_RZ,
                MotionEvent.AXIS_HAT_X, MotionEvent.AXIS_HAT_Y};
            for (int axis : axes) {
                if (Math.abs(event.getAxisValue(axis)) > 0.5f) { TouchControls.onControllerUsed(); break; }
            }
        }
        return super.dispatchGenericMotionEvent(event);
    }

    private static boolean fromController(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
            (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK ||
            (source & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD;
    }

    /**
     * AljibaXC: the sound output's own sample rate and buffer size (frames), or 0
     * where the system does not say: the audio device is opened with them, so the
     * system neither resamples nor buffers more than it must.
     */
    public static int[] audioOutput() {
        int[] result = new int[2];
        if (mSingleton == null) return result;
        AudioManager audio = (AudioManager) mSingleton.getSystemService(Context.AUDIO_SERVICE);
        if (audio == null) return result;
        result[0] = parse(audio.getProperty(AudioManager.PROPERTY_OUTPUT_SAMPLE_RATE));
        result[1] = parse(audio.getProperty(AudioManager.PROPERTY_OUTPUT_FRAMES_PER_BUFFER));
        return result;
    }

    private static int parse(String value) {
        try {
            return value != null ? Integer.parseInt(value.trim()) : 0;
        } catch (NumberFormatException e) {
            return 0;
        }
    }

    /** Left, top, right, bottom of the display cutout in window pixels, or all 0. */
    public static int[] cutoutInsets() {
        int[] result = new int[4];
        if (mSingleton == null) return result;
        View view = mSingleton.getWindow().getDecorView();
        WindowInsets insets = view.getRootWindowInsets();
        if (insets == null) return result;
        if (Build.VERSION.SDK_INT >= 30) {
            Insets cutout = insets.getInsets(WindowInsets.Type.displayCutout());
            result[0] = cutout.left;
            result[1] = cutout.top;
            result[2] = cutout.right;
            result[3] = cutout.bottom;
        } else {
            // Android 10: the same insets through the older call.
            DisplayCutout cutout = insets.getDisplayCutout();
            if (cutout == null) return result;
            result[0] = cutout.getSafeInsetLeft();
            result[1] = cutout.getSafeInsetTop();
            result[2] = cutout.getSafeInsetRight();
            result[3] = cutout.getSafeInsetBottom();
        }
        return result;
    }

    /**
     * A short vibration for a touch control's press, as the system gives for
     * a key, done on the UI thread. The system's touch feedback setting
     * decides whether it is felt; no permission is needed.
     */
    public static void hapticTick() {
        if (mSingleton == null) return;
        final View view = mSingleton.getWindow().getDecorView();
        view.post(new Runnable() {
            @Override
            public void run() {
                view.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            }
        });
    }

    /** Asks the player for a folder; its tree URI, or null when cancelled. */
    public static String pickFolder() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        return pick(intent);
    }

    /** Asks the player for a file to read; its document URI, or null when cancelled. */
    public static String pickDocument() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        // Disc images have no MIME type every provider agrees on.
        intent.setType("*/*");
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        return pick(intent);
    }

    private static String pick(Intent intent) {
        if (mSingleton == null) return null;
        synchronized (sPickLock) {
            sPickDone = false;
            sPickResult = null;
        }
        mSingleton.runOnUiThread(() -> {
            try {
                mSingleton.startActivityForResult(intent, kPickTree);
            } catch (Exception e) {
                finishPick(null);
            }
        });
        synchronized (sPickLock) {
            while (!sPickDone) {
                try {
                    sPickLock.wait();
                } catch (InterruptedException e) {
                    return null;
                }
            }
            return sPickResult;
        }
    }

    private static void finishPick(String result) {
        synchronized (sPickLock) {
            sPickResult = result;
            sPickDone = true;
            sPickLock.notifyAll();
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == kPickTree) {
            Uri uri = resultCode == RESULT_OK && data != null ? data.getData() : null;
            finishPick(uri != null ? uri.toString() : null);
            return;
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    /** Starts the app afresh: this process ends and a new one opens the activity. */
    public static void relaunch() {
        if (mSingleton == null) return;
        Intent launch = mSingleton.getPackageManager().getLaunchIntentForPackage(mSingleton.getPackageName());
        if (launch == null || launch.getComponent() == null) return;
        mSingleton.startActivity(Intent.makeRestartActivityTask(launch.getComponent()));
        Runtime.getRuntime().exit(0);
    }

    /** The document that stands for a picked tree itself. */
    public static String treeRoot(String treeUri) {
        Uri tree = Uri.parse(treeUri);
        return DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree))
            .toString();
    }

    /** The provider's real folder name; document ids can be opaque. */
    public static String documentName(String uri) {
        try (Cursor cursor = mSingleton.getContentResolver().query(Uri.parse(uri),
                new String[]{DocumentsContract.Document.COLUMN_DISPLAY_NAME}, null, null, null)) {
            return cursor != null && cursor.moveToFirst() ? cursor.getString(0) : null;
        } catch (Exception e) {
            return null;
        }
    }

    /**
     * The children of a folder document in a picked tree, as "d/name/uri" for
     * folders and "f/name/uri" for files (names cannot hold '/').
     */
    public static String[] listFolder(String folderUri) {
        ArrayList<String> entries = new ArrayList<>();
        Uri folder = Uri.parse(folderUri);
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(folder,
            DocumentsContract.getDocumentId(folder));
        ContentResolver resolver = mSingleton.getContentResolver();
        String[] columns = {DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                            DocumentsContract.Document.COLUMN_MIME_TYPE};
        try (Cursor cursor = resolver.query(children, columns, null, null, null)) {
            while (cursor != null && cursor.moveToNext()) {
                if (entries.size() >= kMaxDirectoryEntries) return null;
                String id = cursor.getString(0);
                String name = cursor.getString(1);
                boolean directory = DocumentsContract.Document.MIME_TYPE_DIR.equals(cursor.getString(2));
                Uri child = DocumentsContract.buildDocumentUriUsingTree(folder, id);
                entries.add((directory ? "d/" : "f/") + name + "/" + child);
            }
        } catch (Exception e) {
            return null;
        }
        return entries.toArray(new String[0]);
    }

    /** Creates a folder ("vnd.android.document/directory") or a file in a folder document. */
    public static String create(String folderUri, String name, boolean directory) {
        try {
            Uri created = DocumentsContract.createDocument(mSingleton.getContentResolver(), Uri.parse(folderUri),
                directory ? DocumentsContract.Document.MIME_TYPE_DIR : "application/octet-stream", name);
            return created != null ? created.toString() : null;
        } catch (Exception e) {
            return null;
        }
    }

    /** A file descriptor the caller owns for a document, mode "r" or "w", or -1. */
    public static int openDocument(String uri, String mode) {
        try {
            ParcelFileDescriptor descriptor =
                mSingleton.getContentResolver().openFileDescriptor(Uri.parse(uri), mode.equals("w") ? "wt" : mode);
            return descriptor != null ? descriptor.detachFd() : -1;
        } catch (Exception e) {
            return -1;
        }
    }
}
