# Compatibility entry: use the portable root script.
& (Join-Path (Split-Path $PSScriptRoot -Parent) "build.ps1") @args
