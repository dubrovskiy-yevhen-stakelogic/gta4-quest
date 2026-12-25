# Building gta4-quest

The source kit builds the Quest mod on Windows. Players use the Hub
release and import their own game inside GTA IV VR.

## Supported files

| Xbox 360 USA | Bytes | SHA-256 |
| --- | ---: | --- |
| GTA IV disc image | 7,835,492,352 | `9b44b402dae25079766427ae8d5a810f7853c15b916fd8e43f860917d8e35b86` |
| Title Update 8, media 6AC07221 | 3,715,072 | `b5d5ae820a7461db10048e44d6723fd4e4566b042932bedf60db2855bee95be4` |

Keep the STFS package intact. Its original filename is
`TU_1A581VI_000000K000000.0000000000205`. The first-run installer reads
the two documents you select, verifies them while copying, installs into
the app's own directory. The disc image is read in place; a temporary
copy is made only for sources that cannot be read directly, such as a cloud
drive, and removed on success. Your original files stay.

## Developer build

Use a short path on NTFS. Install Git for Windows, Python 3.12, CMake
3.29 or newer, Ninja, JDK 21, Android SDK 35 with Build Tools 35.0.0
and NDK r29 (`29.0.14206865`). Set `ANDROID_HOME` and `JAVA_HOME`
if necessary. The first build needs network access for pinned source
dependencies, shader tools and Gradle.

**Private input requirement.** Compiling the native game requires the
matching generated translation units, stock shader caches, RPF resource
and game UI resources. These files are deliberately absent from the
source archive. A disc and update alone are sufficient for the player
installer but cannot regenerate these build inputs with this kit.
The complete input list and hashes are in `tools/kit/inputs.json` in the
export. Use a local prepared input directory with the listed paths.
Never publish this
directory or your working build tree.

In the extracted kit, run the following in Git Bash.

```bash
python tools/kit/prepare.py --verify
python tools/kit/prepare.py --inputs C:/private/gta4-inputs
bash BUILD.sh
```

`--verify` checks the pristine source manifest offline. The second command
copies verified local inputs and fetches pinned repositories. To reuse
existing dependency checkouts, add `--cache C:/path/to/checkout`.
After setup, `BUILD.bat` also works. Use `JOBS=4 bash BUILD.sh` on a
machine with less memory. The build runs the driver proxy, native build,
Gradle and APK checks. It never contacts a headset.

The debug APK is at
`os/android/app/build/outputs/apk/debug/app-debug.apk`.
The debug key belongs to your build machine. Do not install a debug build
over a release or uninstall a build with saves you need.

## One-file first launch

The native runtime targets TU8. It cannot use the retail executable on
its own. After staging the native libraries with BUILD.bat, run one of
these commands from the kit with JAVA_HOME set to the Windows JDK path.

```bash
python tools/kit/iso.py --local "C:/private/TU_1A581VI_000000K000000.0000000000205"
python tools/kit/iso.py --url "$APPROVED_TU8_HTTPS_URL"
```

- The first command packages your verified update inside a personal
  debug APK in `out/private/`. Select just the ISO, even offline.
  Keep this APK private. Hub release tooling rejects this variant.
- The second command requires an authorized direct HTTPS endpoint for
  the exact TU8 package. No endpoint ships in this kit. The builder
  verifies the file, then embeds only its URL in an unsigned release
  candidate in `out/hub/`. Use a stable public URL without tokens or
  redirects. The app downloads TU8 after ISO verification and checks
  the byte count and SHA-256 again. If this fails, select TU8 manually.
- Plain BUILD.bat keeps the manual two-file flow. No update is included
  in the source ZIP. Use a consistent package signing key for updates.

## VR Mods Hub

The Hub's RDR1 recipe expects an installed Android game with split APKs.
GTA IV has Xbox 360 inputs. The Hub handles the Quest app through its
release: a `.vrmod` file with the signed app. The app handles the two
game files on first launch.
Its package is `io.github.gta4.quest`.

VR Mods Hub 0.2.0 already lists GTA IV VR. For an older Hub checkout without
the entry, generate the prerelease catalog patch.

```bash
python tools/kit/hub.py C:/src/vr-mods-hub --out out/hub.patch
git -C C:/src/vr-mods-hub apply --check "$PWD/out/hub.patch"
```

This creates a source-only card, artwork entry and Android package query.
It leaves the Hub checkout untouched.

For release engineering, `VARIANT=release bash BUILD.sh` builds an unsigned
APK. Local builds embed material from private inputs. Review the package
contents and distribution permissions before publishing anything.
`tools/kit/release.ps1` signs it as `out/release/gta4-quest-<version>.apk`,
packs that as `out/release/VRMods-gta4-quest-<version>.vrmod` and prints the
signer and the SHA-256 of the pack. Publish only the `.vrmod` file. Keep the key folder outside the tree and
back it up. Use the same signing identity for every update and increase
versionCode.
Generate the installable catalog patch from the signed artifact.

```bash
python tools/kit/hub.py C:/src/vr-mods-hub \
  --apk C:/releases/gta4-quest-0.1.0.apk \
  --pack C:/releases/VRMods-gta4-quest-0.1.0.vrmod --signer "$RELEASE_CERT_SHA256" \
  --build-tools "$ANDROID_HOME/build-tools/35.0.0" --out out/hub-release.patch
```

The tool checks the release certificate against the independently supplied
SHA-256, package, build type, version and filename. It records the Android
version, certificate fingerprint and digest of the `.vrmod` for Hub verification.
The release tag is `v0.1.0` for version `0.1.0`. Applying the patch, building
and releasing the Hub, and publishing the `.vrmod` are separate steps.
Test first install, a rejected input, launch, save and in-place update on
a headset before announcing availability.
