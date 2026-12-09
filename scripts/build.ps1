param(
    [string]$QtSdk = 'D:\Qt\6.12.0\mingw_64',
    [string]$CompilerBin = 'D:\Qt\Tools\mingw1310_64\bin',
    [string]$BuildDir = '',
    [string]$ArtifactsDir = '',
    [ValidateRange(1,32)][int]$Jobs = 6,
    [switch]$RunTests,
    [switch]$Deploy
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($BuildDir)) { $BuildDir = Join-Path $repo 'build' }
if (!(Test-Path -LiteralPath (Join-Path $QtSdk 'lib\cmake\Qt6\Qt6Config.cmake'))) {
    throw "Qt SDK not found: $QtSdk"
}
$compiler = Join-Path $CompilerBin 'g++.exe'
if (!(Test-Path -LiteralPath $compiler)) { throw "Compiler not found: $compiler" }
$cmake = (Get-Command cmake.exe -ErrorAction Stop).Source
$ninja = (Get-Command ninja.exe -ErrorAction Stop).Source
$ctest = Join-Path (Split-Path -Parent $cmake) 'ctest.exe'
$env:PATH = "$CompilerBin;$(Join-Path $QtSdk 'bin');$env:PATH"
& $cmake -S $repo -B $BuildDir -G Ninja '-DCMAKE_BUILD_TYPE=Release' '-DBUILD_TESTING=ON' `
    "-DCMAKE_MAKE_PROGRAM:FILEPATH=$ninja" "-DCMAKE_PREFIX_PATH:PATH=$QtSdk" "-DCMAKE_CXX_COMPILER:FILEPATH=$compiler"
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
$targets = @('WITStereoView')
if ($RunTests) {
    $targets += @('text_capture_tests','jpeg_integrity_tests','frameimusync_tests',
        'reception_pipeline_tests','syncverification_tests','streamaudit_tests',
        'samplegrabber_tests','recording_tests','event_tests','protocol_tests',
        'exposure_tests','realtime_tests')
}
& $cmake --build $BuildDir --parallel $Jobs --target @targets
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
if ($RunTests) {
    $oldPlatform = $env:QT_QPA_PLATFORM
    try {
        $env:QT_QPA_PLATFORM = 'offscreen'
        & $ctest --test-dir $BuildDir --output-on-failure
        if ($LASTEXITCODE -ne 0) { throw 'CTest failed; inspect the failing test before publishing' }
    }
    finally {
        if ($null -eq $oldPlatform) { Remove-Item Env:\QT_QPA_PLATFORM -ErrorAction SilentlyContinue }
        else { $env:QT_QPA_PLATFORM = $oldPlatform }
    }
}
if ($Deploy) {
    $cmakeText = Get-Content -LiteralPath (Join-Path $repo 'CMakeLists.txt') -Raw
    $versionMatch = [regex]::Match($cmakeText, 'project\(WITStereoView\s+VERSION\s+([0-9.]+)')
    if (!$versionMatch.Success) { throw 'Cannot read application version from CMakeLists.txt' }
    $version = $versionMatch.Groups[1].Value
    if ([string]::IsNullOrWhiteSpace($ArtifactsDir)) { $ArtifactsDir = Join-Path $repo 'artifacts' }
    $runtime = Join-Path $ArtifactsDir "WITStereoView-$version-win64"
    if (Test-Path -LiteralPath $runtime) { throw "Runtime output exists; use a new directory or preserve it first: $runtime" }
    New-Item -ItemType Directory -Path $runtime -Force | Out-Null
    $app = Join-Path $runtime "WITStereoView_$version.exe"
    Copy-Item -LiteralPath (Join-Path $BuildDir 'WITStereoView.exe') -Destination $app
    & (Join-Path $QtSdk 'bin\windeployqt.exe') --release --compiler-runtime --no-translations --no-opengl-sw --dir $runtime $app
    if ($LASTEXITCODE -ne 0) { throw 'Qt deployment failed' }
    $offscreen = Join-Path $QtSdk 'plugins\platforms\qoffscreen.dll'
    if (Test-Path -LiteralPath $offscreen) { Copy-Item -LiteralPath $offscreen -Destination (Join-Path $runtime 'platforms\qoffscreen.dll') }
    $licenseDir = Join-Path $runtime 'licenses'
    New-Item -ItemType Directory -Path $licenseDir -Force | Out-Null
    $qtRoot = Split-Path -Parent (Split-Path -Parent $QtSdk)
    $qtLicense = Join-Path $qtRoot 'Licenses\LICENSE'
    if (Test-Path -LiteralPath $qtLicense) { Copy-Item -LiteralPath $qtLicense -Destination (Join-Path $licenseDir 'Qt-LICENSE.txt') }
    foreach ($part in @('gcc','winpthreads','mingw-w64')) {
        $partPath = Join-Path (Split-Path -Parent $CompilerBin) "licenses\$part"
        if (Test-Path -LiteralPath $partPath) { Copy-Item -LiteralPath $partPath -Destination $licenseDir -Recurse }
    }
    foreach ($sbom in Get-ChildItem -LiteralPath (Join-Path $QtSdk 'sbom') -Filter '*.spdx.json' -File -ErrorAction SilentlyContinue) {
        if ($sbom.Name -match '^(qtbase|qtmultimedia|qtsvg)-') { Copy-Item -LiteralPath $sbom.FullName -Destination $licenseDir }
    }
    Copy-Item -LiteralPath (Join-Path $repo 'LICENSE_STATUS.md') -Destination $runtime
    Copy-Item -LiteralPath (Join-Path $repo 'README.md') -Destination $runtime
    Copy-Item -LiteralPath (Join-Path $repo 'CHANGELOG.md') -Destination $runtime
    Copy-Item -LiteralPath (Join-Path $repo 'docs') -Destination $runtime -Recurse
    Copy-Item -LiteralPath (Join-Path $repo 'release') -Destination $runtime -Recurse
    Copy-Item -LiteralPath (Join-Path $repo 'release\RELEASE_NOTES.md') -Destination $runtime
    & (Join-Path $PSScriptRoot 'package-release.ps1') -RuntimeDir $runtime -Version $version -OutputDirectory $ArtifactsDir
}
Write-Output "Built: $(Join-Path $BuildDir 'WITStereoView.exe')"
