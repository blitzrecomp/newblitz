# Android

Native Classic and Modern Blitz for Android: arm64, Vulkan, sideloaded APKs built on the Mac. Started 2026-10-22.
docs/ANDROID_FEASIBILITY.md has the original research; this doc is how the port actually works and where it stands.

## Status (2026-10-22, emulator only)

Tested in the Android emulator (Android 16 / API 36, arm64 on Apple Silicon):

| | Result |
|---|---|
| Build, APK, install | ✓ Classic 34 MB, Modern 43 MB. Signed, with native libraries aligned for 16 KB pages |
| Launch, resources, app folder | ✓ Resources unpacked on first launch (124 files in ~20 ms) |
| ROM import from the drop folder | ✓ "ok, stored" (a v1.0 dump is updated to v1.1 as it goes in, since 1.0.6) |
| Launcher (RmlUi on Vulkan) | ✓ Draws fully; touch drives it as a mouse |
| Game code, overlays, saves | ✓ Runs; the Controller Pak save is created and reloaded |
| Touch controls | ✓ A and Start reach the game (it advanced to controller select); hidden in menus |
| Home, then back (window lost and replaced) | ✓ The renderer moves to the new window; no errors |
| Weekly rosters via a hub | ✓ Downloaded over the LAN; per-platform pruning and the update notice work |
| Game graphics | ✗ in the emulator (see below). Needs a real device |
| Audio | not heard (the emulator ran with `-no-audio`; a phone without audio now plays on silently) |
| Controllers | the emulator's keyboard shows up as a controller ("qwerty2"); Bluetooth pads untested |
| File picker (Load ROM, Add-Ons) | the system picker via `BlitzActivity.pickFiles`, on its own thread since 1.0.6 (Back/Cancel return cleanly) |

### The emulator can't show the game's graphics

The launcher and touch overlay draw correctly. The game's frames don't, for two different reasons:

