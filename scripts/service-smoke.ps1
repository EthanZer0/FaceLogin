param([string]$ReuseOwnedTestId='')
# Broker-only check. Does not register a Credential Provider or open video capture.
# Test files are retained as evidence; only the temporary service is removed.
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$programDataTarget=[IO.Path]::GetFullPath((Join-Path $env:ProgramData 'FaceLogin3'))
if(Test-Path -LiteralPath $programDataTarget){
    if($ReuseOwnedTestId -notmatch '^[a-f0-9]{32}$' -or (Get-Content -LiteralPath (Join-Path $programDataTarget 'smoke-owner.txt') -Raw).Trim() -ne $ReuseOwnedTestId){throw 'Existing FaceLogin3 data: smoke test refuses to touch it'}
}
if(Get-Service FaceLoginBroker3 -ErrorAction SilentlyContinue){throw 'Existing service: smoke test refuses to touch it'}
$testId=if($ReuseOwnedTestId){$ReuseOwnedTestId}else{[Guid]::NewGuid().ToString('N')}
$installTarget=[IO.Path]::GetFullPath((Join-Path $env:ProgramFiles ('FaceLogin3-Validation-'+$testId)))
if(-not $installTarget.StartsWith(([IO.Path]::GetFullPath($env:ProgramFiles)+[IO.Path]::DirectorySeparatorChar),[StringComparison]::OrdinalIgnoreCase)){throw 'Unsafe install target'}
if($programDataTarget -ne [IO.Path]::GetFullPath((Join-Path $env:ProgramData 'FaceLogin3'))){throw 'Unsafe data target'}
New-Item -ItemType Directory -Path $installTarget -Force | Out-Null
Copy-Item (Join-Path $projectRoot 'out/build/bin/Release/*') -Destination $installTarget -Recurse -Force
$deploy=Join-Path $installTarget 'FaceLoginDeploy.exe'
$report=[ordered]@{broker_install=$false;model_import=$false;diagnostics=$false;service_removed=$false}
try{
    & $deploy install
    if($LASTEXITCODE -ne 0){throw 'Service installation failed'}
    $report.broker_install=$true
    Set-Content -LiteralPath (Join-Path $programDataTarget 'smoke-owner.txt') -Value $testId
    if(-not(Test-Path -LiteralPath (Join-Path $programDataTarget 'models/buffalo_l/manifest.json'))){
        & $deploy import-model (Join-Path $projectRoot 'dist/models/buffalo_l')
        if($LASTEXITCODE -ne 0){throw 'Model import failed'}
    }
    $report.model_import=$true
    $response=& $deploy health
    if($LASTEXITCODE -ne 0){throw 'Health check failed'}
    $health=($response -join "`n") | ConvertFrom-Json
    if(-not $health.ok -or -not $health.data.modelReady -or $health.data.cameraError){throw ('Diagnostics failed: '+($response -join "`n"))}
    $report.diagnostics=$true
    if($health.data.workerPrivateStoreReadable -ne $false -or $health.data.workerModelReadable -ne $true -or $health.data.workerInferenceReady -ne $true){throw 'Worker filesystem/inference isolation verification failed'}
    $report.worker_private_store_denied=$true
    $report.worker_model_read=$true
    $report.worker_inference=$true
    $report.camera_count=@($health.data.cameras).Count
}finally{
    if(Get-Service FaceLoginBroker3 -ErrorAction SilentlyContinue){& $deploy uninstall;if($LASTEXITCODE -ne 0){throw 'Cleanup failed: preserve recovery files and stop manually'}}
    $report.service_removed=-not [bool](Get-Service FaceLoginBroker3 -ErrorAction SilentlyContinue)
    $report.retained_install=$installTarget
    $report.retained_data=$programDataTarget
    $report | ConvertTo-Json | Set-Content (Join-Path $projectRoot 'validation/service-smoke.json') -Encoding utf8
}
