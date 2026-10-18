param([switch]$SkipBootstrap)
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
if (-not $SkipBootstrap) { & (Join-Path $PSScriptRoot 'bootstrap.ps1') }
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vsPath=& $vswhere -latest -products '*' -property installationPath
$cmake=Join-Path $vsPath 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
$ctest=Join-Path (Split-Path -Parent $cmake) 'ctest.exe'
Push-Location $projectRoot
try {
    & $cmake --preset windows
    if ($LASTEXITCODE -ne 0) { throw 'Configure failed' }
    & $cmake --build --preset release --parallel 4
    if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
    & (Join-Path $PSScriptRoot 'collect-runtime.ps1') -OutputDirectory (Join-Path $projectRoot 'out/build/bin/Release')
    & $ctest --preset release --output-junit (Join-Path $projectRoot 'out/native-tests.xml')
    if ($LASTEXITCODE -ne 0) { throw 'Tests failed' }
} finally { Pop-Location }
