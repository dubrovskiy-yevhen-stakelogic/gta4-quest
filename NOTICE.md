# Third-party notices

GTA IV VR for Quest is maintained by Yevhen Dubrovskyi. The Quest work
includes the OpenXR integration, stereo rendering, VR camera, controller
interaction, driving, HUD and performance work.

## Native runtime and Android support

- [Liberty Recompiled](https://github.com/OZORDI/LibertyRecomp) by OZORDI
  and contributors made the native Xbox 360 execution path possible.
  This project retains and modifies title integration, renderer, shaders,
  hooks and installer code from that work.
- [LibertyRecompAndroid](https://github.com/vaduur/LibertyRecompAndroid)
  by vaduur and contributors provided the Android arm64 port, native build
  scripts, SDL host, Vulkan integration and performance work adapted here.
  Code inherited from Liberty Recompiled and this port stays under the
  GNU GPL v3; its text is included in [COPYING](COPYING).
- [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) by Tom Clay,
  including work from Xenia by Ben Vanik and contributors.
  See [the SDK license](glue/rexglue-sdk-main/LICENSE).
- [nfsmw-nx](https://github.com/StevensND/nfsmw-nx) by StevensND
  informed thread placement and frame waits. The direct-call tool adapts
  its `llamadas_directas.py`.

## Quest and graphics

- Khronos OpenXR 1.1.43 headers and Android loader, Apache 2.0.
  See [LICENSE](quest/vendor/openxr/LICENSE) and [loader notices](quest/vendor/openxr/lib/COPYING.adoc).
- Open Sans, [SIL Open Font License](quest/xr/fonts/OFL-OpenSans.txt).
- [SMAA](https://github.com/iryoku/smaa) by Jorge Jimenez, Jose I.
  Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez, MIT.
  GTA IV FusionFix post-processing references retain their GPL notices.
- Vulkan proxy adapted from [skate3-android](https://github.com/andrewnakas/skate3-android)
  and [skate3-pocket](https://github.com/AlanConstantino/skate3-pocket).
  See [provenance and notices](os/android/native/PROVENANCE.md),
  [libadrenotools](os/android/native/vendor/libadrenotools/LICENSE)
  and [liblinkernsbypass](os/android/native/vendor/libadrenotools/lib/linkernsbypass/LICENSE).
- SDL3, FFmpeg, libmspack, Vulkan headers, glslang, SPIRV-Tools, zstd,
  smol-v and supporting libraries are fetched at pinned revisions. Their
  copyright notices and licenses remain with each dependency. Some small
  libraries are copied into `glue/rexglue-sdk-main/thirdparty`, among them
  [disruptorplus](https://github.com/lewissbaker/disruptorplus) and
  [tiny-AES-c](https://github.com/kokke/tiny-AES-c).

The source archive excludes the disc, title update, the bulk generated game code
(a few hooked functions remain in `gta4-recomp/src`),
stock shader caches, game fonts, button prompts, private build inputs
and signing keys. No license to the game is granted.
