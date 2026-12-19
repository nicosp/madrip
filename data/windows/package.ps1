# SPDX-License-Identifier: GPL-3.0-or-later
#
# madrip for Windows from a Meson build (MSVC, ideally static):
# madrip-VERSION-windows-x64\ with both programs, Qt's DLLs and plugins
# (windeployqt), the MSVC runtime, the documentation and licences\,
# checked (every DLL needed is there or Windows' own), zipped; and with
# -Msi, an MSI of the same (WiX 5's wix).
#
#   package.ps1 -Build BUILD -Out OUT [-Msi]
#
# Run it from a Visual Studio developer prompt (for the runtime's DLLs and
# dumpbin), with Qt's bin directory on the PATH; meson compile package
# (or package-msi) runs it.  Windows PowerShell 5.1 or PowerShell 7.
param(
    [Parameter(Mandatory = $true)][string]$Build,
    [Parameter(Mandatory = $true)][string]$Out,
    [switch]$Msi
)
$ErrorActionPreference = 'Stop'

# A program, stopping if it fails (PowerShell 5.1 does not for itself).
function Invoke-Checked {
    # An array always: splatting a single string passes its characters.
    $exe = $args[0]
    $rest = @($args | Select-Object -Skip 1)
    & $exe @rest
    if ($LASTEXITCODE) { throw "$exe failed (exit status $LASTEXITCODE)" }
}

$top = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$Build = (Resolve-Path $Build).Path
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$info = Get-Content (Join-Path $Build 'meson-info\intro-projectinfo.json') |
        ConvertFrom-Json
$version = $info.version
$name = "madrip-$version-windows-x64"
$d = Join-Path $Out $name
if (Test-Path $d) { Remove-Item -Recurse -Force $d }
New-Item -ItemType Directory $d | Out-Null

