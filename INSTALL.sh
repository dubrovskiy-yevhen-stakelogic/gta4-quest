#!/usr/bin/env bash
# Installs GTA IV VR on a Quest 3 or Quest 3S from Linux or macOS: the app, your disc image and Title Update 8.
# Run it again later to update the app. Saves and settings stay.
#
#   ./INSTALL.sh [--apk FILE] [--iso FILE] [--update FILE] [--serial ID] [--boost-only]
#
# Needs adb (Android Platform Tools), curl and unzip. Without --apk it uses gta4-quest-*.apk next to this file,
# then a local build, then the release named in tools/pc/release.txt, downloaded from GitHub.
set -euo pipefail
cd "$(dirname "$0")"
PKG=io.github.gta4.quest
FILES=/sdcard/Android/data/$PKG/files
ISO_SIZE=7835492352 ISO_SHA=9b44b402dae25079766427ae8d5a810f7853c15b916fd8e43f860917d8e35b86
TU_NAME=TU_1A581VI_000000K000000.0000000000205
TU_SIZE=3715072 TU_SHA=b5d5ae820a7461db10048e44d6723fd4e4566b042932bedf60db2855bee95be4
apk='' iso='' update='' serial='' boost_only=''
die() { echo "ERROR: $*" >&2; exit 1; }
while [ $# -gt 0 ]; do
  case $1 in
    --apk|--iso|--update|--serial) [ $# -ge 2 ] || die "$1 needs a value"; printf -v "${1#--}" %s "$2"; shift 2 ;;
    --boost-only) boost_only=1; shift ;;
    *) die "Unknown option $1" ;;
  esac
done
sha() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -c1-64; }
size() { wc -c < "$1" | tr -d ' '; }
command -v adb >/dev/null || die "adb was not found. Install Android Platform Tools."
if [ -z "$serial" ]; then
  adb wait-for-device
  serial=$(adb devices | awk '$2 == "device" {print $1}')
  [ "$(printf '%s\n' "$serial" | wc -l)" -eq 1 ] || die "Several devices are connected. Add --serial ID."
fi
adb_() { adb -s "$serial" "$@"; }
sh_() { adb_ shell "$@" </dev/null | tr -d '\r'; }
model=$(sh_ getprop ro.product.model)
case $model in "Quest 3"|"Quest 3S") echo "Headset: $model" ;; *) die "GTA IV VR runs on Quest 3 and Quest 3S. This device reports '$model'." ;; esac

boost() {
  adb_ push tools/pc/gta4-boost.sh /data/local/tmp/gta4-boost.sh >/dev/null
  sh_ "sh /data/local/tmp/gta4-boost.sh start"; sleep 2
  sh_ "sh /data/local/tmp/gta4-boost.sh status"
}
if [ -n "$boost_only" ]; then boost; exit; fi

if [ -z "$apk" ]; then apk=$(ls -t gta4-quest-*.apk 2>/dev/null | head -1 || true); fi
built=os/android/app/build/outputs/apk/debug/app-debug.apk
if [ -z "$apk" ] && [ -f "$built" ]; then apk=$built; fi
if [ -z "$apk" ]; then
  # The release is a .vrmod file: a ZIP with the signed app that VR Mods Hub installs too.
  rel() { sed -n "s/^$1=//p" tools/pc/release.txt | tr -d '\r'; }
  version=$(rel version) pack=$(rel file) pack_sha=$(rel sha256)
  work=${XDG_CACHE_HOME:-$HOME/.cache}/gta4-quest; mkdir -p "$work"
  command -v unzip >/dev/null || die "unzip was not found. Install it and run this file again."
  if [ -f "$pack" ] && [ "$(sha "$pack")" = "$pack_sha" ]; then cp "$pack" "$work/$pack"; fi
  if [ ! -f "$work/$pack" ] || [ "$(sha "$work/$pack")" != "$pack_sha" ]; then
    echo "Downloading $pack (about 50 MB)..."
    curl -fL --retry 3 -o "$work/$pack.part" "https://github.com/dubrovskiy-yevhen-stakelogic/gta4-quest/releases/download/v$version/$pack" ||
      die "The app could not be downloaded from GitHub. Download $pack in a browser, put it next to this file and run it again."
    [ "$(sha "$work/$pack.part")" = "$pack_sha" ] || die "The downloaded $pack failed its SHA-256 check."
    mv "$work/$pack.part" "$work/$pack"
  fi
  apk=$work/gta4-quest-$version.apk
  unzip -p "$work/$pack" '*.apk' > "$apk"
fi
[ -f "$apk" ] || die "APK not found: $apk"

installed=$(sh_ "[ -f $FILES/gta4-quest/game/default.xex ] && [ -d $FILES/gta4-quest/game/update ] && echo yes || true")
check() {  # check <file> <size> <sha> <name>
  echo "Checking $4..."
  [ -f "$1" ] && [ "$(size "$1")" = "$2" ] && [ "$(sha "$1")" = "$3" ] || die "'$1' is not the supported $4. See BUILDING.md."
}
if [ "$installed" != yes ]; then
  [ -n "$iso" ] || read -r -p "Path to your GTA IV disc image (Xbox 360, USA, .iso): " iso
  [ -n "$update" ] || read -r -p "Path to your Title Update 8 ($TU_NAME): " update
  check "$iso" $ISO_SIZE $ISO_SHA "GTA IV disc image"
  check "$update" $TU_SIZE $TU_SHA "Title Update 8"
  free=$(sh_ "df -k /sdcard | tail -1 | awk '{print \$4}'")
  [ "$free" -ge 17000000 ] || die "The headset needs 17 GB of free space for the installation. About 8 GB are free again afterwards."
fi

echo "Installing $apk..."
adb_ install -r "$apk"
if [ "$installed" != yes ]; then
  sh_ "am force-stop $PKG; mkdir -p $FILES/install && chmod 2777 $FILES/install; rm -f $FILES/install/from-pc $FILES/install/status.txt"
  # 2777: without the inherited group Android refuses files that adb writes into an app's folder.
  # The small file goes first, so a refusal shows at once and not after the disc image.
  adb_ push "$update" "$FILES/install/$TU_NAME"
  adb_ push "$iso" "$FILES/install/disc.iso"
  sh_ "chmod 666 $FILES/install/*; echo 1 > $FILES/install/from-pc; chmod 666 $FILES/install/from-pc"
fi
boost
sh_ "am start -n $PKG/.LauncherActivity" >/dev/null
if [ "$installed" != yes ]; then
  echo "Unpacking the game in the headset (several minutes, keep it connected)..."
  last=''
  while [ "$(sh_ "[ -e $FILES/install/from-pc ] && echo wait || echo done")" = wait ]; do
    line=$(sh_ "cat $FILES/install/status.txt 2>/dev/null || true")
    case $line in FAILED*) die "The headset reports: ${line#FAILED }" ;; esac
    [ "$line" = "$last" ] || echo "  $line"
    last=$line; sleep 3
  done
fi
echo "Done. GTA IV VR is starting in the headset."
