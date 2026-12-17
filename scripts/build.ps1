# Builds FluentBrowser (Release x64) and assembles dist\FluentBrowser\ portable folder.
# Prereq: scripts\fetch-cef.ps1 has been run once.
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Cef = Join-Path $Root "third_party\cef\current"
if (-not (Test-Path $Cef)) { throw "CEF not found. Run scripts\fetch-cef.ps1 first." }
# NuGet restore (nuget.exe on PATH, or VS's bundled one)
$nuget = (Get-Command nuget -ErrorAction SilentlyContinue).Source
if (-not $nuget) { throw "nuget.exe not found on PATH. Install NuGet CLI or use Visual Studio Developer PowerShell." }
& $nuget restore (Join-Path $Root "FluentBrowser.sln")
if ($LASTEXITCODE -ne 0) { throw "nuget restore failed: $LASTEXITCODE" }
# Find msbuild via vswhere
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$msbuild = & $vswhere -latest -requires Microsoft.Component.MSBuild -find MSBuild\**\Bin\MSBuild.exe | Select-Object -First 1
if (-not $msbuild) { throw "MSBuild not found (Visual Studio 2022 required)." }
Remove-Item (Join-Path $Root "x64\Release\FluentBrowser") -Recurse -Force -ErrorAction SilentlyContinue
& $msbuild (Join-Path $Root "FluentBrowser.sln") /p:Configuration=Release /p:Platform=x64 /m
if ($LASTEXITCODE -ne 0) { throw "MSBuild failed: $LASTEXITCODE" }
$Out = Join-Path $Root "x64\Release\FluentBrowser"
$Dist = Join-Path $Root "dist\FluentBrowser"
if (Test-Path $Dist) { Remove-Item $Dist -Recurse -Force }
New-Item -ItemType Directory -Force $Dist | Out-Null
Copy-Item "$Out\*" $Dist -Recurse -Force
# Do not ship debug symbols / import libs.
Get-ChildItem $Dist -Recurse -Include *.pdb,*.lib,*.exp | Remove-Item -Force
# VC++ runtime: app and CEF wrapper are /MD, so a clean PC without the
# Visual C++ Redistributable cannot start the exe. Ship the CRT DLLs.
$VcRedist = Get-ChildItem "${env:ProgramFiles}\Microsoft Visual Studio\2022\*\VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT" -Directory -ErrorAction SilentlyContinue | Sort-Object FullName -Descending | Select-Object -First 1
if (-not $VcRedist) { $VcRedist = Get-ChildItem "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\*\VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT" -Directory -ErrorAction SilentlyContinue | Select-Object -First 1 }
if (-not $VcRedist) { throw "VC143 CRT redist folder not found; cannot ship a portable build." }
Copy-Item (Join-Path $VcRedist.FullName "*.dll") $Dist -Force
Write-Host "CRT from $($VcRedist.FullName)"
# CEF runtime. Layout of the binary distribution: DLLs/snapshot bins live in
# Release\, but icudtl.dat and the .pak files live in Resources\ (NOT Release\).
# The previous version looked for everything in Release\ and silently skipped
# missing files, so icudtl.dat/resources.pak never shipped and CefInitialize
# failed at startup with no window (found 2026-12-17). Missing = hard error now.
$CefRel = Join-Path $Cef "Release"
$CefRes = Join-Path $Cef "Resources"
foreach ($f in @("libcef.dll","chrome_elf.dll","v8_context_snapshot.bin")) {
    $p = Join-Path $CefRel $f
    if (-not (Test-Path $p)) { throw "Required CEF file missing: $p" }
    Copy-Item $p $Dist -Force
}
# Optional CEF runtime files: present in some CEF versions, absent in others
# (dxil.dll and snapshot_blob.bin disappeared by CEF 158; the CEF 158
# redistribution list requires only libcef.dll, chrome_elf.dll, icudtl.dat
# and v8_context_snapshot.bin). Copy when present, never fail.
Write-Host "CEF Release contents:"
Get-ChildItem $CefRel | Select-Object Name, Length | Format-Table -AutoSize | Out-String | Write-Host
foreach ($f in @("bootstrap.exe","bootstrapc.exe","d3dcompiler_47.dll","dxcompiler.dll","vk_swiftshader.dll","vk_swiftshader_icd.json","vulkan-1.dll")) {
    $p = Join-Path $CefRel $f
    if (-not (Test-Path $p)) { throw "Required CEF158 file missing from dist: $p" }
    Copy-Item $p $Dist -Force
}
foreach ($f in @("libEGL.dll","libGLESv2.dll","dxil.dll","snapshot_blob.bin")) {
    $p = Join-Path $CefRel $f
    if (Test-Path $p) { Copy-Item $p $Dist -Force } else { Write-Host "Optional CEF file not in this version, skipping: $f" }
}
foreach ($f in @("icudtl.dat","resources.pak","chrome_100_percent.pak","chrome_200_percent.pak")) {
    $p = Join-Path $CefRes $f
    if (-not (Test-Path $p)) { throw "Required CEF resource missing: $p" }
    Copy-Item $p $Dist -Force
}
if (-not (Test-Path (Join-Path $CefRes "locales"))) { throw "CEF locales missing: $CefRes\locales" }
Copy-Item (Join-Path $CefRes "locales") $Dist -Recurse -Force
# Trim CEF locales to Japanese only to slim the download (full set is ~100 files).
Get-ChildItem (Join-Path $Dist "locales") -Filter *.pak |
    Where-Object { $_.Name -notin @("ja.pak","en-US.pak") } |
    Remove-Item -Force
