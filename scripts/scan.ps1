# Hashes and virus-scans the files in a folder, and writes SHA256SUMS.txt and SCAN-REPORT.md there.
#   scripts/scan.ps1 [-Dir dist] [-RequireScan]
# -RequireScan also fails when no scanner ran. The release uses it, so that a runner image without
# Defender stops a release instead of shipping one with nothing to show.
param([string]$Dir = 'dist', [switch]$RequireScan)
$ErrorActionPreference = 'Stop'

$files = Get-ChildItem $Dir -File | Where-Object Name -NotIn 'SHA256SUMS.txt', 'SCAN-REPORT.md'
if (-not $files) { throw "Nothing to scan in $Dir" }

$scanner = Get-ChildItem "$env:ProgramData\Microsoft\Windows Defender\Platform\*\MpCmdRun.exe" -ErrorAction SilentlyContinue |
  Where-Object { $_.Directory.Name -match '^\d' } | Sort-Object { [version](($_.Directory.Name -split '-')[0]) } | Select-Object -Last 1 -ExpandProperty FullName
if (-not $scanner) {
  $fallback = "$env:ProgramFiles\Windows Defender\MpCmdRun.exe"
  if (Test-Path $fallback) { $scanner = $fallback }
}
$signatures = try { (Get-MpComputerStatus).AntivirusSignatureVersion } catch { 'unknown' }

$bad = $false
$sums = @()
$rows = foreach ($f in $files) {
  $hash = (Get-FileHash $f.FullName -Algorithm SHA256).Hash.ToLower()
  $sums += "$hash  $($f.Name)"
  $verdict = 'not scanned'
  if ($scanner) {
    $output = & $scanner -Scan -ScanType 3 -File $f.FullName -DisableRemediation | Out-String
    $verdict = switch ($LASTEXITCODE) { 0 { 'clean' } 2 { 'THREAT' } default { 'scan failed' } }
    if ($verdict -ne 'clean') { $bad = $true; Write-Host $output }
  } elseif ($RequireScan) { $bad = $true }
  Write-Host "$($f.Name)  $hash  $verdict"
  "| ``$($f.Name)`` | $($f.Length) | ``$hash`` | $verdict | [look up](https://www.virustotal.com/gui/file/$hash) |"
}

[IO.File]::WriteAllLines((Join-Path $files[0].DirectoryName 'SHA256SUMS.txt'), $sums)
[IO.File]::WriteAllLines((Join-Path $files[0].DirectoryName 'SCAN-REPORT.md'), @(
  '# Scan report', ''
  "$((Get-Date).ToUniversalTime().ToString('yyyy-MM-dd HH:mm')) UTC. Windows Defender, signatures $signatures.", ''
  '| File | Bytes | SHA-256 | Defender | VirusTotal |', '| --- | --- | --- | --- | --- |') + $rows)
if ($bad) { exit 1 }
