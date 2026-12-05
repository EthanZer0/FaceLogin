param([switch]$Release,[string]$Compiler='',[string]$CertificateThumbprint='',[switch]$AcceptModelTerms,
      [switch]$LightOnly,[string]$ModelBaseUrl='',[string]$Version='3.0.0')
$ErrorActionPreference='Stop'
if ($Version -cnotmatch '\A[0-9]{1,5}(\.[0-9]{1,5}){2,3}\z' -or
    @($Version.Split('.') | Where-Object { [int]$_ -gt 65535 }).Count -gt 0) {
    throw 'Expected three or four numeric product version components between 0 and 65535'
}
$projectRoot=Split-Path -Parent $PSScriptRoot
$bin=Join-Path $projectRoot 'out/build/bin/Release'
$dist=Join-Path $projectRoot 'dist'
$nonPayloadBinaries=@('fl_tests.exe','fl_preview_bench.exe','FaceLoginWindowFrameProbe.exe')
New-Item -ItemType Directory -Force -Path $dist | Out-Null
$webSource=Join-Path $projectRoot 'web/dist'
$webTarget=Join-Path $bin 'web'
if(-not(Test-Path -LiteralPath (Join-Path $webSource 'index.html'))){throw 'Frontend build missing: run npm run build in web before packaging'}
if(Test-Path -LiteralPath $webTarget){
    $resolved=(Resolve-Path -LiteralPath $webTarget).Path
    $prefix=$projectRoot+[IO.Path]::DirectorySeparatorChar
    if(-not $resolved.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)){throw 'Web output is outside the workspace'}
    $directory=Get-Item -LiteralPath $webTarget
    if($directory.Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Unexpected web output redirect'}
    Remove-Item -LiteralPath $webTarget -Recurse -Force
}
Copy-Item -LiteralPath $webSource -Destination $webTarget -Recurse
if ($ModelBaseUrl -and $ModelBaseUrl -notmatch '^https://[a-zA-Z0-9][a-zA-Z0-9.-]*(?:/[a-zA-Z0-9._/-]+)?$') {
    throw 'Model base URL must be a fixed HTTPS release directory without a trailing slash'
}
$modelOutput=Join-Path $dist 'model-packs'
$metadataPath=Join-Path $projectRoot 'models/model-packs.lock.json'
if ($AcceptModelTerms) {
    & (Join-Path $PSScriptRoot 'prepare-bundled-models.ps1') -AcceptModelTerms
    & (Join-Path $bin 'FaceLoginDeploy.exe') verify-bundled-models (Join-Path $projectRoot '.deps/bundled-models')
    if($LASTEXITCODE -ne 0){throw 'Bundled model verification failed'}
    & (Join-Path $PSScriptRoot 'package-models.ps1') -Root (Join-Path $projectRoot '.deps/bundled-models') -OutputDirectory $modelOutput
    $metadataPath=Join-Path $modelOutput 'index.json'
}
$setupArgs=@("/DProductVersion=$Version")
if (Test-Path -LiteralPath $metadataPath) {
    $records=Get-Content -LiteralPath $metadataPath -Raw | ConvertFrom-Json
    foreach ($pair in @(@('buffalo_l','Buffalo'),@('antelopev2','Antelope'))) {
        $model=@($records | Where-Object id -eq $pair[0])
        if ($model.Count -ne 1 -or $model[0].sha256 -notmatch '^[a-f0-9]{64}$' -or $model[0].bytes -le 0) {
            throw "Invalid pack metadata for $($pair[0])"
        }
        $actual=Join-Path $modelOutput ($pair[0]+'-facelogin-model.zip')
        if ($AcceptModelTerms -and (-not (Test-Path -LiteralPath $actual) -or (Get-FileHash -LiteralPath $actual).Hash -ne $model[0].sha256)) {
            throw "Model archive hash mismatch for $($pair[0])"
        }
        $mib=[Math]::Ceiling($model[0].bytes / 1MB)
        $setupArgs+=@("/D$($pair[1])PackHash=$($model[0].sha256)","/D$($pair[1])PackSize=$mib")
    }
} else {
    throw 'Model pack pins are missing. Generate the independently distributed packs with -AcceptModelTerms first.'
}
if ($ModelBaseUrl) { $setupArgs+="/DModelBaseUrl=$ModelBaseUrl" }
if ($Release) {
    $acceptance=Get-Content (Join-Path $projectRoot 'validation/acceptance.json') -Raw | ConvertFrom-Json
    if (@($acceptance.PSObject.Properties | Where-Object { $_.Value -ne 'passed' }).Count) { throw 'Release blocked: acceptance matrix is incomplete' }
    if($CertificateThumbprint -notmatch '^[a-fA-F0-9]{40}$'){throw 'A trusted signing certificate thumbprint is required'}
    foreach($name in @('FaceLoginBroker.exe','FaceLoginCapture.exe','FaceLoginVision.exe','FaceLoginDeploy.exe','FaceLoginConsole.exe','FaceLoginCredentialProvider.dll')){
        & (Join-Path $PSScriptRoot 'sign.ps1') -Path (Join-Path $bin $name) -CertificateThumbprint $CertificateThumbprint
    }
    foreach ($binary in Get-ChildItem -LiteralPath $bin -File | Where-Object { $_.Extension -in @('.exe','.dll') -and $_.Name -notin $nonPayloadBinaries }) {
        if ((Get-AuthenticodeSignature -LiteralPath $binary.FullName).Status -ne 'Valid') { throw "Invalid/missing signature: $($binary.Name)" }
    }
}
$notices=Join-Path $dist 'notices'
New-Item -ItemType Directory -Force -Path $notices | Out-Null
$noticeSources=@{
    'opencv-LICENSE.txt'='out/build/_deps/opencv-src/LICENSE';
    'json-LICENSE.txt'='out/build/_deps/json-src/LICENSE.MIT';
    'onnx-LICENSE.txt'='.deps/packages/onnx/LICENSE';
    'onnx-NOTICES.txt'='.deps/packages/onnx/ThirdPartyNotices.txt';
    'webview-LICENSE.txt'='.deps/packages/webview/LICENSE.txt';
    'webview-NOTICE.txt'='.deps/packages/webview/NOTICE.txt'
    'vue-LICENSE.txt'='web/node_modules/vue/LICENSE'
    'InsightFace-MODEL-TERMS.txt'='models/MODEL_TERMS.txt';
    'InsightFace-LIVENESS-NOTICE.txt'='models/INSIGHTFACE-LIVENESS-NOTICE.txt'
}
foreach($name in $noticeSources.Keys){$source=Join-Path $projectRoot $noticeSources[$name];if(-not(Test-Path -LiteralPath $source)){throw "Missing notice: $source"};Copy-Item -LiteralPath $source -Destination (Join-Path $notices $name)}
$thirdPartyRoot=[IO.Path]::GetFullPath((Join-Path $projectRoot 'out/build/_deps/opencv-src/3rdparty'))
$thirdPartyPrefix=$thirdPartyRoot.TrimEnd([IO.Path]::DirectorySeparatorChar)+[IO.Path]::DirectorySeparatorChar
Get-ChildItem $thirdPartyRoot -Recurse -File | Where-Object { $_.Name -match '^(LICENSE|COPYING|NOTICE)' } | ForEach-Object {
    $relative=$_.FullName.Substring($thirdPartyPrefix.Length)
    $destination=Join-Path $notices ('opencv-thirdparty/'+$relative)
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destination) | Out-Null
    Copy-Item -LiteralPath $_.FullName -Destination $destination
}
Get-ChildItem -LiteralPath $bin -File | Where-Object { $_.Extension -in @('.exe','.dll') -and $_.Name -notin $nonPayloadBinaries } | ForEach-Object { [ordered]@{name=$_.Name;sha256=(Get-FileHash -LiteralPath $_.FullName).Hash;signature=(Get-AuthenticodeSignature -LiteralPath $_.FullName).Status.ToString()} } | ConvertTo-Json | Set-Content (Join-Path $dist 'binaries.json') -Encoding utf8
Copy-Item -LiteralPath $metadataPath -Destination (Join-Path $notices 'model-packs.json')
Copy-Item -LiteralPath (Join-Path $projectRoot 'dependencies.lock.json'),(Join-Path $projectRoot 'web/package-lock.json'),(Join-Path $projectRoot 'models/catalog.json') -Destination $notices
if (Test-Path -LiteralPath (Join-Path $dist 'models.json')) {
    Copy-Item -LiteralPath (Join-Path $dist 'models.json') -Destination $notices
}
if(-not $Compiler){$Compiler=Join-Path $projectRoot '.deps/inno/ISCC.exe'}
if(-not(Test-Path -LiteralPath $Compiler)){throw 'Inno Setup compiler missing. Run scripts/get-inno.ps1.'}
if($Release){
    $sdkRoot=Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin'
    $signTool=Get-ChildItem -LiteralPath $sdkRoot -Directory | Where-Object Name -match '^10\.' | Sort-Object Name -Descending | ForEach-Object {Join-Path $_.FullName 'x64/signtool.exe'} | Where-Object {Test-Path -LiteralPath $_} | Select-Object -First 1
    if(-not $signTool){throw 'signtool missing'}
    $signCommand='"'+$signTool+'" sign /sha1 '+$CertificateThumbprint+' /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 $f'
    $setupArgs+=@('/DSigningEnabled=1',('/SFaceLoginSign='+$signCommand))
}
$installerSource=Join-Path $projectRoot 'installer/FaceLogin.iss'
& $Compiler @setupArgs $installerSource
if($LASTEXITCODE -ne 0){throw 'Lightweight installer compilation failed'}
if($Release -and (Get-AuthenticodeSignature -LiteralPath (Join-Path $dist 'FaceLogin3Setup.exe')).Status -ne 'Valid'){
    throw 'Final installer signature invalid'
}
if ($AcceptModelTerms -and -not $LightOnly) {
    & $Compiler @setupArgs '/DWithBundledModels=1' $installerSource
    if($LASTEXITCODE -ne 0){throw 'Offline installer compilation failed'}
    if($Release -and (Get-AuthenticodeSignature -LiteralPath (Join-Path $dist 'FaceLogin3Setup-full.exe')).Status -ne 'Valid'){
        throw 'Offline installer signature invalid'
    }
}
