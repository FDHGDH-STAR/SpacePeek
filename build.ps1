# Build script for SpacePeek (single-file portable Windows x64 executable)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path

# Locate g++ / windres (prefer local w64devkit for clean single-manifest static builds)
$w64Bin = Join-Path $env:LOCALAPPDATA 'Programs\w64devkit\bin'
if (Test-Path (Join-Path $w64Bin 'g++.exe')) {
    $env:PATH = "$w64Bin;$env:PATH"
} else {
    $gpp = Get-Command g++ -ErrorAction SilentlyContinue
    if (-not $gpp) {
        $pkgRoot = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages'
        $found = Get-ChildItem -Path $pkgRoot -Filter 'g++.exe' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found) {
            $binDir = Split-Path -Parent $found.FullName
            $env:PATH = "$binDir;$env:PATH"
        }
    }
}

$gpp = Get-Command g++ -ErrorAction Stop
$windres = Get-Command windres -ErrorAction Stop

$buildDir = Join-Path $root 'build'
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

Write-Host "Compiling resources..."
& $windres.Source (Join-Path $root 'res\app.rc') -O coff -o (Join-Path $buildDir 'app.res')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$sources = @(
    'src\main.cpp',
    'src\config.cpp',
    'src\shell_picker.cpp',
    'src\input_hook.cpp',
    'src\image_loader.cpp',
    'src\preview_window.cpp',
    'src\control_window.cpp'
) | ForEach-Object { Join-Path $root $_ }

$outExe = Join-Path $buildDir 'SpacePeek.exe'
Write-Host "Compiling SpacePeek.exe..."
& $gpp.Source -std=c++20 -O2 -Wall -Wextra -Wno-unused-parameter `
    -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 `
    -municode -mwindows -static -static-libgcc -static-libstdc++ -s `
    @sources (Join-Path $buildDir 'app.res') `
    -o $outExe `
    -ld2d1 -ldwrite -lwindowscodecs -ldwmapi -lole32 -loleaut32 -loleacc -lshell32 -lshlwapi -luuid -lcomctl32 -lgdi32 -luser32 -ladvapi32

if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$sizeKb = [math]::Round((Get-Item $outExe).Length / 1KB, 1)
Write-Host "Build succeeded: $outExe ($sizeKb KB)"
