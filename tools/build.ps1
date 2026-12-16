param(
    [switch]$Test,
    [string]$ToolchainBin = "",
    [string]$SdExe = "",
    [string]$SampleAudioDir = "",
    [string]$SampleWallpaperDir = ""
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot

function Find-LlvmMingwTool {
    param([string]$ExeName)
    if ($ToolchainBin -and (Test-Path (Join-Path $ToolchainBin $ExeName))) {
        return (Join-Path $ToolchainBin $ExeName)
    }
    $cmd = Get-Command $ExeName -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $probeDirs = @(
        $(if ($env:LLVM_MINGW_HOME) { Join-Path $env:LLVM_MINGW_HOME "bin" }),
        (Join-Path $Root "tools\llvm-mingw\bin"),
        (Join-Path (Split-Path -Parent $Root) "tools\llvm-mingw\bin"),
        "C:\llvm-mingw\bin"
    )
    $wingetPkg = Join-Path $env:LOCALAPPDATA "Microsoft\WinGet\Packages"
    if (Test-Path $wingetPkg) {
        $probeDirs += (Get-ChildItem $wingetPkg -Filter "*LLVM-MinGW*" -Directory -ErrorAction SilentlyContinue |
            ForEach-Object { Get-ChildItem $_.FullName -Filter "bin" -Directory -Recurse -ErrorAction SilentlyContinue } |
            ForEach-Object { $_.FullName })
    }
    foreach ($d in $probeDirs) {
        if ($d -and (Test-Path (Join-Path $d $ExeName))) { return (Join-Path $d $ExeName) }
    }
    return $null
}

$ScratchClang = Find-LlvmMingwTool "x86_64-w64-mingw32-clang++.exe"
$ScratchCc    = Find-LlvmMingwTool "x86_64-w64-mingw32-clang.exe"

if (-not $ScratchClang -or -not $ScratchCc) {
    throw "x86_64-w64-mingw32-clang++ not found in PATH, LLVM_MINGW_HOME, tools\llvm-mingw, WinGet, or scratch toolchain."
}

$BuildDir = Join-Path $Root "build\Release"
$ObjDir   = Join-Path $Root "build\obj"
New-Item -ItemType Directory -Force -Path $BuildDir, $ObjDir | Out-Null

$Includes = @(
    "-I$Root\src",
    "-I$Root\third_party\minhook\include",
    "-I$Root\third_party\minhook\src",
    "-I$Root\third_party\imgui",
    "-I$Root\third_party\dr_libs",
    "-I$Root\third_party\miniaudio",
    "-I$Root\third_party\stb"
)

$CFlagsCommon = @("-O2", "-DNDEBUG", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX", "-D_CRT_SECURE_NO_WARNINGS", "-DUNICODE", "-D_UNICODE")
$CxxStrict    = @("-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers")

# Compile third-party C/C++ objects cleanly
$TpC = @(
    "$Root\third_party\minhook\src\buffer.c",
    "$Root\third_party\minhook\src\hook.c",
    "$Root\third_party\minhook\src\trampoline.c",
    "$Root\third_party\minhook\src\hde\hde64.c",
    "$Root\third_party\stb\stb_vorbis.c"
)
$TpCpp = @(
    "$Root\third_party\imgui\imgui.cpp",
    "$Root\third_party\imgui\imgui_draw.cpp",
    "$Root\third_party\imgui\imgui_tables.cpp",
    "$Root\third_party\imgui\imgui_widgets.cpp",
    "$Root\third_party\imgui\imgui_impl_win32.cpp",
    "$Root\third_party\imgui\imgui_impl_dx11.cpp",
    "$Root\src\third_party_impl.cc"
)

$AllTpObjs = @()
foreach ($f in $TpC) {
    $obj = Join-Path $ObjDir (([IO.Path]::GetFileNameWithoutExtension($f)) + ".o")
    & $ScratchCc -c $f -o $obj @CFlagsCommon @Includes -Wno-everything
    if ($LASTEXITCODE -ne 0) { throw "Failed compiling $f" }
    $AllTpObjs += $obj
}
foreach ($f in $TpCpp) {
    $obj = Join-Path $ObjDir (([IO.Path]::GetFileNameWithoutExtension($f)) + ".o")
    & $ScratchClang -c $f -o $obj -std=c++20 @CFlagsCommon @Includes -Wno-everything
    if ($LASTEXITCODE -ne 0) { throw "Failed compiling $f" }
    $AllTpObjs += $obj
}

# Compile our own strict C++20 sources with -Wall -Wextra -Werror
$OurCpp = @(
    "$Root\src\log.cc",
    "$Root\src\scan.cc",
    "$Root\src\config.cc",
    "$Root\src\library.cc",
    "$Root\src\wallpaper.cc",
    "$Root\src\audio.cc",
    "$Root\src\player_state.cc",
    "$Root\src\overlay_ui.cc",
    "$Root\src\hooks.cc",
    "$Root\src\dllmain.cc"
)
$OurObjs = @()
foreach ($f in $OurCpp) {
    $obj = Join-Path $ObjDir (([IO.Path]::GetFileNameWithoutExtension($f)) + ".o")
    & $ScratchClang -c $f -o $obj @CxxStrict @CFlagsCommon @Includes
    if ($LASTEXITCODE -ne 0) { throw "Failed compiling $f" }
    $OurObjs += $obj
}

$Libs = @("-ld3d11", "-ldxgi", "-ld3dcompiler", "-ldwmapi", "-lole32", "-luuid", "-lmfplat", "-lmfreadwrite", "-lmfuuid", "-lpropsys", "-lshell32", "-lgdi32", "-lwindowscodecs")
$LinkFlags = @("-shared", "-static", "-Wl,--kill-at", "-s")
$OutAsi = Join-Path $BuildDir "PhoneMusicPlayer.asi"
& $ScratchClang @OurObjs @AllTpObjs -o $OutAsi @LinkFlags @Libs
if ($LASTEXITCODE -ne 0) { throw "Linking PhoneMusicPlayer.asi failed" }
Write-Host "BUILT SUCCESSFULLY: $OutAsi ($((Get-Item $OutAsi).Length) bytes)"

if ($Test) {
    $CoreObjs = $OurObjs | Where-Object { $_ -notmatch "dllmain\.o$|hooks\.o$|overlay_ui\.o$" }
    $TestExe = Join-Path $Root "build\phone_player_tests.exe"
    & $ScratchClang "$Root\tests\phone_player_tests.cc" @CoreObjs @AllTpObjs -o $TestExe @CxxStrict @CFlagsCommon @Includes -static @Libs
    if ($LASTEXITCODE -ne 0) { throw "Building tests failed" }

    $ArgsList = @()
    if (-not $SdExe) {
        foreach ($cand in @(
            "C:\Program Files (x86)\Steam\steamapps\common\SleepingDogsDefinitiveEdition\sdhdship.exe",
            "C:\Program Files\Steam\steamapps\common\SleepingDogsDefinitiveEdition\sdhdship.exe",
            "D:\SteamLibrary\steamapps\common\SleepingDogsDefinitiveEdition\sdhdship.exe",
            "C:\GOG Games\Sleeping Dogs Definitive Edition\sdhdship.exe"
        )) {
            if (Test-Path $cand) { $SdExe = $cand; break }
        }
    }
    if ($SdExe -and (Test-Path $SdExe)) { $ArgsList += $SdExe }

    if ($SampleAudioDir -and (Test-Path $SampleAudioDir)) {
        foreach ($ext in @("*.mp3", "*.m4a", "*.flac")) {
            $sample = Get-ChildItem $SampleAudioDir -Recurse -Filter $ext -File -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($sample) { $ArgsList += $sample.FullName }
        }
    }
    if ($SampleWallpaperDir -and (Test-Path $SampleWallpaperDir)) {
        foreach ($ext in @("*.jpg", "*.png")) {
            $wall = Get-ChildItem $SampleWallpaperDir -Filter $ext -File -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($wall) { $ArgsList += $wall.FullName }
        }
    }

    & $TestExe @ArgsList
    if ($LASTEXITCODE -ne 0) { throw "Tests failed with exit code $LASTEXITCODE" }
}
