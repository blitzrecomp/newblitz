# Crash reports triaged for 1.0.12

All 69 entries on the season server up to 2026-12-09 (68 opt-in crash reports and one "deploy check" message from 11-15), grouped
by signature. "Version" is the version of the run that crashed (its `[firstrun] app up ... build=` line), not the
`app:` line, which is the version that sent the report at the next start. "Ours" means our own test devices or dev
builds (version 0.9.0 = a dev build; the RG DS, Surface Duo and iPhone are the team's); "player" means a release build on a
machine that isn't ours. The reports themselves are in the main checkout's build/crash_reports/ (git-ignored).

| # | Signature | Platform, GPU | Version (crashed run) | Reports | Who | Top frames / cause | Status in 1.0.12 |
|---|-----------|---------------|-----------------------|---------|-----|--------------------|------------------|
| 1 | `New Blitz.exe+0x5a3a89`, reading `<rdram>+...13b4` right after a UI button click | Windows; GT 1030, Arc A750, RX 6750 XT, RX 6500 XT, RTX 4070 Laptop, RTX 5070 | 1.0.2 (all 22; 3 sent later by 1.0.8) | 22 | players, 6 PCs | `ultramodern::check_running_queue` reading RDRAM freed at quit (the click is Quit) | Fixed in 1.0.3 (aa4de4d, runtime patch 0025); quits end with `_Exit` since 1.0.8 (285d165) |
| 2 | `amdvlk64.dll+0x16fc08`, reading 0x0, after 26+ s of `VK_ERROR_DEVICE_LOST` | Windows, RX 9070 XT (AMD's Vulkan driver) | 1.0.8, first start after setup | 1 | player | GPU device lost; the driver later read a null pointer. What led to the loss isn't in the report (its tail was all failed submits) | Cause unknown. 1.0.9 keeps the lines before a loss (plume 0053). **New here:** the app closes with a message at the first loss instead of freezing until the driver crashes (plume 0055 + `gpu_lost_check`) |
| 3 | `SDL2.dll+0x13ede3` | Windows, RTX 4090 | 1.0.9 | 1 | player | `SDL_PollEvent` after a PS5 pad was unplugged and plugged in again (SDL 2.26.3) | Fixed in 1.0.11 (5090f40, SDL 2.32.10). Hotplug still a device check (HUMAN_TESTS) |
| 4 | `signal 11` under `_XIOError` -> `exit()` | Linux: RX 6800 (1.0.1); Steam Deck (1.0.9) | 1.0.1, 1.0.9 | 2 | players | Xlib lost the display and called `exit()`; static destructors ran under the live game threads. The 1.0.1 run had also lost its Vulkan device just before | Fixed in 1.0.11 (e778180: a library's `exit()` ends the process at once) |
| 5 | `signal 6`, uncaught exception in `recompui::RecompNav::unwind_nav_in_direction` | Android, Mali-G52, two displays (RG DS) | 1.0.1 | 3 | ours | A nav child missing from its parent's list (menu rebuilt under a key press) threw | Fixed by 1.0.5 (a84e356, RecompFrontend 0050: stays put) |
| 6 | `signal 6`, `std::runtime_error: Configurations have already been loaded` (`config::finalize` <- `init_config` <- `SDL_main`) | Android (no GPU line: crashed before the renderer) | 1.0.3, 1.0.7 x2, 0.9.0 | 4 | 3 players(?), 1 ours | SDL ran `main` a second time in a process that outlived a quit | Fixed in 1.0.8 (285d165: the activity ends the process; a second `main` relaunches) |
| 7 | `signal 6` in `RT64::WorkloadQueue::waitForWorkloadId` <- `PresentQueue::threadLoop` | iOS, iPhone 15 Pro | 1.0.5, 1.0.7 | 2 | ours | RT64's teardown freed the workload queue before the present thread stopped waiting on it (Settings quit) | Fixed in 1.0.8 (285d165, runtime patch 0043) |
| 8 | `signal 11` in `vulkan.adreno.so+0xdc6e8` from the gfx thread (fault 0xf0 in 4 of them) | Android, Adreno 640 (Surface Duo), driver 512.502 | 0.9.0 builds 847-851 | 23 | ours | Qualcomm's 512.5xx driver crashing at the frame write-back dispatch | Worked around by 1.0.5 (f5b5721, rt64 0042: the frame copy to RAM off on that driver) |
| 9 | `signal 11` in `Rml::Context::OnElementDetach` (Button destructor) | Android: Adreno 640 (0.9.0 build 924), Adreno 830 (1.0.9, inside `blitz::crew_update`) | 0.9.0, 1.0.9 | 2 | 1 ours, 1 player | An element removed while hovered sent Mouseout with the UI lock let go; the draw thread changed the hover chain under it | Fixed (2aa8de9 by 1.0.5; f544bf6 in 1.0.11, RecompFrontend 0063) |
| 10 | `signal 6`, `std::bad_variant_access` from `Config::update_option_value` <- `blitz::controllers_update` | Android, Adreno 640 | 0.9.0 build 863 | 1 | ours | A remote-test `CONFIG` command with a value of the wrong kind | Fixed by 1.0.5 (44caa06, a7f8110); dev-only path |
| 11 | `fault 0xe0` in `vulkan.adreno.so` `vkCreateFramebuffer`, after `vkCreateSwapchainKHR` failed with 0xC46535FF (`VK_ERROR_NATIVE_WINDOW_IN_USE_KHR`) | Android, Adreno 640 | 1.0.5 | 1 | probably ours (Surface Duo) | A swap chain that failed to be made kept its old handle and image views it had already released; RT64 then made framebuffers on those views | **Fixed here** (plume 0054: a failed chain is no chain, retried next frame; rt64 0058: no framebuffers from a failed chain). Needs a device check |
| 12 | `signal 11` in game code `func_8024D6B0` <- `ovl_a_func_8030B640` <- `ovl_a_func_8030B990`, address = RDRAM + 0x9B3130FA | Android, Adreno 650, two screens (a dual-screen handheld) | 1.0.7 | 1 | player | The big message's sparks (after a Safety) read a sprite pointer 0x1B31306A, which is text ("\x1b10j"): their heap array held another allocation's data. Settings had been opened and closed just before | **Open.** Not reproduced. Since 1.0.8 the game checks its heap after every Settings hold, state load, Redo and replay (`blitz_heap_check`, replay.cpp); no report since has a `[heap] BAD` line |
| 13 | `fault 0x8` in a `libGLES_mali.so` thread, after `VK_ERROR_DEVICE_LOST` at `vkWaitForFences` | Android, Mali-G52 (Vulkan 1.1.149), 640x480 | 1.0.11, first run, first game frames | 1 | player (device clock 5 h behind UTC) | GPU device lost a second into the first game; Mali's own thread crashed after 32+ failed waits | Cause unknown (a weak GPU timing out is likely). **New here:** closes with a message pointing at Potato Mode and a lower Resolution |
| 14 | `fault 0xc` inside `libVkLayer_khronos_validation.so` | Android, Mali-G57 MC2 | 0.9.0 build 1089 | 4 | ours | The Vulkan validation layer, loaded for a debugging session, crashed | Not a product crash (dev builds only) |

68 crash reports: 32 from players' release builds (groups 1-4, three of 6, one of 9, 12, 13), 36 ours.

## What changed on this branch (fix-crashes)

- **A failed swap chain no longer crashes (group 11).** `VulkanSwapChain::resize`: when `vkCreateSwapchainKHR` fails, the
  old chain (retired by the call even when it fails) is destroyed and the handle cleared, so `isEmpty()` and
  `needsResize()` say so: nothing is presented and the next frame tries again. The failure is logged once and then
  counted (1, 2, 4, 8, ...), not every frame. RT64's present thread builds swap-chain framebuffers only from a chain that
  resized. Patches: platform/plume-patches/0054, platform/rt64-patches/0058; the device-lost flag is plume 0055.
- **A lost GPU device closes the app with a message (groups 2 and 13).** Plume records the call where the device was
  first lost (`plume_device_lost()`); the main thread checks it every tick (`gpu_lost_check`, main.cpp), logs
  `[crash] the GPU driver lost the graphics device ...`, shows "The graphics driver stopped working, so New Blitz has
  to close" with what to try (Potato Mode on Android; a driver update or lower Resolution / MS Anti-Aliasing on
  computers) and ends. The `[crash]` line makes the next start send a report with the log from before the loss. Not on the
  PS5. `BLITZ_TEST_DEVICE_LOST=<seconds>` fakes a loss for tests on any platform.

## Device checks owed

- Group 11: on the Surface Duo (or any Android device), spanning/unspanning and backgrounding while the game runs; a
  `vkCreateSwapchainKHR failed ... (1 time so far)` line should be followed by the picture coming back, not a crash.
- Groups 2/13: a real device loss can't be made on purpose. On a PC or handheld, `BLITZ_TEST_DEVICE_LOST=20` shows the
  box and the next start's report (Send Crash Reports on).
- Group 12: if a `[heap] BAD after ...` line ever shows in a report or tester log, it names when the sparks array went
  bad; that is the lead.