# Prune Windows App SDK language folders to Japanese + English fallback
# (self-contained deployment ships ~80 of them: af-ZA, am-ET, ...).
Get-ChildItem $Dist -Directory |
    Where-Object { $_.Name -match '^[a-z]{2,3}(-[A-Za-z]+)+$' -and $_.Name -notin @("ja-JP","en-us","en-US") } |
    Remove-Item -Recurse -Force
# WebView2 is referenced only for a header; its loader is unused at runtime.
Remove-Item (Join-Path $Dist "WebView2Loader.dll") -Force -ErrorAction SilentlyContinue
# resources.pri: WinUI needs it next to the exe (missing = startup crash in
# XamlControlsResources). MSBuild may leave it in obj\ instead of the output
# folder for unpackaged projects, so search the build tree and copy it in.
if (-not (Test-Path (Join-Path $Dist "resources.pri"))) {
    $pri = Get-ChildItem $Root -Recurse -Filter "resources.pri" -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -notlike "*\dist\*" } | Select-Object -First 1
    if ($pri) { Copy-Item $pri.FullName $Dist -Force; Write-Host "Copied resources.pri from $($pri.FullName)" }
    else { throw "resources.pri not found anywhere in build tree - refusing to ship" }
}
Write-Host "Portable folder contents (before verify):"
Get-ChildItem $Dist -Recurse | Select-Object FullName, Length | Format-Table -AutoSize | Out-String | Write-Host
# Verify the portable folder actually contains everything needed to start.
foreach ($f in @("FluentBrowser.exe","libcef.dll","chrome_elf.dll","icudtl.dat","resources.pak","chrome_100_percent.pak","chrome_200_percent.pak","v8_context_snapshot.bin","Microsoft.UI.Xaml.dll","Microsoft.UI.Xaml.Controls.dll","Microsoft.UI.Xaml.Controls.pri","Microsoft.WindowsAppRuntime.dll","msvcp140.dll","vcruntime140.dll","vcruntime140_1.dll","locales\ja.pak","locales\en-US.pak","resources.pri","App.xbf","MainWindow.xbf","bootstrap.exe","dxcompiler.dll","Microsoft.UI.pri")) {
    if (-not (Test-Path (Join-Path $Dist $f))) { throw "Portable folder is missing $f - refusing to zip a build that cannot start." }
}
Write-Host "Portable folder contents:"
Get-ChildItem $Dist | Select-Object Name, Length | Format-Table -AutoSize | Out-String | Write-Host
Write-Host "Portable folder ready: $Dist"
Compress-Archive -Path "$Dist\*" -DestinationPath (Join-Path $Root "dist\FluentBrowser-win-x64.zip") -Force
Write-Host "Zip: dist\FluentBrowser-win-x64.zip"
