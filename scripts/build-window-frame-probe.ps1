param()
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vsPath = & $vswhere -latest -products '*' -property installationPath
$cmake = Join-Path $vsPath 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
Push-Location $projectRoot
try {
    & $cmake --preset windows
    if ($LASTEXITCODE -ne 0) { throw 'Configure failed' }
    & $cmake --build --preset release --target FaceLoginWindowFrameProbe --parallel 4
    if ($LASTEXITCODE -ne 0) { throw 'Probe build failed' }
    $output = Join-Path $projectRoot 'dist/window-frame-probe'
    New-Item -ItemType Directory -Force -Path $output | Out-Null
    if ((Get-Item -LiteralPath $output).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Probe output directory must not be a reparse point'
    }
    Copy-Item -LiteralPath (Join-Path $projectRoot 'out/build/bin/Release/FaceLoginWindowFrameProbe.exe') -Destination $output
    & (Join-Path $PSScriptRoot 'collect-runtime.ps1') -OutputDirectory $output
    Copy-Item -LiteralPath (Join-Path $projectRoot 'docs/console/WINDOW_FRAME_PROBE.md') -Destination $output
    $process = Start-Process -FilePath (Join-Path $output 'FaceLoginWindowFrameProbe.exe') -ArgumentList '--self-test' -WindowStyle Hidden -PassThru
    if (-not $process.WaitForExit(30000)) {
        Stop-Process -Id $process.Id
        throw 'Probe self-test timed out'
    }
    $report = Join-Path ([IO.Path]::GetTempPath()) "FaceLoginWindowFrameProbe/$($process.Id)/frame-probe.log"
    if (Test-Path -LiteralPath $report) {
        Copy-Item -LiteralPath $report -Destination (Join-Path $projectRoot 'out/window-frame-probe-self-test.log')
        Get-Content -LiteralPath $report
    }
    if ($process.ExitCode -ne 0) { throw "Probe self-test failed: $($process.ExitCode)" }
    Compress-Archive -Path (Join-Path $output '*') -DestinationPath (Join-Path $projectRoot 'dist/FaceLoginWindowFrameProbe.zip') -Force
    Write-Output "Probe delivery: $output"
} finally { Pop-Location }
