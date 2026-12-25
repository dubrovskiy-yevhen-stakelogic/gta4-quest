package io.github.gta4.quest;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.BufferedReader;
import java.io.InputStreamReader;
import android.view.View;
import java.util.Locale;
import java.util.concurrent.Executors;

/** First run uses the system document picker. Existing installs go directly to OpenXR. */
public final class LauncherActivity extends Activity {
    private static final long[] SIZES = GameInputs.SIZE;
    private static final String[] LABELS = GameInputs.LABEL;
    private static volatile boolean autoFailed;
    private boolean localUpdate;
    private String updateUrl;
    /** Files in the install folder that passed the check. They are used where they are, without a copy. */
    private static final boolean[] checked = new boolean[2];
    private static volatile boolean pcStopped;
    /** The disc image the player picked, read where it is. Stays open until the installation ends. */
    private static volatile android.os.ParcelFileDescriptor picked;
    private String reported;
    private static final java.util.concurrent.ExecutorService WORKER = Executors.newSingleThreadExecutor();
    private static volatile boolean busy;
    private static volatile String status = "Select your two Xbox 360 files. Keep the app open while it copies them.";
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Button[] pick = new Button[2];
    private File dataRoot;
    private TextView note;
    private Button install;
    private boolean available;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        dataRoot = getExternalFilesDir(null);
        if (dataRoot == null) dataRoot = getFilesDir();
        ScrollView page = new ScrollView(this);
        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setGravity(Gravity.CENTER_HORIZONTAL);
        int pad = (int) (32 * getResources().getDisplayMetrics().density);
        panel.setPadding(pad, pad, pad, pad);
        page.addView(panel);
        setContentView(page);
        TextView title = new TextView(this);
        title.setText("GTA IV VR   /   Quest");
        title.setTextSize(30);
        title.setTextColor(0xff33e3ad);
        panel.addView(title);
        note = new TextView(this);
        note.setGravity(Gravity.CENTER);
        note.setTextSize(18);
        note.setPadding(0, pad / 2, 0, pad / 2);
        panel.addView(note);
        for (int i = 0; i < 2; i++) {
            int slot = i;
            pick[i] = new Button(this);
            pick[i].setOnClickListener(v -> choose(slot));
            panel.addView(pick[i]);
        }
        install = new Button(this);
        install.setText("Install game");
        install.setOnClickListener(v -> startInstall());
        panel.addView(install);
        try (InputStream ignored = getAssets().open(GameInputs.LOCAL)) {
            localUpdate = true;
        } catch (IOException missing) {
            try (BufferedReader reader = new BufferedReader(
                    new InputStreamReader(getAssets().open(GameInputs.REMOTE), "UTF-8"))) {
                updateUrl = reader.readLine();
            } catch (IOException manual) { /* Two-file offline install. */ }
        }
        if (automatic() && !busy && !Installer.running())
            status = "Select your USA Xbox 360 ISO. Title Update 8 will be " +
                    (localUpdate ? "verified locally." : "downloaded and verified.");
        available = Installer.load(this);
        if (!available) status = "Cannot load the installer. " + Installer.loadError();
        else if (!busy && !Installer.running()) {
            if (Installer.installState(dataRoot) == null) {
                finishImport();
            } else {
                // Recover space after a process death during a multi-GB copy.
                for (int slot = 0; slot < 2; slot++) partial(slot).delete();
            }
        }
    }

    private void finishImport() {
        input(0).delete();
        input(1).delete();
        release();
        if (pcMarker().isFile()) {
            // The PC installer copied these files here. Files the player placed here stay.
            local(0).delete();
            local(1).delete();
            pcStatus().delete();
            pcMarker().delete();
        }
        play();
    }

    private void play() {
        startActivity(new Intent(this, QuestActivity.class).setAction(Intent.ACTION_MAIN)
                .addCategory("com.oculus.intent.category.VR")
                .addCategory("org.khronos.openxr.intent.category.IMMERSIVE_HMD"));
        finish();
    }

    private File input(int i) {
        return new File(getFilesDir(), i == 0 ? "disc.iso" : "TU_1A581VI_000000K000000.0000000000205");
    }

    private File local(int slot) {
        return new File(new File(dataRoot, "install"), input(slot).getName());
    }

    /** Written last by the PC installer: both files are complete, install without further input. */
    private File pcMarker() {
        return new File(new File(dataRoot, "install"), "from-pc");
    }

    /** The PC installer shows this line while it waits. */
    private File pcStatus() {
        return new File(new File(dataRoot, "install"), "status.txt");
    }

    private File link() {
        return new File(getFilesDir(), "picked.iso");
    }

    private boolean ready(int slot) {
        return input(slot).length() == SIZES[slot] || slot == 0 && picked != null
                || checked[slot] && local(slot).length() == SIZES[slot];
    }

    private File source(int slot) {
        if (input(slot).length() == SIZES[slot]) return input(slot);
        return slot == 0 && picked != null ? link() : local(slot);
    }

    private void release() {
        android.os.ParcelFileDescriptor old = picked;
        picked = null;
        link().delete();
        try { if (old != null) old.close(); } catch (IOException ignored) { }
    }

    /** Uses the picked disc image without a copy. False when it can only be copied, for example from a cloud drive. */
    private boolean attach(Uri uri) throws Exception {
        android.os.ParcelFileDescriptor file;
        try {
            file = getContentResolver().openFileDescriptor(uri, "r");
        } catch (Exception e) {
            return false;
        }
        if (file == null) return false;
        boolean keep = false;
        try {
            if (file.getStatSize() != SIZES[0]) return false;
            link().delete();
            android.system.Os.symlink("/proc/self/fd/" + file.getFd(), link().getPath());
            if (!Installer.inspect(link().getPath()).supported) return false;
            try (InputStream in = new java.io.FileInputStream(file.getFileDescriptor())) {
                GameInputs.verify(0, in, null, pct ->
                        status = "Checking " + LABELS[0] + "   " + pct + "%");
            }
            picked = file.getFileDescriptor().valid() ? file : null;
            keep = picked != null;
            return keep;
        } catch (android.system.ErrnoException e) {
            return false;
        } finally {
            if (!keep) { link().delete(); file.close(); }
        }
    }

    private File partial(int slot) {
        return new File(getFilesDir(), input(slot).getName() + ".part");
    }

    private void choose(int slot) {
        if (busy || Installer.running()) return;
        if (local(slot).isFile()) {
            check(slot);
            return;
        }
        try {
            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                    .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), slot + 1);
        } catch (android.content.ActivityNotFoundException e) {
            status = "No file picker. Copy the file to " + local(slot).getPath() + " and select again.";
        }
    }

    @Override protected void onActivityResult(int request, int result, Intent intent) {
        super.onActivityResult(request, result, intent);
        if (request < 1 || request > 2 || result != RESULT_OK || intent == null
                || intent.getData() == null || busy || Installer.running()) return;
        copy(request - 1, intent.getData());
    }

    private boolean automatic() {
        return !autoFailed && (localUpdate || updateUrl != null);
    }

    private InputStream open(Uri uri) throws IOException {
        if (uri != null) return getContentResolver().openInputStream(uri);
        return localUpdate ? getAssets().open(GameInputs.LOCAL) : GameInputs.download(updateUrl);
    }

    /** The size of a picked document, or -1 when its provider does not tell. */
    private long size(Uri uri) {
        if (uri == null) return -1;
        try (android.database.Cursor row = getContentResolver().query(uri,
                new String[] {android.provider.OpenableColumns.SIZE}, null, null, null)) {
            return row != null && row.moveToFirst() && !row.isNull(0) ? row.getLong(0) : -1;
        } catch (RuntimeException e) {
            return -1;
        }
    }

    private void copy(int slot, Uri uri) {
        File file = input(slot);
        busy = true;
        WORKER.execute(() -> {
            File temp = partial(slot);
            try {
                long size = size(uri);
                if (size > 0 && size != SIZES[slot])
                    throw new IOException(String.format(Locale.ROOT, "This is not the supported %s: %,d bytes instead of %,d.",
                            LABELS[slot], size, SIZES[slot]));
                if (slot == 0 && attach(uri)) {
                    status = LABELS[slot] + " verified.";
                    return;
                }
                if (file.getParentFile().getUsableSpace() < SIZES[slot] + 8_000_000_000L)
                    throw new IOException("Free space for a copy of this file and 8 GB for the installation.");
                try (InputStream in = open(uri);
                     FileOutputStream out = new FileOutputStream(temp)) {
                    GameInputs.verify(slot, in, out, pct ->
                            status = "Checking " + LABELS[slot] + "   " + pct + "%");
                }
                if (!temp.renameTo(file)) throw new IOException("Cannot save the verified file.");
                status = LABELS[slot] + " verified.";
            } catch (Exception e) {
                if (uri == null) autoFailed = true;
                status = "Import failed. " + e.getMessage() + (uri == null ? " Select TU8 to continue." : "");
            } finally {
                temp.delete();
                busy = false;
            }
        });
    }

    /** Checks a file in the install folder and uses it in place. */
    private void check(int slot) {
        busy = true;
        WORKER.execute(() -> {
            try (InputStream in = new java.io.FileInputStream(local(slot))) {
                GameInputs.verify(slot, in, null, pct ->
                        status = "Checking " + LABELS[slot] + "   " + pct + "%");
                checked[slot] = true;
                status = LABELS[slot] + " verified.";
            } catch (Exception e) {
                pcStopped = true;
                status = "Import failed. " + e.getMessage();
            } finally {
                busy = false;
            }
        });
    }

    private void startInstall() {
        if (busy || Installer.running() || !available) return;
        if (Installer.installState(dataRoot) == null) { play(); return; }
        if (dataRoot.getUsableSpace() < 8_000_000_000L) {
            pcStopped = true;
            status = "Free at least 8 GB for installation.";
            return;
        }
        Installer.start(source(0).getPath(), source(1).getPath(), null, null, dataRoot);
    }

    @Override protected void onResume() {
        super.onResume();
        if (!isFinishing()) refresh();
    }

    @Override protected void onPause() {
        ui.removeCallbacksAndMessages(null);
        super.onPause();
    }

    private void refresh() {
        boolean running = Installer.running();
        boolean locked = busy || running;
        if (locked) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (running) {
            long[] p = Installer.progress();
            status = p[1] > 0 ? "Installing game   " + p[0] * 100 / p[1] + "%" : "Checking game files…";
        } else if (available) {
            String result = Installer.takeResult();
            if (result != null) {
                if (result.isEmpty() && Installer.installState(dataRoot) == null) {
                    finishImport();
                    return;
                }
                pcStopped = true;
                status = "Installation failed. " + result;
            }
        }
        if (available && !locked && !pcStopped && pcMarker().isFile()) {
            if (!ready(0) && local(0).isFile()) check(0);
            else if (!ready(1) && local(1).isFile()) check(1);
            else if (ready(0) && ready(1)) startInstall();
            locked = busy || Installer.running();
        }
        if (available && !locked && automatic() && input(0).length() == SIZES[0]
                && input(1).length() != SIZES[1]) {
            status = localUpdate ? "Verifying Title Update 8…" : "Downloading Title Update 8…";
            copy(1, null);
            locked = busy;
        }
        pick[1].setVisibility(automatic() ? View.GONE : View.VISIBLE);
        note.setText(status);
        if (pcMarker().isFile() && !status.equals(reported)) {
            reported = status;
            try (FileOutputStream out = new FileOutputStream(pcStatus())) {
                out.write(((pcStopped ? "FAILED " : "") + status).getBytes("UTF-8"));
            } catch (IOException ignored) { }
        }
        boolean ready = available && !locked;
        for (int i = 0; i < 2; i++) {
            boolean ok = ready(i);
            pick[i].setText((ok ? "✓  " : "Select  ") + LABELS[i]);
            pick[i].setEnabled(available && !locked && !ok);
            ready &= ok;
        }
        install.setEnabled(ready);
        ui.postDelayed(this::refresh, 350);
    }
}
