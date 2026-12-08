param([string]$QtRoot='D:\Qt', [switch]$Deploy)
$ErrorActionPreference='Stop'
$source=$PSScriptRoot
$qt=Join-Path $QtRoot '6.12.0\mingw_64'
$compiler=Join-Path $QtRoot 'Tools\mingw1310_64\bin'
$cmake=Join-Path $QtRoot 'Tools\CMake_64\bin\cmake.exe'
$ninja=Join-Path $QtRoot 'Tools\Ninja\ninja.exe'
$env:PATH="$compiler;$(Join-Path $QtRoot 'Tools\Ninja');$env:PATH"
$build=Join-Path $source 'build'
& $cmake -S $source -B $build -G Ninja '-DCMAKE_BUILD_TYPE=Release' "-DCMAKE_MAKE_PROGRAM:FILEPATH=$ninja" "-DCMAKE_PREFIX_PATH=$qt" "-DCMAKE_CXX_COMPILER=$(Join-Path $compiler 'g++.exe')"
if($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
& $cmake --build $build --parallel 6
if($LASTEXITCODE -ne 0) { throw 'Build failed' }
if($Deploy) {
    $dist=Join-Path $source 'dist'
    New-Item -ItemType Directory -Path $dist -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $build 'WITStereoView.exe') -Destination $dist -Force
    & (Join-Path $qt 'bin\windeployqt.exe') --release --compiler-runtime --no-translations --no-opengl-sw --dir $dist (Join-Path $dist 'WITStereoView.exe')
    if($LASTEXITCODE -ne 0) { throw 'Deployment failed' }
    # Keep the bundled --check-display / startup checks usable without a Qt
    # installation or an interactive desktop during release verification.
    $headlessPlugin=Join-Path $qt 'plugins\platforms\qoffscreen.dll'
    if(Test-Path -LiteralPath $headlessPlugin) {
        Copy-Item -LiteralPath $headlessPlugin -Destination (Join-Path $dist 'platforms\qoffscreen.dll') -Force
    }
    $licenses=Join-Path $dist 'licenses'
    New-Item -ItemType Directory -Path $licenses -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $QtRoot 'Licenses\LICENSE') -Destination (Join-Path $licenses 'Qt-LICENSE.txt') -Force
    foreach($part in @('gcc','winpthreads','mingw-w64')) {
        Copy-Item -LiteralPath (Join-Path $QtRoot "Tools\mingw1310_64\licenses\$part") -Destination $licenses -Recurse -Force
    }
    foreach($module in @('qtbase','qtmultimedia','qtsvg')) {
        Copy-Item -LiteralPath (Join-Path $qt "sbom\$module-6.12.0.spdx.json") -Destination $licenses -Force
    }
}
