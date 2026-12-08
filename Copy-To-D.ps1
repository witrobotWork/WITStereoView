param([string]$Destination='D:\WitWork\Qt\WITStereoView')
$ErrorActionPreference='Stop'
$target=[System.IO.Path]::GetFullPath($Destination).TrimEnd('\')
$allowed=[System.IO.Path]::GetFullPath('D:\WitWork\Qt').TrimEnd('\')+'\'
if(-not $target.StartsWith($allowed,[System.StringComparison]::OrdinalIgnoreCase)) { throw 'Destination must be inside D:\WitWork\Qt' }
if(Test-Path -LiteralPath $target) { throw 'Destination exists. Choose a new empty project path to avoid overwriting work.' }
New-Item -ItemType Directory -Path $target | Out-Null
# Build caches contain absolute paths; copy source, assets, validation, and the
# deployed app, then let CMake create a fresh build folder on the destination.
Get-ChildItem -LiteralPath $PSScriptRoot -Force | Where-Object { $_.Name -notin @('build','.git') } | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination $target -Recurse
}
Write-Output "Project copied to $target"
