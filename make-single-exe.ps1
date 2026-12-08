# Build a single self-extracting .exe (WITStereoView_<Version>_single.exe).
# On first run it unpacks dist/ into %LOCALAPPDATA%\WITStereoView\<Version> and then
# launches WITStereoView.exe. Rebuild after every version bump; also update the
# Version constant in Launcher.cs to match.
param([string]$Version = "0.8.4")
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$payload = Join-Path $root 'payload.zip'
Remove-Item $payload -ErrorAction SilentlyContinue
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$dist = Join-Path $root 'dist'
$zip = [System.IO.Compression.ZipFile]::Open($payload, 'Create')
Get-ChildItem -Path $dist -Recurse -File |
  Where-Object { $_.FullName -notmatch '\\dist\\logs\\' } |
  ForEach-Object {
    $rel = $_.FullName.Substring($dist.Length + 1) -replace '\\', '/'
    $entry = $zip.CreateEntry($rel, [System.IO.Compression.CompressionLevel]::Optimal)
    $es = $entry.Open(); $fs = [System.IO.File]::OpenRead($_.FullName)
    $fs.CopyTo($es); $es.Dispose(); $fs.Dispose()
  }
$zip.Dispose()
$csc = 'C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe'
$ref = 'C:\Program Files (x86)\Reference Assemblies\Microsoft\Framework\.NETFramework\v4.8'
$out = "$root\WITStereoView_" + $Version + "_single.exe"
& $csc /nologo /target:winexe /platform:x64 /optimize+ /r:"$ref\System.IO.Compression.dll" /r:"$ref\System.IO.Compression.FileSystem.dll" "/resource:$payload,payload.zip" "/out:$out" (Join-Path $root 'Launcher.cs')
Remove-Item $payload -ErrorAction SilentlyContinue
Write-Host ("Built " + $out)
