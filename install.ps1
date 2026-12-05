# SPDX-License-Identifier: GPL-3.0-or-later
#
# install.sh for Windows. From a fresh clone to a built server, in one command:
#
#   1. MSYS2 (its UCRT64 environment: GCC, CMake, Ninja, Python, the libraries) and a JDK for mcgen;
#   2. Mojang's server jar, and the tables generated from it (tools/mcgen/mcgen.py setup) - they are
#      Mojang's data and are not in this repository, so every clone makes its own;
#   3. a release build: build\release\elaine.exe, one file that needs nothing beside it.
#
#   powershell -ExecutionPolicy Bypass -File install.ps1 [-Yes] [-NoDeps] [-NoBuild] [-Preset NAME]
#
# Outside of this directory it changes one thing: it installs packages - MSYS2 and a JDK with winget
# if they are missing, the rest with MSYS2's pacman. Run it again whenever you like - every step
# skips what is already there.
#
# Windows is a platform the server runs on, for development and small servers; it is built for
# Linux and measured there (docs/conventions/platforms.md). This file is ASCII: Windows PowerShell
# reads a script without a byte order mark in the machine's code page.
param(
    [switch]$Yes,      # do not ask before installing packages and downloading Minecraft's server jar
    [switch]$NoDeps,   # install no packages (everything is there already, or you install it yourself)
    [switch]$NoBuild,  # stop after the generated tables: no cmake
    [string]$Preset = 'release',
    [switch]$Help
)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot

$JdkMajor = 25  # what Minecraft's jar of DEFAULT_VERSION (tools/mcgen/mcgen.py) is compiled for
$Packages = 'gcc cmake ninja pkgconf python libdeflate openssl yyjson gtest'  # each mingw-w64-ucrt-x86_64-<name>

function Say([string]$text) { Write-Host ''; Write-Host "==> $text" }
function Die([string]$text) { Write-Host "install.ps1: $text" -ForegroundColor Red; exit 1 }

if ($Help) {
    Write-Host 'usage: powershell -ExecutionPolicy Bypass -File install.ps1 [-Yes] [-NoDeps] [-NoBuild] [-Preset NAME]'
    Write-Host ''
    Write-Host '  -Yes           do not ask before installing packages and downloading the server jar'
    Write-Host '  -NoDeps        install no packages (everything is there already, or you install it yourself)'
    Write-Host '  -NoBuild       stop after the generated tables: no cmake'
    Write-Host '  -Preset NAME   the CMake preset to build (default: release; see CMakePresets.json)'
    exit 0
}

# ---------------------------------------------------------------------------- the machine
if ($env:PROCESSOR_ARCHITECTURE -ne 'AMD64') {
    Die 'x86-64 only: the hot paths use AVX2, BMI2 and AES-NI. (A 32-bit PowerShell on a 64-bit Windows says this too: use the 64-bit one.)'
}
$build = [Environment]::OSVersion.Version.Build
if ([Environment]::OSVersion.Version.Major -lt 10 -or $build -lt 18362) {
    Die "Windows 10 version 1903 or newer is needed (this is build $build): UTF-8 as a process's code page, high-resolution timers."
}
if ($PSScriptRoot -match '[^\x20-\x7E]') {
    Write-Host 'install.ps1: warning: this directory has characters outside ASCII in its path. The server does not mind;' -ForegroundColor Yellow
    Write-Host '             some of the build tools may. If a step fails oddly, clone to a plain path (C:\src\...).' -ForegroundColor Yellow
}

# Where MSYS2 is, if it is: MSYS2_ROOT, the installer's default, or where winget puts it.
function Find-Msys2 {
    foreach ($root in @($env:MSYS2_ROOT, 'C:\msys64', "$env:SystemDrive\msys64")) {
        if ($root -and (Test-Path -LiteralPath (Join-Path $root 'usr\bin\bash.exe'))) { return $root }
    }
    return $null
}

# A JDK of the version the jar needs: JAVA_HOME, the installers' directories, the PATH. (The same
# places tools/mcgen/mcgen.py looks in - it is mcgen that needs it.)
function Find-Jdk {
    $candidates = @()
    if ($env:JAVA_HOME) { $candidates += (Join-Path $env:JAVA_HOME 'bin\java.exe') }
    foreach ($programs in @($env:ProgramFiles, $env:ProgramW6432) | Select-Object -Unique) {
        if ($programs) {
            $candidates += @(Get-ChildItem -Path (Join-Path $programs '*\*\bin\java.exe') -ErrorAction SilentlyContinue |
                Sort-Object FullName -Descending | ForEach-Object { $_.FullName })
        }
    }
    $onPath = Get-Command java.exe -ErrorAction SilentlyContinue
    if ($onPath) { $candidates += $onPath.Source }
    foreach ($java in $candidates) {
        if ((Test-Path -LiteralPath $java) -and (Get-JavaMajor $java) -ge $JdkMajor) { return $java }
    }
    return $null
}

