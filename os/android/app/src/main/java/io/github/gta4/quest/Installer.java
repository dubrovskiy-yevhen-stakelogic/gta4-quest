package io.github.gta4.quest;

import android.Manifest;
import android.app.Activity;
import android.content.ContentUris;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.MediaStore;
import android.provider.Settings;
import android.system.Os;
import android.util.Log;

import org.json.JSONObject;

import java.io.File;

/**
 * The game installer for the launcher: the same native code as the in-game
 * installer (libliberty_install.so, gta4-recomp/src/android/android_install_jni.cpp),
 * one installation per process at a time, plus what the launcher needs around
 * it - file permissions and turning picked documents into file paths.
 */
final class Installer {

    private static final String TAG = "LibertyInstall";

    /** A base-game source check: whether it is supported and what was found. */
    static final class Inspection {
        final boolean supported;
        final String summary;
        final String diagnostics;

        Inspection(boolean supported, String summary, String diagnostics) {
            this.supported = supported;
            this.summary = summary;
            this.diagnostics = diagnostics;
        }
    }

    private static boolean sLoaded;
    private static String sLoadError;

    /** The running or last installation of this process. */
    private static Thread sThread;
    private static volatile boolean sRunning;
    private static volatile String sResult;

    private Installer() {}

    static native String nativeInspect(String path);
    static native String nativeInstallState(String gameRoot);
    static native String nativeInstall(String game, String update, String tlad, String tbogt,
                                       String installRoot);
    static native long[] nativeProgress();
    static native void nativeCancel();

    /**
     * Loads the native installer and points it at the title resources (the
     * RPF key) copied out of the APK. False when it cannot be used; see
     * {@link #loadError()}.
     */
    static synchronized boolean load(Context context) {
        if (sLoaded) return true;
        try {
            File resources = QuestActivity.syncResources(context);
            Os.setenv("REX_RESOURCES_DIR", resources.getAbsolutePath(), true);
            System.loadLibrary("liberty_install");
            sLoaded = true;
        } catch (Throwable e) {
            sLoadError = e.getMessage();
            Log.e(TAG, "native installer unavailable", e);
        }
        return sLoaded;
    }

    static String loadError() {
        return sLoadError;
    }

    /** The folder the game is installed into (files/LibertyRecomp). */
    static File installRoot(File dataRoot) {
        return new File(dataRoot, "gta4-quest");
    }

    /** Null when the installed game can start, otherwise why not. */
    static String installState(File dataRoot) {
        String reason = nativeInstallState(new File(installRoot(dataRoot), "game").getAbsolutePath());
        return reason == null || reason.isEmpty() ? null : reason;
    }

    static Inspection inspect(String path) {
        try {
            JSONObject json = new JSONObject(nativeInspect(path));
            return new Inspection(json.optBoolean("supported"), json.optString("summary"),
                    json.optString("diagnostics"));
        } catch (Exception e) {
            return new Inspection(false, "The source could not be checked: " + e.getMessage(), "");
        }
    }

    // -------------------------------------------------------------- the job

    static synchronized boolean start(String game, String update, String tlad, String tbogt,
                                      File dataRoot) {
        if (sRunning) return false;
        sRunning = true;
        sResult = null;
        File root = installRoot(dataRoot);
        //noinspection ResultOfMethodCallIgnored
        root.mkdirs();
        sThread = new Thread(() -> {
            String error;
            try {
                error = nativeInstall(nz(game), nz(update), nz(tlad), nz(tbogt),
                        root.getAbsolutePath());
            } catch (Throwable e) {
                error = "The installer stopped: " + e.getMessage();
            }
            sResult = error == null ? "" : error;
            sRunning = false;
        }, "GameInstall");
        sThread.start();
        return true;
    }

    static boolean running() {
        return sRunning;
    }

    /** Null while nothing finished; "" after a success; the error otherwise. */
    static String takeResult() {
        String result = sResult;
        sResult = null;
        return result;
    }

    static long[] progress() {
        return sLoaded ? nativeProgress() : new long[] {0, 0};
    }

    static void cancel() {
        if (sLoaded) nativeCancel();
    }

    private static String nz(String value) {
        return value == null ? "" : value;
    }

}
