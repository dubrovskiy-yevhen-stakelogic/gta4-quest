"""Package staged native libraries for one-file installation on Quest."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from urllib.parse import urlsplit
from urllib.request import build_opener, HTTPRedirectHandler
import zipfile

from check_apk import check

ROOT = Path(__file__).resolve().parents[2]
ANDROID = ROOT / "os/android"
TU8 = "b5d5ae820a7461db10048e44d6723fd4e4566b042932bedf60db2855bee95be4"
SIZE = 3715072


class DirectOnly(HTTPRedirectHandler):
    def redirect_request(self, *args):
        return None


def verify(data):
    if len(data) != SIZE or hashlib.sha256(data).hexdigest() != TU8:
        raise SystemExit("Expected GTA IV USA TU8, media 6AC07221.")


def package(args):
    local = args.local is not None
    if local:
        with args.local.open("rb") as stream:
            update = stream.read(SIZE + 1)
        verify(update)
    else:
        url = urlsplit(args.url)
        if (url.scheme != "https" or not url.hostname or url.username is not None
                or url.query or url.fragment or not args.url.isascii() or any(ord(c) <= 32 for c in args.url)):
            raise SystemExit("Supply a direct HTTPS URL without credentials, tokens or redirects.")
        with build_opener(DirectOnly).open(args.url, timeout=30) as response:
            if response.status != 200:
                raise SystemExit("Update unavailable.")
            verify(response.read(SIZE + 1))
    if not (ANDROID / "app/src/main/jniLibs/arm64-v8a/libmain.so").is_file():
        raise SystemExit("Stage native libraries with BUILD.bat first.")
    variant = "debug" if local else "release"
    folder = ROOT / "out" / ("private" if local else "hub")
    folder.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        assets = Path(tmp)
        if local:
            (assets / "gta4_local").mkdir()
            (assets / "gta4_local/TU8").write_bytes(update)
        else:
            (assets / "gta4_update.url").write_text(args.url + "\n", encoding="ascii")
        java = Path(os.environ["JAVA_HOME"]) / "bin/java.exe"
        subprocess.run([java, "-classpath", "gradle/wrapper/gradle-wrapper.jar",
                        "org.gradle.wrapper.GradleWrapperMain", "--no-daemon",
                        "-Pgta4UpdateAssets=" + assets.as_posix(), ":app:assemble" + variant.title()],
                       cwd=ANDROID, check=True)
        apk = ANDROID / "app/build/outputs/apk" / variant / (
            "app-debug.apk" if local else "app-release-unsigned.apk")
        check(apk, private=local)
        with zipfile.ZipFile(apk) as archive:
            if local:
                verify(archive.read("assets/gta4_local/TU8"))
            elif archive.read("assets/gta4_update.url").decode().strip() != args.url:
                raise SystemExit("Wrong update URL in APK.")
        output = folder / ("gta4-quest-local-iso.apk" if local else "gta4-quest-unsigned.apk")
        shutil.copyfile(apk, output)
        print(output, "PRIVATE - do not publish" if local else "Unsigned Hub candidate")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--local", type=Path, help="Personal TU8 for an offline debug APK")
    source.add_argument("--url", help="Approved public TU8 HTTPS endpoint, verified before building")
    package(parser.parse_args())
