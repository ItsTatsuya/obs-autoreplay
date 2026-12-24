# Creates .deps/ (git-ignored): OBS headers, import libs generated from the installed OBS, the
# prebuilt Qt that OBS itself is built with, and the speech runtime and model of the voice trigger. Run once (and again after an OBS major update).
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
# 4. Voice trigger: sherpa-onnx (static libraries, includes ONNX Runtime) and its English keyword model
function Get-Checked([string]$Url, [string]$Sha256, [string]$Out) {
    if (-not (Test-Path $Out)) { Invoke-WebRequest $Url -OutFile $Out }
    if ((Get-FileHash $Out -Algorithm SHA256).Hash -ne $Sha256) { throw "Wrong checksum: $Out (delete it and try again)" }
}
$dl = "$deps\download"
$sherpa = "https://github.com/k2-fsa/sherpa-onnx/releases/download"
$sherpaVersion = "2.0.4"
$tar = "$env:SystemRoot\System32\tar.exe" # not Git's GNU tar, which takes C: for a host name
New-Item -ItemType Directory -Force $dl, "$deps\sherpa\lib", "$deps\voice-model" | Out-Null
if (-not (Test-Path "$deps\sherpa\lib\sherpa-onnx-c-api.lib")) {
    $name = "sherpa-onnx-v$sherpaVersion-win-x64-static-MD-Release-no-tts-lib"
    Get-Checked "$sherpa/v$sherpaVersion/$name.tar.bz2" "bac9be48d35c8e439d543cee2263fcd370c6feb3a1e0454aa1407b6991d9ece3" "$dl\$name.tar.bz2"
    & $tar -xf "$dl\$name.tar.bz2" -C $dl
    if ($LASTEXITCODE -ne 0) { throw "could not unpack $name" }
    Get-ChildItem "$dl\$name" -Recurse -Filter *.lib | Copy-Item -Destination "$deps\sherpa\lib"
}
Get-Checked "https://raw.githubusercontent.com/k2-fsa/sherpa-onnx/v$sherpaVersion/sherpa-onnx/c-api/c-api.h" "584fab7e0a2e5efc2655fcf181f5949bf2fb506fbec0994c042cdf57b3ed277b" "$deps\sherpa\c-api.h"
if (-not (Test-Path "$deps\voice-model\joiner.onnx")) {
    $name = "sherpa-onnx-kws-zipformer-gigaspeech-3.3M-2024-01-01"
    Get-Checked "$sherpa/kws-models/$name.tar.bz2" "f170013b4716e41b62b9bfd809687c207cef798ef9bc6534d524e17af9b6561a" "$dl\$name.tar.bz2"
    & $tar -xf "$dl\$name.tar.bz2" -C $dl
    if ($LASTEXITCODE -ne 0) { throw "could not unpack $name" }
    $part = "epoch-12-avg-2-chunk-16-left-64"
    Copy-Item "$dl\$name\encoder-$part.int8.onnx" "$deps\voice-model\encoder.onnx"
    Copy-Item "$dl\$name\decoder-$part.onnx" "$deps\voice-model\decoder.onnx"
    Copy-Item "$dl\$name\tokens.txt" "$deps\voice-model\tokens.txt"
    Copy-Item "$dl\$name\joiner-$part.int8.onnx" "$deps\voice-model\joiner.onnx"
}
Write-Host "Dependencies ready in $deps"
