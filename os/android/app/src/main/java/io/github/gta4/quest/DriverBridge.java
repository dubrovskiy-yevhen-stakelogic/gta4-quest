package io.github.gta4.quest;

import android.content.Context;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;

/** Initialize the bundled proxy with the headset's system Vulkan driver. */
final class DriverBridge {
    static final String SYSTEM = "system";
    private static native String nativeInit(String nativeDir, String driverDir, String file,
                                            boolean custom, boolean fallback);

    static String initialize(Context context, String mode) {
        if (!SYSTEM.equals(mode)) throw new IllegalArgumentException(mode);
        String dir = context.getApplicationInfo().nativeLibraryDir;
        System.load(new File(dir, "libvulkan.so").getAbsolutePath());
        return nativeInit(dir, context.getFilesDir().getAbsolutePath(), "", false, false);
    }

    static String unusableReason(String status) {
        try {
            JSONObject result = new JSONObject(status);
            if (!result.optBoolean("ok")) return result.optString("error", "Vulkan initialization failed");
            var devices = result.getJSONArray("devices");
            for (int i = 0; i < devices.length(); i++) {
                if (devices.getJSONObject(i).optLong("api_version") >= 0x00402000) return null;
            }
            return "GTA IV VR needs Vulkan 1.2.";
        } catch (JSONException e) {
            return "Cannot read the Vulkan driver status.";
        }
    }
}