# The first number of what `java -version` says ('openjdk version "25.0.1"'): it says it on stderr.
function Get-JavaMajor([string]$java) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $java
    $info.Arguments = '-version'
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardError = $true
    $info.RedirectStandardOutput = $true
    try {
        $process = [System.Diagnostics.Process]::Start($info)
        $said = $process.StandardError.ReadToEnd() + $process.StandardOutput.ReadToEnd()
        $process.WaitForExit()
    } catch {
        return 0
    }
    if ($said -match '(\d+)') { return [int]$Matches[1] }
    return 0
}

$msys = Find-Msys2
$java = Find-Jdk
$winget = Get-Command winget.exe -ErrorAction SilentlyContinue

# ---------------------------------------------------------------------------- what is about to happen
Write-Host 'This will:'
if (-not $NoDeps) {
    if (-not $msys) { Write-Host '  - install MSYS2 with winget (MSYS2.MSYS2, into C:\msys64) and bring it up to date' }
    if (-not $java) { Write-Host "  - install a JDK $JdkMajor with winget (EclipseAdoptium.Temurin.$JdkMajor.JDK)" }
    Write-Host '  - install these MSYS2 packages (UCRT64) with pacman, unless they are there already:'
    Write-Host "      $Packages"
}
Write-Host '  - download the Minecraft server jar from Mojang (piston-data.mojang.com, sha1-checked) into .cache\ and run'
Write-Host "    the data generator inside it. It is Mojang's software under Mojang's terms: https://aka.ms/MinecraftEULA"
Write-Host '    No server is started and nothing of it leaves this directory.'
if (-not $NoBuild) { Write-Host "  - build the '$Preset' preset into build\$Preset\" }

if (-not $Yes) {
    if (-not [Environment]::UserInteractive) { Die 'not interactive: run it with -Yes to go ahead without being asked.' }
    $answer = Read-Host 'Go on? [y/N]'
    if ($answer -notmatch '^(y|yes)$') { Die 'stopped; nothing was changed.' }
}

# ---------------------------------------------------------------------------- MSYS2 and the JDK
if (-not $NoDeps) {
    if ((-not $msys -or -not $java) -and -not $winget) {
        Die 'winget is not on this machine. Install MSYS2 (https://www.msys2.org) and a JDK 25 by hand, then run this again.'
    }
    if (-not $msys) {
        Say 'MSYS2'
        & winget.exe install --id MSYS2.MSYS2 -e --accept-package-agreements --accept-source-agreements
        if ($LASTEXITCODE -ne 0) { Die 'winget could not install MSYS2.' }
        $msys = Find-Msys2
        if (-not $msys) { Die 'MSYS2 was installed, but not where this script looks: set MSYS2_ROOT to its directory and run this again.' }
        $freshMsys = $true
    }
    if (-not $java) {
        Say "JDK $JdkMajor"
        & winget.exe install --id "EclipseAdoptium.Temurin.$JdkMajor.JDK" -e --accept-package-agreements --accept-source-agreements
        if ($LASTEXITCODE -ne 0) { Die 'winget could not install the JDK.' }
        $java = Find-Jdk
        if (-not $java) { Die "a JDK $JdkMajor was installed, but not found: set JAVA_HOME to its directory and run this again." }
    }
}
if (-not $msys) { Die 'no MSYS2 (C:\msys64, or MSYS2_ROOT). Run this without -NoDeps, or install it: https://www.msys2.org' }
if (-not $java) { Die "no JDK $JdkMajor or newer (JAVA_HOME, Program Files, PATH). Run this without -NoDeps, or install one." }

# A command in MSYS2's UCRT64 environment, in this directory. Its PATH is MSYS2's own: nothing of the
# Windows PATH - another compiler, another python - takes part in the build.
$bash = Join-Path $msys 'usr\bin\bash.exe'
$env:MSYSTEM = 'UCRT64'
$env:CHERE_INVOKING = '1'
$env:JAVA_HOME = Split-Path -Parent (Split-Path -Parent $java)
function Ucrt64([string]$command, [string]$failed) {
    & $bash -lc $command
    if ($LASTEXITCODE -ne 0) { Die $failed }
}

if (-not $NoDeps) {
    Say 'Packages'
    if ($freshMsys) {
        # A new MSYS2 is as old as its installer. The first upgrade may replace the runtime and end
        # the shell; the second finishes what it began.
        & $bash -lc 'pacman -Syu --noconfirm'
        & $bash -lc 'pacman -Syu --noconfirm'
    }
    $names = ($Packages -split ' ' | ForEach-Object { "mingw-w64-ucrt-x86_64-$_" }) -join ' '
    Ucrt64 "pacman -S --needed --noconfirm $names" 'pacman failed. If it could not find a package, MSYS2 is out of date: run "pacman -Syu" in its UCRT64 shell, then this again.'
}
Ucrt64 'for tool in python cmake ninja pkg-config g++; do command -v $tool >/dev/null || { echo "$tool is not installed (UCRT64)"; exit 1; }; done' 'a tool the build needs is missing: run this without -NoDeps.'

# ---------------------------------------------------------------------------- the compiler, and the CPU
# The one thing that is commonly too old: #embed (C++26, taken as an extension in C++23 mode). The
# probe also says whether this CPU has what the server is compiled for.
Say 'Compiler'
$probe = Join-Path ([IO.Path]::GetTempPath()) ("mc-probe-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $probe | Out-Null
try {
    [IO.File]::WriteAllText((Join-Path $probe 'one.bin'), 'x')
    [IO.File]::WriteAllText((Join-Path $probe 'probe.cpp'), @'
static const unsigned char kOne[] = {
#embed "one.bin"
};
int main() {
    __builtin_cpu_init();
    if (!(__builtin_cpu_supports("avx2") && __builtin_cpu_supports("bmi") && __builtin_cpu_supports("bmi2") &&
          __builtin_cpu_supports("fma") && __builtin_cpu_supports("aes") && __builtin_cpu_supports("pclmul")))
        return 3;
    return kOne[0] == 'x' ? 0 : 1;
}
'@)
    $unix = "$(& $bash -lc "cygpath -u '$probe'" | Select-Object -Last 1)".Trim()
    # (Compiled for any x86-64: the probe must run on the CPU it is about to refuse.)
    Ucrt64 "cd '$unix' && g++ -std=gnu++23 -o probe.exe probe.cpp && g++ -std=gnu++23 -march=x86-64-v3 -maes -mpclmul -c -o v3.o probe.cpp" 'the compiler cannot compile "#embed" for x86-64-v3: GCC 15 or newer is needed (pacman -Syu in the UCRT64 shell).'
    & (Join-Path $probe 'probe.exe')
    if ($LASTEXITCODE -eq 3) { Die 'this CPU lacks AVX2, BMI, FMA or AES-NI. The baseline is x86-64-v3 (Haswell / Zen 1 and newer) with AES-NI.' }
    if ($LASTEXITCODE -ne 0) { Die 'the compiler''s "#embed" gives wrong bytes.' }
    & $bash -lc 'g++ --version | head -1'
} finally {
    Remove-Item -LiteralPath $probe -Recurse -Force -ErrorAction SilentlyContinue
}

# ---------------------------------------------------------------------------- Mojang's jar -> the generated tables
Say 'Generated tables (tools/mcgen/mcgen.py setup)'
Ucrt64 'python tools/mcgen/mcgen.py setup' 'mcgen could not make the generated tables (what it said is above).'

# ---------------------------------------------------------------------------- the build
if ($NoBuild) {
    Say "Done: the tables are there. To build, in MSYS2's UCRT64 shell:  cmake --preset $Preset && cmake --build --preset $Preset"
    exit 0
}
Say "Build ($Preset)"
Ucrt64 "cmake --preset '$Preset' && cmake --build --preset '$Preset'" 'the build failed (what the compiler said is above).'

$version = (Select-String -Path 'tools\mcgen\mcgen.py' -Pattern '^DEFAULT_VERSION = "(.*)"$').Matches[0].Groups[1].Value
$exe = (Select-String -Path 'CMakeLists.txt' -Pattern '^set\(MC_EXE "([^"]*)"').Matches[0].Groups[1].Value
Say 'Done'
Write-Host "The server:   build\$Preset\$exe.exe      (one file: copy it wherever the server is to run)"
Write-Host "Try it:       build\$Preset\$exe.exe --online-mode=false     # then join localhost with an unmodified Minecraft $version client"
Write-Host "              type 'stop' in its window, or press Ctrl+C, to save the world and stop"
Write-Host "Its tests:    in MSYS2's UCRT64 shell ($msys\ucrt64.exe):  python tools/check.py"
Write-Host 'What next:    README.md, CONTRIBUTING.md, docs\conventions\platforms.md'
