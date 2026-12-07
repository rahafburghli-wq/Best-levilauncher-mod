param(
    [ValidateSet("arm64-v8a")]
    [string]$Abi = "arm64-v8a",
    [string]$BuildRoot = "build",
    [string]$AndroidPlatform = "android-28",
    [string]$NdkHome = "",
    [string]$Generator = "Ninja"
)

$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Resolve-Path (Join-Path $scriptDir "..")

function Invoke-ConfigGeneration {
    $configBuildDir = Join-Path $repoRoot "$BuildRoot-config"
    & cmake -S $repoRoot -B $configBuildDir -G $Generator
    if ($LASTEXITCODE -ne 0) { throw "CMake config-generation configure failed" }

    & cmake --build $configBuildDir --target levi_generate_config
    if ($LASTEXITCODE -ne 0) { throw "Config generation failed" }

    return ((Resolve-Path (Join-Path $configBuildDir "generated-config")).Path -replace "\\", "/")
}

function Resolve-NdkHome {
    if (-not [string]::IsNullOrWhiteSpace($NdkHome) -and (Test-Path $NdkHome)) {
        return (Resolve-Path $NdkHome).Path
    }

    foreach ($sdkRoot in @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT)) {
        if (-not [string]::IsNullOrWhiteSpace($sdkRoot)) {
            $candidate = Join-Path $sdkRoot "ndk/28.2.13676358"
            if (Test-Path $candidate) { return (Resolve-Path $candidate).Path }
        }
    }

    if (-not [string]::IsNullOrWhiteSpace($env:ANDROID_NDK_HOME) -and (Test-Path $env:ANDROID_NDK_HOME)) {
        return (Resolve-Path $env:ANDROID_NDK_HOME).Path
    }

    throw "Android NDK 28.2.13676358 not found."
}

$ndkHome = Resolve-NdkHome
$toolchain = Join-Path $ndkHome "build/cmake/android.toolchain.cmake"
$buildDir = Join-Path $repoRoot "$BuildRoot-$Abi"
$generatedConfigDir = Invoke-ConfigGeneration

& cmake -S $repoRoot -B $buildDir -G $Generator "-DCMAKE_TOOLCHAIN_FILE=$toolchain" "-DANDROID_ABI=$Abi" "-DANDROID_PLATFORM=$AndroidPlatform" "-DANDROID_STL=c++_shared" "-DLEVI_PACKAGE_CONFIG_DIR=$generatedConfigDir"
if ($LASTEXITCODE -ne 0) { throw "Android CMake configure failed" }

& cmake --build $buildDir --target levi_package
if ($LASTEXITCODE -ne 0) { throw "LeviPack package build failed" }
