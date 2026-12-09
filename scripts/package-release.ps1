param(
    [Parameter(Mandatory=$true)][string]$RuntimeDir,
    [string]$Version = '0.11.14',
    [string]$OutputDirectory = ''
)
$ErrorActionPreference = 'Stop'
$runtime = (Resolve-Path -LiteralPath $RuntimeDir).ProviderPath.TrimEnd('\')
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) { $OutputDirectory = Split-Path -Parent $runtime }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$exe = Join-Path $runtime "WITStereoView_$Version.exe"
if (!(Test-Path -LiteralPath $exe)) { throw "Versioned EXE missing: $exe" }
if (!(Test-Path -LiteralPath (Join-Path $runtime 'platforms\qwindows.dll'))) { throw 'Missing Qt Windows platform plugin' }
if (!(Test-Path -LiteralPath (Join-Path $runtime 'licenses'))) { throw 'Missing third-party license directory' }
$otherExe = @(Get-ChildItem -LiteralPath $runtime -File -Filter '*.exe' | Where-Object { $_.Name -ne "WITStereoView_$Version.exe" })
if ($otherExe.Count -gt 0) { throw 'Runtime contains other EXE versions; curate the release directory first' }
if (Test-Path -LiteralPath (Join-Path $runtime 'logs')) { throw 'Runtime contains logs; use a clean staging directory' }
$sums = [ordered]@{}
Get-ChildItem -LiteralPath $runtime -Recurse -File | Where-Object { $_.Name -ne 'SHA256SUMS.json' } | Sort-Object FullName | ForEach-Object {
    $relative = $_.FullName.Substring($runtime.Length + 1).Replace('\','/')
    $sums[$relative] = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
}
$sums | ConvertTo-Json -Depth 3 | Set-Content -LiteralPath (Join-Path $runtime 'SHA256SUMS.json') -Encoding UTF8
$zipPath = Join-Path $OutputDirectory "WITStereoView-$Version-win64.zip"
if (Test-Path -LiteralPath $zipPath) { throw "Archive exists; preserve it before packaging again: $zipPath" }
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($runtime,$zipPath,[System.IO.Compression.CompressionLevel]::Optimal,$true)
$sum = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
"$sum  $(Split-Path -Leaf $zipPath)" | Set-Content -LiteralPath "$zipPath.sha256" -Encoding ASCII
Write-Output "Packaged: $zipPath"
