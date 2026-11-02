param()
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vsPath=& $vswhere -latest -products '*' -property installationPath
$cmake=Join-Path $vsPath 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
Push-Location $projectRoot
try {
    & $cmake --build --preset release --target fl_preview_bench --parallel 4
    if($LASTEXITCODE -ne 0){throw 'Preview benchmark build failed'}
    foreach($mode in @('normal','one-core')) {
        $arguments=@('--tracking')
        if($mode -eq 'one-core'){$arguments+='--one-core'}
        $text=& ./out/build/bin/Release/fl_preview_bench.exe @arguments
        if($LASTEXITCODE -ne 0){throw "Synthetic tracker failed: $mode"}
        $result=$text | ConvertFrom-Json
        if($result.frames -ne 113 -or $result.trackedMeanErrorPixels -gt 1 -or
           $result.trackedMeanErrorPixels -ge $result.heldMeanErrorPixels){throw "Synthetic tracking regression: $mode"}
        if($mode -eq 'one-core' -and $result.availableProcessors -ne 1){throw 'Affinity control failed'}
        $text | Set-Content -LiteralPath "out/tracking-$mode-benchmark.json" -Encoding utf8
        $text
    }
} finally {Pop-Location}
