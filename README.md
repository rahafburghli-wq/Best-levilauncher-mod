# LeviPack Frame Generation

An Android-native LeviLauncher mod for Minecraft Bedrock 1.26.66 (ARM64). It embeds an optical-flow frame interpolation pipeline in the Preloader-loaded mod. It does not patch or repackage Minecraft.

## Frame Generation

The Mod Menu contains a **Frame Generation** module. It can request output multipliers from 2x through 8x. The implementation uses WFG's Vulkan compute optical-flow engine to estimate motion between rendered frames, then presents generated frames through a separate Android SurfaceControl layer with display-vsync pacing.

**8x is a maximum request, not a promise of 8x FPS.** The pipeline can only present as many frames as the display refresh rate permits. For a 120 Hz display, for example, an 8x multiplier is only mathematically possible when the source game is running at about 15 FPS; at 30 source FPS the refresh limit is about 4x, and at 60 source FPS it is about 2x. Optical flow also costs GPU time, so adaptive quality can lower the flow resolution and generated-frame count when the GPU is busy.

## Device and compatibility warning

This is a rootless port of the open-source MyFG capture/interpolation pipeline into LeviLauncher Preloader. The upstream project explicitly reports that it is work in progress and has only been tested on Qualcomm Snapdragon devices. The Redmi Note 14 4G uses a MediaTek Helio G99-Ultra with Mali-G57 MC2 graphics, so successful compilation does **not** prove that frame capture, Vulkan import, or overlay presentation will work correctly on this phone. Runtime validation on the actual device is still required.

The initial profile is conservative: 128-pixel optical-flow working side, adaptive quality enabled, 30% GPU budget, thermal protection enabled, and HDR disabled. The module is off by default. Turn it on in LeviLauncher Mod Menu only after importing the pack. Disable it immediately if Minecraft stutters, crashes, shows a black overlay, or the phone becomes unusually hot.

Minimum Android API for the SurfaceControl output layer: 29. Target ABI: arm64-v8a. No root or Zygisk installer is used; Preloader loads the native mod in the Minecraft process.

## Build with GitHub Actions

Every push to main triggers **Build LeviPack (Android ARM64)**. It can also be started manually from the repository's Actions tab. The build downloads pinned source revisions for Preloader, MyFG, WFG and Dobby, compiles the Vulkan shaders and native libraries, then packages:

- levipack/manifest.json
- levipack/liblevipack.so
- levipack/config/config.json
- levipack/config/config.schema.json

The artifact name is **LeviPack-arm64-1.26.66**.

## Install

1. Open the successful GitHub Actions run in this repository.
2. Download its LeviPack-arm64-1.26.66 artifact.
3. Import the .levipack file in LeviLauncher for your Minecraft 1.26.66 instance.
4. Launch Minecraft, open Mod Menu, and enable **Frame Generation**.
5. Start with 2x or 3x first. Increase the multiplier only if the game remains stable and the GPU/thermal governor does not reduce it.

## Third-party source and licenses

The frame-generation port incorporates source from https://github.com/teldommm/MyFG, licensed under GPL-3.0, at commit 524fbc0e12ec45ddcb5643316797b9327f4b97c2. Its Zygisk entry point and root-only configuration layer are excluded; the capture, Vulkan pipeline, pacing and governor components are compiled into the Preloader mod.

The optical-flow core WFG is MIT-licensed. Inline hooking uses Dobby under Apache-2.0. License texts are included under third_party/licenses/. The project is distributed with the corresponding source/build integration and retains the upstream licenses and notices.

The Android Preloader interfaces are from https://github.com/LiteLDev/preloader-android, pinned to the revision used by the LeviLauncher Android source project.