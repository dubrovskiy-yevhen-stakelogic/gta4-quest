"""Check Quest-specific Java, loader, JNI and asset requirements in a built APK."""
from pathlib import Path
import sys
import zipfile


def check(path, private=False):
    with zipfile.ZipFile(path) as z:
        entries = set(z.namelist())
        if len(entries) != len(z.namelist()):
            raise SystemExit("Duplicate APK entries")
        if any(n.startswith("assets/gta4_local/") for n in entries) != private:
            raise SystemExit("Private TU8 assets are only allowed in the offline personal build.")
        if private and "assets/gta4_update.url" in entries:
            raise SystemExit("Unexpected network configuration in local build.")
        required = {"assets/default_args.txt", "assets/default_vr_settings.txt", "assets/Resources/aes_key.bin",
                    "assets/Resources/font_atlases/font1.png", "classes.dex"}
        missing = required - entries
        if missing or not any(n.startswith("assets/Resources/button_prompts/") for n in entries):
            raise SystemExit(f"Missing Quest resources or button prompts. Missing entries {missing}")
        if any(n.lower().endswith((".iso", ".xex", ".xexp", ".rpf", ".jks", ".pem", ".keystore"))
               for n in entries):
            raise SystemExit("Unexpected disc, executable, archive or signing files in APK.")
        dex = b"".join(z.read(n) for n in entries if n.startswith("classes") and n.endswith(".dex"))
        for cls in ("QuestActivity", "LauncherActivity", "DriverBridge", "Installer"):
            if ("Lio/github/gta4/quest/" + cls + ";").encode() not in dex:
                raise SystemExit(f"Missing Java class {cls}")
        for lib, methods in (
            ("libliberty_install.so", ("Installer_nativeInstallState", "Installer_nativeInstall",
                                       "Installer_nativeProgress", "Installer_nativeCancel")),
            ("libvulkan.so", ("DriverBridge_nativeInit",)),
        ):
            binary = z.read("lib/arm64-v8a/" + lib)
            for method in methods:
                if b"Java_io_github_gta4_quest_" + method.encode() + b"\0" not in binary:
                    raise SystemExit(f"Missing {method} in {lib}")
        for lib in ("libopenxr_loader", "libmain", "librexruntime", "librexgpu-gta4-native",
                    "librexgpu-xenos", "libSDL3", "libmain_hook", "libhook_impl",
                    "libc11_threads_compat", "libc++_shared"):
            if "lib/arm64-v8a/" + lib + ".so" not in entries:
                raise SystemExit(f"Missing {lib}.so")
    print("Quest packaging checks passed. Local APK includes private runtime resources.")


if __name__ == "__main__":
    check(Path(sys.argv[1]))
