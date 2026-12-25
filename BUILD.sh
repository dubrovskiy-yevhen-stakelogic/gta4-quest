#!/usr/bin/env bash
# Windows host, Git Bash. This command never installs or launches an app.
set -euo pipefail
cd "$(dirname "$0")"
if [[ ! -f SOURCE_MANIFEST.json ]]; then
  echo "Exporting the Quest source kit. Run BUILD.bat inside the exported folder to compile."
  python quest/tools/source_kit/export.py "$@"
  exit
fi
export SERIAL=host-only
export STRIP="${STRIP:-1}"
case "${VARIANT:-debug}" in debug|release) ;; *) echo "Use VARIANT=debug or release"; exit 2 ;; esac
bash os/android/scripts/build_driver_proxy.sh
bash os/android/scripts/build_native.sh "${JOBS:-8}"
bash os/android/scripts/build_apk.sh "${VARIANT:-debug}"
apk="os/android/app/build/outputs/apk/debug/app-debug.apk"
if [[ "${VARIANT:-debug}" == release ]]; then
  apk="os/android/app/build/outputs/apk/release/app-release-unsigned.apk"
fi
python quest/tools/vrcheck/apk_check.py glue/rexglue-sdk-main/thirdparty/sdl3/android-project/app/src/main/java/org/libsdl/app/SDLActivity.java "$apk"
python tools/kit/check_apk.py "$apk"
echo "Built $apk"
