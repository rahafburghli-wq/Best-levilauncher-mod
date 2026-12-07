# UltraFramGen — Android Frame Generation

UltraFramGen is an ARM64 Android native mod for LeviLauncher. It adds a frame-generation module with automatic device profiling, adaptive GPU workload control, thermal protection, and selectable 2x–8x output ceilings.

## Minecraft compatibility

The package manifest declares both the exact target `1.26.66` and the `1.26.*` version family. This allows the launcher to recognize 1.26.66 and matching 1.26 patch builds. It does not by itself guarantee that the frame-generation pipeline is supported by every GPU or Minecraft build.

## Package identity

The installed mod ID and package folder are `ultraframgen`, its display name is **UltraFramGen**, and its native library is `libultraframgen.so`. The output file still uses the **.levipack** extension because that is LeviLauncher's Android native-mod import format.

## Frame Generation

The Mod Menu contains a **Frame Generation** module. It can request output multipliers from 2x through 8x. The implementation uses WFG's Vulkan compute optical-flow engine to estimate motion between rendered frames, then presents generated frames through a separate Android SurfaceControl layer with display-vsync pacing.

**8x is a maximum request, not a promise of 8x FPS.** The pipeline can only present as many frames as the display refresh rate permits. Optical flow also costs GPU time, so adaptive quality can lower the flow resolution and generated-frame count when the GPU is busy.

## Auto Optimize and device support

Auto Optimize detects Android manufacturer/model, SoC and graphics properties, RAM, and CPU core count. It selects a conservative starting profile, then uses GPU timing and thermal feedback to adjust the workload. Manual multiplier settings remain available in the menu.

**Experimental Mali-G57 path:** the Redmi Note 14 4G / Helio G99-Ultra / Mali-G57 is supported as an experimental target. When the Frame Generation toggle is enabled, UltraFramGen first tests Vulkan 1.1 initialization, WFG shader/format/pipeline creation, optical-flow image allocation, and Android Hardware Buffer input/output. If those checks pass, it installs the narrower BufferQueue capture path; private Surface hooks, Vulkan-present, SurfaceControl-source, BLAST, and queue-priority hooks are disabled for this profile. If preflight fails, Frame Generation stays off and no Minecraft render hooks are installed.

Auto Optimize deliberately starts this Mali device at a conservative 2x ceiling with a 96-pixel flow side and low GPU budget. With Auto Optimize disabled, the selected 2x–8x ceiling is now passed through to the engine (max_gen = multiplier - 1); the runtime GPU/thermal governor can still lower the generated-frame count when the phone cannot sustain it. This exposes the requested 8x ceiling but does **not** certify that the Redmi can sustain 8x or that 8x FPS is achievable.

Hook installation is now gated by the module's enabled state. Pending hook-install retries are cancelled when the module is turned off, and a failed attempt can be retried by toggling Frame Generation off and on. These changes reduce lifecycle risk but still require gameplay testing.

This is an experimental G57 backend, not a claim that the upstream project has certified the Redmi Note 14. Successful compilation and preflight do not replace gameplay testing on the target phone.

Minimum Android API for the SurfaceControl output layer: 29. Target ABI: arm64-v8a. No root or Zygisk installer is used; Preloader loads the native mod in the Minecraft process.

## Build with GitHub Actions

Every push to main triggers **Build UltraFramGen (Android ARM64)**. It can also be started manually from the repository's Actions tab. The build downloads pinned source revisions for Preloader, MyFG, WFG and Dobby, compiles the Vulkan shaders and native libraries, and packages:

- `ultraframgen/manifest.json`
- `ultraframgen/libultraframgen.so`
- `ultraframgen/config/config.json`
- `ultraframgen/config/config.schema.json`

The artifact is named **UltraFramGen-arm64-1.26.66** and contains an importable `.levipack` file.

## Install

1. Download the successful GitHub Actions artifact named **UltraFramGen-arm64-1.26.66**.
2. Extract the `.levipack` file from the artifact ZIP.
3. Import that `.levipack` file in LeviLauncher for your Minecraft 1.26.66 instance.
4. Launch Minecraft, open Mod Menu, and enable **Frame Generation**.
5. Start with 2x or 3x first. Increase the multiplier only if the game remains stable and the GPU/thermal governor does not reduce it.

## Third-party source and licenses

The frame-generation port incorporates source from https://github.com/teldommm/MyFG, licensed under GPL-3.0, at commit 524fbc0e12ec45ddcb5643316797b9327f4b97c2. Its Zygisk entry point and root-only configuration layer are excluded; the capture, Vulkan pipeline, pacing and governor components are compiled into the Preloader mod.

The optical-flow core WFG is MIT-licensed. Inline hooking uses Dobby under Apache-2.0. License texts are included under third_party/licenses/. The project is distributed with the corresponding source/build integration and retains the upstream licenses and notices.

The Android Preloader interfaces are from https://github.com/LiteLDev/preloader-android, pinned to the same revision bundled by the current official Android LeviLauncher source project.
