# Creates .deps/ (git-ignored): OBS headers, import libs generated from the installed OBS, and
# the prebuilt Qt that OBS itself is built with. Run once (and again after an OBS major update).
param(
    [string]$ObsVersion = "33.0.3",        # must match the installed OBS
    [string]$DepsVersion = "2026-10-23",   # obs-deps release used by that OBS version (CMakePresets.json)
    [string]$ObsDir = "C:\Program Files\obs-studio"
)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$deps = Join-Path $root ".deps"
New-Item -ItemType Directory -Force $deps, "$deps\lib", "$deps\obs" | Out-Null

# 1. Qt (same build OBS ships)
if (-not (Test-Path "$deps\qt\lib\cmake\Qt6")) {
    $zip = "$deps\windows-deps-qt6.zip"
    Invoke-WebRequest "https://github.com/obsproject/obs-deps/releases/download/$DepsVersion/windows-deps-qt6-$DepsVersion-x64.zip" -OutFile $zip
    Expand-Archive $zip "$deps\qt" -Force
}

# 2. OBS headers (libobs + frontend API) from the matching tag
$src = Join-Path $env:TEMP "obs-src-$ObsVersion"
if (-not (Test-Path "$src\libobs")) {
    git clone --quiet --depth 1 --branch $ObsVersion --filter=blob:none --sparse https://github.com/obsproject/obs-studio.git $src
    git -C $src sparse-checkout set libobs frontend/api
}
Remove-Item "$deps\obs\libobs", "$deps\obs\frontend-api" -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item "$src\libobs" "$deps\obs\libobs" -Recurse
New-Item -ItemType Directory -Force "$deps\obs\frontend-api" | Out-Null
Copy-Item "$src\frontend\api\obs-frontend-api.h" "$deps\obs\frontend-api\"
Copy-Item "$root\deps\obsconfig.h" "$deps\obs\libobs\obsconfig.h"

# 3. Import libs from the installed OBS DLLs
$genlibs = @"
@echo off
call "$root\scripts\env.cmd" || exit /b 1
cd /d "$deps\lib"
for %%N in (obs obs-frontend-api) do (
  echo LIBRARY %%N> %%N.def
  echo EXPORTS>> %%N.def
  for /f "tokens=4" %%E in ('dumpbin /exports "$ObsDir\bin\64bit\%%N.dll" ^| findstr /R /C:"^ *[0-9][0-9]* *[0-9A-F][0-9A-F]* *[0-9A-F]"') do echo     %%E>> %%N.def
  lib /nologo /def:%%N.def /machine:x64 /out:%%N.lib || exit /b 1
)
"@
$tmp = Join-Path $env:TEMP "obs-autoreplay-genlibs.cmd"
Set-Content $tmp $genlibs -Encoding ASCII
cmd /c $tmp
if ($LASTEXITCODE -ne 0) { throw "import lib generation failed" }
Write-Host "Dependencies ready in $deps"
