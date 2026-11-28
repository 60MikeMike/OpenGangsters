# Builds the OpenGangsters setup program: a clean Release build of OpenGangsters.exe with
# the MSVC runtime linked statically, a staged file set, then Inno Setup.
#
# Usage (from any folder):
#   powershell -ExecutionPolicy Bypass -File installer\build_installer.ps1 [-Clean]
#
# Needs: Visual Studio 2022 or later with C++ and CMake, and Inno Setup 6.
# Output: dist\OpenGangsters-Setup-<version>.exe
param(
    [string]$BuildDir = "",
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $BuildDir) { $BuildDir = Join-Path $root 'build_release' }
$dist = Join-Path $root 'dist'
$stage = Join-Path $dist 'stage'

function Find-Tool([string]$name, [string[]]$candidates) {
    $cmd = Get-Command $name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    foreach ($c in $candidates) { if ($c -and (Test-Path $c)) { return $c } }
    throw "$name not found. Install it or add it to PATH."
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsCMake = $null; $dumpbin = $null
if (Test-Path $vswhere) {
    $vsCMake = & $vswhere -latest -products * -find 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' | Select-Object -First 1
    $dumpbin = & $vswhere -latest -products * -find 'VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe' | Select-Object -First 1
}
$cmake = Find-Tool 'cmake' @($vsCMake, "$env:ProgramFiles\CMake\bin\cmake.exe")
$iscc = Find-Tool 'ISCC' @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
                           "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
                           "$env:ProgramFiles\Inno Setup 6\ISCC.exe")

# Version from the top-level project() call.
$cml = Get-Content (Join-Path $root 'CMakeLists.txt') -Raw
if ($cml -notmatch 'project\(OpenGangsters\s+VERSION\s+([0-9.]+)') { throw 'project VERSION not found in CMakeLists.txt' }
$version = $Matches[1]
Write-Host "OpenGangsters $version"

if ($Clean -and (Test-Path $BuildDir)) { Remove-Item -Recurse -Force $BuildDir }
& $cmake -S $root -B $BuildDir -A x64 -DGOC_BUILD_TESTS=OFF -DGOC_STATIC_CRT=ON -DGOC_TRIM_PATHS=ON -DGOC_GUI_SUBSYSTEM=ON
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
& $cmake --build $BuildDir --config Release --target OpenGangsters --parallel
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }

$bin = Join-Path $BuildDir 'bin\Release'
$exe = Join-Path $bin 'OpenGangsters.exe'
$sdl = Join-Path $bin 'SDL3.dll'
foreach ($f in $exe, $sdl) { if (-not (Test-Path $f)) { throw "missing build output: $f" } }

# The shipped binaries must not need the Visual C++ redistributable.
if ($dumpbin) {
    foreach ($f in $exe, $sdl) {
        $deps = & $dumpbin /nologo /dependents $f | Out-String
        if ($deps -match '(?im)^\s*(vcruntime|msvcp|ucrtbase)\S*\.dll') {
            throw "$f depends on the MSVC runtime DLLs:`n$deps"
        }
    }
    Write-Host 'Runtime check: no MSVC runtime DLL dependencies.'
    # The game must open no console window beside it (GOC_GUI_SUBSYSTEM).
    $headers = & $dumpbin /nologo /headers $exe | Out-String
    if ($headers -notmatch '\(Windows GUI\)') { throw "$exe is not a windowed (no console) program" }
    Write-Host 'Subsystem check: windowed, no console.'
} else {
    Write-Warning 'dumpbin not found; skipped the runtime dependency check.'
}

# The shipped binaries must not carry this machine's folders (user name):
# GOC_TRIM_PATHS strips them from __FILE__; check nothing slipped through.
$leaks = @($root, $BuildDir, $env:USERPROFILE) | Where-Object { $_ } | ForEach-Object { $_.TrimEnd('\').ToLowerInvariant() }
foreach ($f in $exe, $sdl) {
    $text = [System.Text.Encoding]::GetEncoding(28591).GetString([System.IO.File]::ReadAllBytes($f)).ToLowerInvariant()
    $wide = [System.Text.Encoding]::Unicode.GetString([System.IO.File]::ReadAllBytes($f)).ToLowerInvariant()
    foreach ($l in $leaks) {
        if ($text.Contains($l) -or $wide.Contains($l)) { throw "$f contains the local path '$l'" }
    }
}
Write-Host 'Path check: no local folders in the binaries.'

# Stage the file set the setup installs.
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force -Path (Join-Path $stage 'licenses') | Out-Null
Copy-Item $exe, $sdl -Destination $stage
Copy-Item (Join-Path $root 'README.md') -Destination $stage
Copy-Item (Join-Path $root 'THIRD_PARTY_NOTICES.md') -Destination $stage
Copy-Item (Join-Path $root 'third_party\libsmacker\COPYING') -Destination (Join-Path $stage 'licenses\libsmacker-COPYING.txt')
$sdlLicense = Get-ChildItem -Path (Join-Path $BuildDir '_deps') -Filter 'LICENSE.txt' -Recurse -ErrorAction SilentlyContinue |
    Where-Object { $_.FullName -match 'sdl3-src' } | Select-Object -First 1
if ($sdlLicense) {
    Copy-Item $sdlLicense.FullName -Destination (Join-Path $stage 'licenses\SDL3-LICENSE.txt')
} else {
    Write-Warning 'SDL3 LICENSE.txt not found under the build tree (SDL3 found on the system?).'
}

& $iscc "/DAppVersion=$version" "/DStageDir=$stage" (Join-Path $PSScriptRoot 'OpenGangsters.iss')
if ($LASTEXITCODE -ne 0) { throw 'Inno Setup failed' }
$out = Join-Path $dist "OpenGangsters-Setup-$version.exe"
Write-Host "Setup: $out"
