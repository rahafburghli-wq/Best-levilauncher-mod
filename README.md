# LeviPack

A clean Android-native LeviLauncher mod project, built for the ARM64 version of Minecraft Bedrock 1.26.66.

## Current baseline

- Package type: .levipack (Preloader native mod)
- Target ABI: arm64-v8a only
- Mod ID: levipack
- Display name: LeviPack
- The launcher-provided floating Menu shortcut is hidden while this mod is enabled.
- A small LeviPack Status Mod Menu module is included as a diagnostic toggle. It is off by default and draws a single text label only when enabled.
- No polling thread or per-frame gameplay loop is started by this baseline.

This is the clean build foundation, not a finished gameplay-feature client yet. Gameplay modules and a reliable single-player session guard must be implemented and tested against the target Minecraft build before they are described as working.

## Build

GitHub Actions builds the ARM64 package automatically when changes are pushed to main. You can also start it manually from Actions → Build LeviPack (Android ARM64) → Run workflow.

The output artifact is named LeviPack-arm64-1.26.66 and contains the .levipack package for LeviLauncher on Android.

## Install

1. Download the .levipack from the successful GitHub Actions run.
2. Open LeviLauncher and select the Minecraft 1.26.66 instance.
3. Open Manage → Mods → Add Mod and select the downloaded .levipack.
4. Launch the game from that instance.

## SDK

Android LeviLauncher mods use the Preloader Android SDK (pl:: API), not the Windows LeviLamina mod loader. The SDK is pinned to the same Preloader revision used by the official LeviLauncher Android source when this project was created.
