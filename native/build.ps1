# Builds native\build\GhostHunterPro.exe with MSVC (VS Build Tools) and the WebView2 SDK.
# Usage: powershell -ExecutionPolicy Bypass -File native\build.ps1 -WebView2Sdk <path to Microsoft.Web.WebView2 package>
param(
    [Parameter(Mandatory = $true)][string]$WebView2Sdk,
    [switch]$DebugBuild
)
$ErrorActionPreference = 'Stop'

$native = $PSScriptRoot
$root = Split-Path $native -Parent
$out = Join-Path $native 'build'
New-Item -ItemType Directory -Force $out | Out-Null

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'MSVC (Visual Studio Build Tools with C++) not found.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'

$wvInclude = Join-Path $WebView2Sdk 'build\native\include'
$wvLib = Join-Path $WebView2Sdk 'build\native\x64'
foreach ($p in @($wvInclude, $wvLib)) { if (-not (Test-Path $p)) { throw "WebView2 SDK path missing: $p" } }

# Resource script: icon + every embedded file the app reads at runtime.
function Get-RcPath([string]$path) { '"' + ((Resolve-Path $path).Path -replace '\\', '\\') + '"' }
$ui = Join-Path $root 'ghosthunter_app\ui'
$lines = @(
    '1 ICON ' + (Get-RcPath (Join-Path $root 'ghosthunter.ico')),
    'UI_HTML RCDATA ' + (Get-RcPath (Join-Path $ui 'ghost_hunter_ui.html')),
    'RULES_JSON RCDATA ' + (Get-RcPath (Join-Path $native 'data\rules.json')),
    'LUDUSAVI_JSON RCDATA ' + (Get-RcPath (Join-Path $root 'ghosthunter_app\data\ludusavi_windows_index.json'))
)
foreach ($font in Get-ChildItem (Join-Path $ui 'fonts') -Filter *.ttf) {
    $name = 'FONT_' + ($font.BaseName.ToUpperInvariant() -replace '-', '_')
    $lines += "$name RCDATA " + (Get-RcPath $font.FullName)
}
$rc = Join-Path $out 'app.rc'
Set-Content -Path $rc -Value $lines -Encoding ascii

$opt = if ($DebugBuild) { '/Od /Zi' } else { '/O2 /GL' }
$ltcg = if ($DebugBuild) { '/DEBUG' } else { '/LTCG' }
$main = Join-Path $native 'src\main.cpp'
$exe = Join-Path $out 'GhostHunterPro.exe'
$res = Join-Path $out 'app.res'
$bat = Join-Path $out 'build.bat'
$clLine = (@(
    "cl /nologo /std:c++17 $opt /EHsc /utf-8 /MT /W3 /permissive- /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN",
    "/I`"$wvInclude`" /Fo`"$out\\`" /Fe`"$exe`" `"$main`" `"$res`"",
    "/link $ltcg /SUBSYSTEM:WINDOWS /LIBPATH:`"$wvLib`" || exit /b 1"
) -join ' ')
Set-Content -Path $bat -Encoding ascii -Value @(
    '@echo off',
    "call `"$vcvars`" >nul || exit /b 1",
    "rc /nologo /fo `"$res`" `"$rc`" || exit /b 1",
    $clLine
)
cmd /c "`"$bat`""
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
Write-Host "Built $exe"