# The programs; the window with Qt beside it.  No vc_redist installer (the
# runtime's DLLs follow) and no Direct3D shader compilers (a Widgets
# window draws without).
Copy-Item (Join-Path $Build 'cli\madrip.exe') $d
$gui = Join-Path $Build 'gui\madrip-gui.exe'
if (Test-Path $gui) {
    Copy-Item $gui $d
    # Qt's own translations for the languages the window speaks alone
    # (gui\translations\madrip_LANG.ts), not Qt's thirty.
    $languages = (Get-ChildItem (Join-Path $top 'gui\translations') `
                      -Filter 'madrip_*.ts' |
                  ForEach-Object { $_.BaseName.Substring(7) }) -join ','
    $only = if ($languages) { @('--translations', $languages) }
            else { @('--no-translations') }
    # No FFmpeg: madrip plays CD audio, which Windows' own media plugin
    # sends to the sound card; FFmpeg's is for decoding media files.
    $deploy = @('--release', '--no-compiler-runtime',
                '--no-system-d3d-compiler', '--no-system-dxc-compiler',
                '--no-opengl-sw', '--no-ffmpeg',
                '--exclude-plugins', 'ffmpegmediaplugin') + $only +
              @((Join-Path $d 'madrip-gui.exe'))
    Invoke-Checked windeployqt @deploy
    # Playing tracks needs Qt Multimedia's Windows plugin, if it is there.
    if ((Test-Path (Join-Path $d 'Qt6Multimedia.dll')) -and
        -not (Test-Path (Join-Path $d 'multimedia\windowsmediaplugin.dll'))) {
        throw 'Qt Multimedia without its Windows plugin: no playback'
    }
}
if (-not $env:VCToolsRedistDir) {
    throw 'VCToolsRedistDir is not set: run this from a Visual Studio developer prompt'
}
Copy-Item (Join-Path $env:VCToolsRedistDir 'x64\Microsoft.VC*.CRT\*.dll') $d

foreach ($f in 'COPYING', 'AUTHORS', 'README.md', 'NEWS.md') {
    Copy-Item (Join-Path $top $f) $d
}
# The catalogues of the libraries' and the command line's messages (made by
# the build where gettext's msgfmt is), where libmadrip looks beside the
# programs: share\locale (madrip_translations_dir()).
Get-ChildItem (Join-Path $Build 'po') -Recurse -Filter *.mo -ErrorAction SilentlyContinue |
    Where-Object { $_.Directory.Name -eq 'LC_MESSAGES' } |
    ForEach-Object {
        $lang = $_.Directory.Parent.Name
        $to = Join-Path $d "share\locale\$lang\LC_MESSAGES"
        New-Item -ItemType Directory -Force $to | Out-Null
        Copy-Item $_.FullName $to
    }

# The licences of what the package carries: madrip's, each subproject's
# the build used (not its Meson files'), Qt's, and those of vcpkg's
# libintl and libiconv where the build had them (VCPKG_INSTALLED_DIR,
# vcpkg's triplet directory).
$licences = Join-Path $d 'licences'
New-Item -ItemType Directory $licences | Out-Null
Copy-Item (Join-Path $top 'COPYING') $licences
Copy-Item (Join-Path $top 'data\licences\*') $licences
foreach ($sub in Get-ChildItem (Join-Path $top 'subprojects') -Directory) {
    if ($sub.Name -in 'packagefiles', 'packagecache') { continue }
    $files = Get-ChildItem $sub.FullName -File |
             Where-Object { $_.Name -match '^(COPYING|LICEN[SC]E)' -and
                            $_.Name -ne 'LICENSE.build' }
    if (-not $files) { throw "no licence file in subprojects\$($sub.Name)" }
    $to = Join-Path $licences $sub.Name
    New-Item -ItemType Directory $to | Out-Null
    $files | Copy-Item -Destination $to
}
if ($env:VCPKG_INSTALLED_DIR) {
    foreach ($port in 'gettext-libintl', 'libiconv') {
        $c = Join-Path $env:VCPKG_INSTALLED_DIR "share\$port\copyright"
        if (-not (Test-Path $c)) { continue }
        $to = Join-Path $licences $port
        New-Item -ItemType Directory -Force $to | Out-Null
        Copy-Item $c (Join-Path $to 'COPYING')
    }
}

# Every DLL the programs, Qt's DLLs and plugins need: here, or Windows'
# own.  A machine with Qt or Visual Studio installed would hide one
# missing, so those count only if they are here.
$here = Get-ChildItem $d -Recurse -Include *.dll, *.exe |
        ForEach-Object { $_.Name.ToLower() }
$ours = '^(qt6|msvcp|vcruntime|concrt|vccorlib)'
$missing = @()
foreach ($f in Get-ChildItem $d -Recurse -Include *.dll, *.exe) {
    $deps = Invoke-Checked dumpbin /nologo /dependents $f.FullName |
            Where-Object { $_ -match '^\s+(\S+\.dll)\s*$' } |
            ForEach-Object { $Matches[1].ToLower() }
    foreach ($dep in $deps) {
        if ($here -contains $dep) { continue }
        $system = Test-Path (Join-Path $env:WINDIR "System32\$dep")
        if ($dep -like 'api-ms-win-*' -or $dep -like 'ext-ms-*' -or
            ($system -and $dep -notmatch $ours)) { continue }
        $missing += "$($f.Name): $dep"
    }
}
if ($missing) { throw "not in the package: $($missing -join ', ')" }
Invoke-Checked (Join-Path $d 'madrip.exe') --version

$zip = Join-Path $Out "$name.zip"
if (Test-Path $zip) { Remove-Item $zip }
Compress-Archive -Path $d -DestinationPath $zip
Write-Output $zip

if ($Msi) {
    $msiPath = Join-Path $Out "$name.msi"
    Invoke-Checked wix build (Join-Path $PSScriptRoot 'madrip.wxs') `
        -arch x64 -d "Version=$version" `
        -d "Icon=$(Join-Path $top 'data\icons\madrip.ico')" `
        -bindpath "files=$d" -o $msiPath
    Write-Output $msiPath
}
