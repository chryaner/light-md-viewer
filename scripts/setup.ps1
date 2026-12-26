# Builds the Windows installer with NSIS, which it downloads and checks. For CI, whose runners have none.
#   scripts/setup.ps1 -Version 0.2.0 -Exe C:\full\path\light-md-viewer.exe -Out C:\full\path\setup.exe
param([Parameter(Mandatory)][string]$Version, [Parameter(Mandatory)][string]$Exe, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$Exe, $Out = $Exe, $Out | ForEach-Object { $_ -replace '/', '\' }  # NSIS finds no files behind a '/'

$nsis = '3.13'
$sha256 = 'ba63dffc4410ee89193e1cb5a41989991bd77c61068da17e3156d136b7b0b3d8'
$dir = Join-Path ([IO.Path]::GetTempPath()) "nsis-$nsis-$PID"
New-Item -ItemType Directory $dir | Out-Null
try {
  # curl, because SourceForge answers a browser with a page instead of the file.
  curl.exe -fsSL --retry 3 -o "$dir\nsis.zip" "https://downloads.sourceforge.net/project/nsis/NSIS%203/$nsis/nsis-$nsis.zip"
  if ($LASTEXITCODE) { throw "NSIS download failed ($LASTEXITCODE)" }
  if ((Get-FileHash "$dir\nsis.zip" -Algorithm SHA256).Hash -ne $sha256) { throw 'NSIS does not match its hash' }
  Expand-Archive "$dir\nsis.zip" $dir
  & "$dir\nsis-$nsis\makensis.exe" /V2 /WX "/DVERSION=$Version" "/DEXE=$Exe" "/DOUT=$Out" "$PSScriptRoot\..\res\setup.nsi"
  if ($LASTEXITCODE) { throw "makensis failed ($LASTEXITCODE)" }
} finally {
  Remove-Item $dir -Recurse -Force
}