- **`-gpu host`** (the Mac's GPU through gfxstream and MoltenVK): RT64's game shaders use large texture and sampler
  arrays. The emulator's MoltenVK can't compile those ("'texture' attribute parameter is out of bounds"), and the
  stream to the host then stalls with a black screen. Real Android GPUs (Adreno, Mali) support these arrays, and the
  three Android ports of other N64Recomp games run them.
- **`-gpu swiftshader_indirect`** (software Vulkan): everything runs, slowly, but the game's frames come out
  thresholded to pure black and white. The UI drawn over them is correct, so this is something in SwiftShader's
  handling of RT64's targets, not the swapchain.

So the emulator is for everything except how the game looks. The first real device (the Retroid Pocket Duo,
Snapdragon) decides graphics. If a real GPU shows problems, the Android ports' notes list known Adreno and Mali
fixes: dual-source blending, flat shading, descriptor pool sizes. See "What other ports learned" below.

## Build and install

One-time setup:
- Install the NDK: `sdkmanager --install "ndk;29.0.14206865"`. Android Studio's SDK is at
  `~/Library/Android/sdk`, and `tools/android/env.sh` finds everything.
- `tools/android/build_deps.sh` builds SDL2 (shared) and FreeType into `build/android/prefix`.
  `tools/android/build.sh` runs it automatically if needed.

Then:
```sh
make android-classic           # build/android/app_classic/ClassicBlitz.apk
make android-modern            # build/android/app_modern/NewBlitz.apk (Modern's content from APP_FOLDER)
make android-install           # adb install -r both (FLAVOUR=classic for one)
```

There's no Gradle. CMake builds the game as `libBlitzRecompiled.so` with the NDK, and `tools/android/build_apk.sh`
assembles the APK with the SDK's tools: javac + d8, aapt2, `zipalign -P 16`, apksigner. The signing key is
`BLITZ_ANDROID_KEYSTORE` (+ `_PASS`, `_ALIAS`), else the SDK's debug key. Keep using the same key: Android only
updates an app signed by the key that installed it.

Packages: `com.blitzrecomp.newblitz` (New Blitz) and `com.blitzrecomp.newblitz.classic` (the old Classic app, `make android-classic`; not built by default). Until 2026-11-04 they had other ids (`<old>.blitzrecomp.modern` and `.classic`): `tools/android/migrate_app_id.sh` moves a device's saves to the new app. minSdk 29 (Android 10), targetSdk 36.

### Emulator

There's an AVD for this, `Blitz_API36`, so your everyday one stays untouched:
```sh
~/Library/Android/sdk/emulator/emulator -avd Blitz_API36 -gpu swiftshader_indirect -no-audio -no-snapshot -no-window
```
`-no-window` keeps a crash-consent dialog from blocking startup after an unclean stop. Screenshots:
`adb exec-out screencap -p > shot.png`. A tap: `adb shell input tap X Y` (the screen is 2400×1080 in landscape).

## How it works

- **Java shell** (`platform/android/java/.../BlitzActivity.java`): SDL's `SDLActivity`, plus:
  - It unpacks the APK's `assets/res` (UI, fonts, packs, Modern's art) to `files/res` once per installed version.
    The game reads ordinary files.
  - It sets `BLITZ_RESOURCES`, `APP_FOLDER_PATH` (the app's external files folder) and `HOME` before SDL loads the
    game. The frontend's path code already honours the first two, so no patch was needed for paths.
  - It provides `httpGet` (HttpURLConnection: the system's TLS and certificates) and `pickFiles` (the system file
    picker; picks are copied into the cache and handed back as paths) to native code through JNI
    (`src/main/platform_android.cpp`). Since 1.0.6 the picker waits on a thread of its own (frontend patch 0055), as
    iOS's does: the button that opened it returns at once, the game and its UI keep running behind the picker, and Back
    or Cancel there comes back as "no files" to the screen the player was on. A pick whose answer never came (the
    activity made again behind the picker) gives way to the next pick instead of waiting for ever.
  - `BlitzFolder` (1.0.6) is a documents provider for the app folder: the Files app lists "New Blitz" in its menu and
    every picker can reach it (Android 11+ hides `Android/data` from file managers). Add-Ons' Open Folder opens it
    (`openAppFolder`: ACTION_VIEW on its root, then `android.provider.action.BROWSE`, then the folder's document).
  - `httpGetProgress` and `networkMetered` (1.0.6): pak downloads with progress, and whether the network is metered
    (the automatic pak downloads leave big ones for Wi-Fi; docs/design/SEASON_PAK.md).
  - It hides the system bars and keeps the screen on.
- **App folder**: `Android/data/<package>/files`, reachable with `adb push` and USB file transfer. A ROM put there is
  imported at startup, as on iOS (Documents) and the PS5 (`/data/blitzrecomp`). Note: a file the adb *shell* creates
  there (`echo > …`) is group-only and the app can't read it. Use `adb push` (world-readable).
- **Window and Vulkan**:
  - The window must be created with `SDL_WINDOW_VULKAN`, or SDL takes the surface for OpenGL and Vulkan fails with
    `NATIVE_WINDOW_IN_USE`.
  - Android surfaces offer RGBA, not BGRA (rt64 patch 0007).
  - Android takes the window away in the background and gives a new one back. `platform_android.cpp` reports each
    change to Plume (`plume_android_set_window`, plume patch 0004), which rebuilds its surface on the new window and
    holds a reference meanwhile.
- **Logs**: everything printed goes to logcat (`adb logcat -s BlitzRecomp`) and to `blitz.log` in the app folder.
  Crash stacks are library+offset (unwinder, `src/main/backtrace_compat.h`); symbolize them with the unstripped
  `build/android/app_*/libBlitzRecompiled.so`.
- **Library patches**: rt64 0007, plume 0004, n64modernruntime 0010 and recompfrontend 0017, all named `-android`.
  zstd's dictionary builder is left out (it needs `qsort_r`, which Android lacks).

## The new app id (2026-11-04)

The packages became `com.blitzrecomp.newblitz` and `com.blitzrecomp.newblitz.classic` (the old ids named a person).
Android treats that as a different app: the new build installs beside the old one, with an empty folder, and both show
in the launcher as New Blitz. To move a device across (the scripts never delete the old app or its data):

1. Install the new build (`make android-modern android-install`, or Blitz Builder). Open it once, quit it. (That first
   start opens Android's "Display over other apps" page and then Blitz Builder: back out of both; the script carries over
   the settings, and the permission when asked.)
2. `tools/android/migrate_app_id.sh` (`--dry-run` first to see what it does). It backs up the old app's saves to
   `build/app_id_migration/android-<serial>-<time>/` on the Mac, then copies them into the new app and checks every file
   by sha256: `saves/` (Controller Paks `*.mpk`, Season saves `*.adv`, the runtime's `.bin`), `savestates/`, `rules/`,
   `tournament.bin`, `checkpoint.bin`, `rosters/` (the saved crews, `crews.json`, live there with the downloaded rosters),
   the Add-Ons (`packs/`, `uniforms/`, `art/`, `announcer/`, `probowl/`, `houston/`), the settings (`*.json`,
   `gfx_limits.txt`) and the stored ROM. Not logs; replays, screenshots and crash dumps only with `--everything` (the
   script names what it leaves out). With a root shell it also gives the files to the
   new app's user and carries over `shared_prefs/blitz_ds.xml` (Swap Screens, Potato Mode), which live in the app's private
   data.
3. Open the new app and check a Season and the settings; then uninstall the old app in Android's Settings.

**The RG DS (GammaOS).** On top of the above, which its root adb does in full:
- `persist.gammaos.dualstack.pkgs` (GammaOS DualStack, both panels as one display) names apps by package: if it lists
  the old id, swap it for `com.blitzrecomp.newblitz` (the script shows the value and sets it, root, with
  `--device-settings` or a yes at its prompt: `setprop persist.gammaos.dualstack.pkgs 'com.dsemu.drastic,com.blitzrecomp.newblitz'`).
  If it only lists `com.dsemu.drastic`, leave it. Never `am start` Blitz while it's on that list.
- "Display over other apps" (the game restarting itself after a crash) is per app: the script copies the old app's
  allow (`appops set com.blitzrecomp.newblitz SYSTEM_ALERT_WINDOW allow`), or allow it in Settings > Apps > New Blitz.
- GammaOS's menu lists the new app as a second New Blitz under Applications until the old one is uninstalled; launch the
  new one from there (`nano_launch` in `tools/android/rgds/h.sh` picks by label: uninstall the old one first).
- `persist.gammaos.nano.ps3xmb.controlcenter` and the other nano switches aren't per app: nothing to change. The script
  lists any other system property or setting that still names the old id.
- The bench's saved copies of the team's settings (`build/rgds_restore/general.json`, `blitz_ds.xml`) go to the new app's
  folders now (`h.sh` uses `com.blitzrecomp.newblitz`).

## Touch controls

`src/main/touch_controls.cpp` is shared with iOS.
- **Layout**: a floating stick on the left half; A, B, TURBO (Z) and R on the right; START at the bottom; MENU (opens
  Settings) at the top left.
- **Input**: SDL finger events become player 1's N64 buttons and stick, merged like the keyboard. The state is
  recomputed from the fingers down on every event, so nothing sticks. A tap shorter than a frame is held until the
  game reads it.
- **When it shows**: hidden while a controller is being used (back at the next touch), while a menu is open (touches
  then work the menu) and before the game starts.
- **Debugging**: each change is logged as `[touch] buttons XXXX`.

## Mali without dual-source blending: the game in white and black (2026-11-29)

A Coosea SN512C (MediaTek MT6835, Mali-G57 MC2, Vulkan 1.3.219, driver r38p1, Android 16) drew the game's whole picture
as pure white with black shapes (title, menus, team select, play), while the app's own UI drew correctly.

- **The cause: no dual-source blending.** Its driver reports `dualSrcBlend` 0 (the RG DS's Mali-G52 and the Surface Duo's
  Adreno 640 report 1). RT64 blends with SRC1 factors, and its raster pixel shader always declares a second output
  (location 0, index 1), 1.0 for a draw that doesn't blend. The validation layer (`BLITZ_VK_VALIDATION=1`) named it: 32
  errors at vkCreateGraphicsPipelines, "SRC1_ALPHA is a dual-source blend factor, but dualSrcBlend feature was not enabled".
  A white picture is that second output landing in the colour. (The layer then crashed the game on its render thread at
  every launch on this phone: a validation run there is for reading the log, then test_env.txt goes.)
- **The fix, rt64 0054 + plume 0052:** plume reports `dualSourceBlend` per Vulkan device (D3D12 and Metal always). Without
  it RT64 takes SPIR-V builds of the raster pixel shaders with one output (`-D NO_DUAL_SOURCE`, `RasterPS*Single*`), the
  blend factor in the colour's alpha, and blending pipelines use SRC_ALPHA / INV_SRC_ALPHA, the target's alpha (coverage)
  keeping the destination's. The blended pixel's own coverage is lost: a small difference, on such devices only. The
  ubershader's pipelines all blend, so its factor (1 for a draw that doesn't) always goes in the alpha. Start-up line:
  `[vulkan] dual-source blending used | missing: single-output blending`; `BLITZ_DUAL_SOURCE=0` (test_env.txt) takes the
  single-output path on any device, to compare. Verified on the phone with build 1090: title, VS screen (glows, translucent
  panels) and play (fire, shadows, HUD) all right.
- **Ruled out on the way (build 1087/1089, remote.sh):** memory coherency (`BLITZ_VMA_LOG=1`: the RG DS's memory types,
  0x7 coherent, 0xB cached, 0x11 lazy; every upload buffer is in coherent type 0, and the 0xB readback memory is already
  invalidated and flushed by plume 0018/0020); the texture-copy race (`BLITZ_UPLOAD_SERIAL=1`: no change); descriptor
  indexing (build 1089 turned it off: no change).
- **Plume 0051, kept:** Mali (vendor 0x13B5) still goes without descriptor indexing by default, which is harmless: it's the
  RG DS's and the Surface Duo's path, plain 8192-entry arrays well inside this Mali's limits, and the indexing path is
  untried on Mali. `BLITZ_INDEXING=0/1` decides on any GPU, `BLITZ_STRIP_NONUNIFORM=1` keeps indexing without the
  non-uniform decorations. Its start-up line gives the update-after-bind limits, dual-source blending and RGBA8/RGBA16
  target support.
- **Also 0051:** a semaphore wait now holds back every stage, except a swap chain acquire's (colour output, as before).
  RT64's texture copy runs on one queue and its decode and draws on another, ordered by that wait; at colour output alone a
  Mali compute decode could read an upload before the copy landed (the one-frame junk HUD labels in docs/BLITZ_DS.md, until
  now avoided only in Potato Mode by `BLITZ_UPLOAD_SERIAL`). This Mali has two real queues in its family.
- Also from the validation run, not acted on: a pipeline built for B8G8R8A8 drawn in an R8G8B8A8 pass, R16_UINT texel
  buffers written without a format (no WRITE_WITHOUT_FORMAT on that format here), blending on an R32G32B32A32_SFLOAT target.
- The probe (BlitzProbe) report from the phone: dualSrcBlend NO, shaderInt64 NO, multiDrawIndirect NO; its shader lab and
  decoders pass. Heap 5642 MB.

### Framerate defaults to Original on Mali (2026-11-29)

On the same phone, Settings → Graphics → Framerate **Display** (RT64's in-between frames up to the screen's rate) left
~10% of frames taking 3 VIs; **Original** (the game's own rate) ran smoothly with Potato Mode off. So on Android a Mali GPU
(Vulkan vendor 0x13B5) starts on **Original**; Adreno and other GPUs, iOS and computers keep Display.

- Only the default, for a player who never chose: decided on a first launch, when there's no `graphics.json` (nor its
  `.bak`) before the settings load. A saved Framerate, whatever it is, always stands; an install from before this keeps its
  saved value too (no way to tell Display chosen from Display by default), so Original there is the player's own pick.
- The GPU is read before RT64 starts, from a short-lived Vulkan instance of our own (`libvulkan.so` through `dlopen`, the
  first physical device's `vendorID`), on that first launch only. Code: src/game/config.cpp `refresh_default_for_device`.
- One `[device]` line each launch: `[device] refresh default: Original (a Mali GPU, vendor 0x13B5; first launch)`, or
  `Display (GPU vendor 0x5143; first launch)`, or `not decided again (Framerate saved as Display)`.
- Potato Mode's low profile still holds Original for the run whatever is saved (ds_view.cpp `hold_caps`).

## What other ports learned

From the Zelda64, DK64 and Goemon64 Android ports, studied 2026-10-22: ideas only, our own code.
- **Graphics drivers**: on Adreno 6xx, dual-source blending, flat shading and über-shaders can be unreliable. Size
  descriptor pools as the larger of what's asked and the layout, plus a margin (`OUT_OF_POOL_MEMORY` otherwise).
  Present only when the swapchain is valid.
- **Lifecycle**: pause the emulated machine in the background (Goemon's `set_app_paused`). We keep running. Worth
  adding if it drains batteries.
- **Turnip**: they offer the open Adreno driver (libadrenotools) as an option for devices whose stock driver
  misbehaves.

## Next, on a real device

1. Graphics on the Retroid Pocket Duo: a full match, the VS screen, uniforms, fire and replays. Log the Vulkan
   features.
2. Audio, controllers (the Duo's built-in pad, Bluetooth), and the file picker.
3. 4:3 and 16:9 screens, then the Duo's second screen (docs/ANDROID_FEASIBILITY.md §7).
4. Performance: frame times (the FPS counter planned for iOS), heat, battery.
