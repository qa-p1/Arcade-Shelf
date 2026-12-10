param([string]$Build = "build", [string]$QtPrefix = $env:QT_ROOT_DIR, [string]$Version = "0.4.0", [string]$Output = "dist")
$ErrorActionPreference = "Stop"
$Source = Split-Path -Parent $PSScriptRoot
$Stage = Join-Path (Resolve-Path $Build) "package-windows"
if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
cmake --install $Build --config Release --prefix $Stage
if ($LASTEXITCODE -ne 0) { throw "CMake install failed" }
if (Test-Path "$Stage/bin") { Get-ChildItem "$Stage/bin" | Move-Item -Destination $Stage; Remove-Item "$Stage/bin" }
# qmltooling holds the QML debugger/profiler plugins: never wanted in a release.
& "$QtPrefix/bin/windeployqt.exe" --release --qmldir "$Source/ui" --qmldir "$Source/vendor/arcade-link/design/qml/Arcade" --no-translations --no-compiler-runtime --skip-plugin-types qmltooling "$Stage/arcade-shelf.exe"
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed" }
if (Test-Path "$Stage/qmltooling") { Remove-Item -Recurse -Force "$Stage/qmltooling" }
# The VC++ runtime DLLs next to the app (app-local), instead of vc_redist.exe, which nothing ran.
$CrtArch = if ($env:PROCESSOR_ARCHITECTURE -eq "ARM64") { "arm64" } else { "x64" }
if (!$env:VCToolsRedistDir) { throw "VCToolsRedistDir is not set: run in an MSVC developer environment" }
$Crt = Get-ChildItem -Directory (Join-Path $env:VCToolsRedistDir $CrtArch) -Filter "Microsoft.VC*.CRT" | Select-Object -First 1
if (!$Crt) { throw "No VC++ runtime under $env:VCToolsRedistDir\$CrtArch" }
Copy-Item (Join-Path $Crt.FullName "*.dll") $Stage
foreach ($Dll in "vcruntime140.dll", "msvcp140.dll") {
    if (!(Test-Path (Join-Path $Stage $Dll))) { throw "$Dll missing from the payload" }
}
if (Test-Path "$QtPrefix/licenses") { Copy-Item -Recurse "$QtPrefix/licenses" "$Stage/share/arcade-shelf/licenses/Qt" }
New-Item -Force -ItemType Directory $Output | Out-Null
$OutputPath = (Resolve-Path $Output).Path
$env:QT_QPA_PLATFORM = "offscreen"
& "$Stage/arcade-shelf.exe" --version
if ($LASTEXITCODE -ne 0) { throw "Packaged executable smoke failed" }
# Keep this include outside STAGE so it cannot become part of the payload.
# Escape NSIS literals; no wildcard or recursive deletion is emitted.
$UninstallFiles = Join-Path (Resolve-Path $Build) "shelf-uninstall-files.nsh"
$Payload = @(Get-ChildItem -LiteralPath $Stage -Recurse -Force)
$UninstallLines = @('; Generated from the staged Shelf payload. Do not edit.')
foreach ($File in ($Payload | Where-Object { !$_.PSIsContainer } | Sort-Object FullName)) {
    $Relative = $File.FullName.Substring($Stage.Length + 1).Replace('$', '$$').Replace('"', '$\"')
    $UninstallLines += 'Delete "$INSTDIR\' + $Relative + '"'
}
foreach ($Directory in ($Payload | Where-Object { $_.PSIsContainer } | Sort-Object { $_.FullName.Length } -Descending)) {
    $Relative = $Directory.FullName.Substring($Stage.Length + 1).Replace('$', '$$').Replace('"', '$\"')
    $UninstallLines += 'RMDir "$INSTDIR\' + $Relative + '"'
}
[System.IO.File]::WriteAllLines($UninstallFiles, $UninstallLines, [System.Text.UTF8Encoding]::new($false))
$Makensis = (Get-Command makensis.exe -ErrorAction SilentlyContinue).Source
if (!$Makensis) { $Makensis = "${env:ProgramFiles(x86)}/NSIS/makensis.exe" }
$Architecture = if ($env:PROCESSOR_ARCHITECTURE -eq "ARM64") { "arm64" } else { "x64" }
& $Makensis "/DVERSION=$Version" "/DSOURCE=$Source" "/DSTAGE=$Stage" "/DUNINSTALL_FILES=$UninstallFiles" "/DOUTPUT=$OutputPath/Arcade-Shelf-$Version-windows-$Architecture.exe" "$Source/packaging/windows/installer.nsi"
if ($LASTEXITCODE -ne 0) { throw "NSIS packaging failed" }
