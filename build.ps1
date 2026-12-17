param(
    [string]$QtDir=$env:WIT_QTDIR,
    [string]$CompilerDir=$env:WIT_COMPILER_BIN,
    [string]$CMake='cmake',
    [string]$Ninja='ninja',
    [string]$StageRoot='',
    [string]$OutputDir='',
    [string]$RuntimeTemplate='',
    [string]$IspTool='',
    [switch]$BuildWorkers,
    [string]$Gd32Python='python',
    [string]$HandPython='',
    [string]$YoloPython='',
    [string]$CalibrationPython='',
    [string]$DepthPython='',
    [switch]$RunTests
)
$ErrorActionPreference='Stop'
$root=$PSScriptRoot
if(!$QtDir -or !(Test-Path -LiteralPath (Join-Path $QtDir 'bin\windeployqt.exe'))){
    throw 'Set -QtDir to a Qt 6 MinGW kit (example: C:\Qt\6.12.0\mingw_64). See docs/BUILD.md.'
}
if(!$CompilerDir){
    throw 'Set -CompilerDir to the matching MinGW bin directory.'
}
if(!(Test-Path -LiteralPath (Join-Path $CompilerDir 'g++.exe'))){throw 'g++.exe was not found'}
$cmakeExe=(Get-Command $CMake -ErrorAction Stop).Source
$ninjaExe=(Get-Command $Ninja -ErrorAction Stop).Source
$env:PATH="$CompilerDir;$(Join-Path $QtDir 'bin');$env:PATH"
if(!$OutputDir){$OutputDir=Join-Path $root 'dist'}
$OutputDir=[IO.Path]::GetFullPath($OutputDir)
if(!$StageRoot){$StageRoot=Join-Path ([IO.Path]::GetTempPath()) ('WITStereoView_0171_'+[guid]::NewGuid().ToString('N'))}
$StageRoot=[IO.Path]::GetFullPath($StageRoot)
if($StageRoot -match '[^\x00-\x7F]'){
    throw 'Use an ASCII -StageRoot (for example C:\build\wit0171_01); MinGW may fail on Chinese build paths.'
}
if(Test-Path -LiteralPath $StageRoot){
    if(@(Get-ChildItem -LiteralPath $StageRoot -Force).Count -gt 0){throw 'StageRoot must be a new or empty directory.'}
}
New-Item -ItemType Directory -Path $StageRoot -Force | Out-Null
foreach($name in @('src','tests','assets')){
    Copy-Item -LiteralPath (Join-Path $root $name) -Destination $StageRoot -Recurse -Force
}
foreach($name in @('CMakeLists.txt','resources.qrc','app.rc')){
    Copy-Item -LiteralPath (Join-Path $root $name) -Destination $StageRoot
}
$build=Join-Path $StageRoot 'build'
& $cmakeExe -S $StageRoot -B $build -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninjaExe" '-DCMAKE_BUILD_TYPE=Release' "-DCMAKE_PREFIX_PATH=$QtDir" "-DCMAKE_CXX_COMPILER=$(Join-Path $CompilerDir 'g++.exe')"
if($LASTEXITCODE -ne 0){throw 'CMake configure failed'}
$targets=@('WITStereoView')
if($RunTests){$targets+=@('protocol_tests','streamaudit_tests','kalibr_capture_tests','jpeg_integrity_tests')}
& $cmakeExe --build $build --target @targets --parallel 6
if($LASTEXITCODE -ne 0){throw 'C++ build failed'}
if($RunTests){
    $savedPlatform=$env:QT_QPA_PLATFORM
    $env:QT_QPA_PLATFORM='offscreen'
    try {
        $ctest=Join-Path (Split-Path $cmakeExe -Parent) 'ctest.exe'
        & $ctest --test-dir $build --output-on-failure -R '^(mixed_stream_and_camera_headers|stream_counts_and_cycle_correspondence|kalibr_measurement_timestamps_and_dataset_integrity|strict_jpeg_and_reopen_integrity)$'
        if($LASTEXITCODE -ne 0){throw 'Regression checks failed'}
    } finally {$env:QT_QPA_PLATFORM=$savedPlatform}
}
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
if($RuntimeTemplate){
    $template=[IO.Path]::GetFullPath($RuntimeTemplate)
    if($template -eq $OutputDir){throw 'RuntimeTemplate and OutputDir must be different'}
    if(!(Test-Path -LiteralPath (Join-Path $template 'release.json'))){throw 'Use the unpacked 0.17.1 portable runtime as RuntimeTemplate'}
    foreach($name in @('algorithms','calibration_0162','depth_01611','gd32_0168','isp','developer','licenses','config')){
        $item=Join-Path $template $name
        if(Test-Path -LiteralPath $item){Copy-Item -LiteralPath $item -Destination $OutputDir -Recurse -Force}
    }
}
if($BuildWorkers){
    $jobs=@(
        @($Gd32Python,'build_gd32_worker.py'),
        @($HandPython,'build_hand_worker.py'),
        @($YoloPython,'build_yolo_worker.py'),
        @($CalibrationPython,'build_calibration_worker.py'),
        @($DepthPython,'build_depth_worker.py')
    )
    foreach($job in $jobs){
        if(!$job[0]){throw "Missing interpreter for $($job[1]); see docs/BUILD.md"}
        & $job[0] (Join-Path $root ('tools\'+$job[1]))
        if($LASTEXITCODE -ne 0){throw "Worker build failed: $($job[1])"}
    }
    $workerOutput=Join-Path $root 'dist'
    if([IO.Path]::GetFullPath($workerOutput) -ne $OutputDir){
        foreach($name in @('algorithms','calibration_0162','depth_01611','gd32_0168')){
            Copy-Item -LiteralPath (Join-Path $workerOutput $name) -Destination $OutputDir -Recurse -Force
        }
    }
}
Copy-Item -LiteralPath (Join-Path $build 'WITStereoView.exe') -Destination (Join-Path $OutputDir 'WITStereoView.exe') -Force
& (Join-Path $QtDir 'bin\windeployqt.exe') --release --compiler-runtime --no-translations --no-opengl-sw --dir $OutputDir (Join-Path $OutputDir 'WITStereoView.exe')
if($LASTEXITCODE -ne 0){throw 'Qt deployment failed'}
Copy-Item -LiteralPath (Join-Path $root 'assets\developer') -Destination $OutputDir -Recurse -Force
Copy-Item -LiteralPath (Join-Path $root 'launchers') -Destination (Join-Path $OutputDir '_launchers') -Recurse -Force
Get-ChildItem -LiteralPath (Join-Path $root 'launchers') -Filter '*.cmd' -File | ForEach-Object {Copy-Item -LiteralPath $_.FullName -Destination $OutputDir -Force}
$depth=Join-Path $OutputDir 'depth_01611'
if(Test-Path -LiteralPath $depth){
    foreach($name in @('default_stereo.yaml','report.json')){
        Copy-Item -LiteralPath (Join-Path $root "assets\calibration\$name") -Destination $depth -Force
    }
}
if($IspTool){
    New-Item -ItemType Directory -Path (Join-Path $OutputDir 'isp') -Force | Out-Null
    Copy-Item -LiteralPath $IspTool -Destination (Join-Path $OutputDir 'isp\OkSemiWriteTool.exe') -Force
}
# Keep original license texts in newly deployed builds as well.
$licenseDir=Join-Path $OutputDir 'licenses'
New-Item -ItemType Directory -Path $licenseDir -Force | Out-Null
$qtRoot=Split-Path (Split-Path $QtDir -Parent) -Parent
$qtLicense=Join-Path $qtRoot 'LICENSE'
if(Test-Path -LiteralPath $qtLicense){Copy-Item -LiteralPath $qtLicense -Destination (Join-Path $licenseDir 'Qt-LICENSE.txt') -Force}
foreach($location in @((Join-Path $QtDir 'share\licenses'),(Join-Path (Split-Path $CompilerDir -Parent) 'licenses'))){
    if(Test-Path -LiteralPath $location){Copy-Item -LiteralPath $location -Destination (Join-Path $licenseDir (Split-Path (Split-Path $location -Parent) -Leaf)) -Recurse -Force}
}
Copy-Item -LiteralPath (Join-Path $root 'THIRD_PARTY_NOTICES.md') -Destination $OutputDir -Force
$exeHash=(Get-FileHash -LiteralPath (Join-Path $OutputDir 'WITStereoView.exe') -Algorithm SHA256).Hash.ToLowerInvariant()
$buildMetadata=@{version='0.17.1+TimestampCompare';artifact='local-rebuild';executable_sha256=$exeHash;built_utc=[DateTime]::UtcNow.ToString('o');source_stage=$StageRoot}
$buildMetadata | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $OutputDir 'local-build.json') -Encoding UTF8
Write-Host "Built: $(Join-Path $OutputDir 'WITStereoView.exe')"
Write-Host "Stage: $StageRoot"
