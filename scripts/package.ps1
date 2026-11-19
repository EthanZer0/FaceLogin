param([switch]$Release,[string]$Compiler='',[string]$CertificateThumbprint='',[switch]$AcceptModelTerms)
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$bin=Join-Path $projectRoot 'out/build/bin/Release'
$dist=Join-Path $projectRoot 'dist'
New-Item -ItemType Directory -Force -Path $dist | Out-Null
$webSource=Join-Path $projectRoot 'web/dist'
$webTarget=Join-Path $bin 'web'
if(-not(Test-Path -LiteralPath (Join-Path $webSource 'index.html'))){throw 'Frontend build missing: run npm run build in web before packaging'}
if(Test-Path -LiteralPath $webTarget){Remove-Item -LiteralPath $webTarget -Recurse -Force}
Copy-Item -LiteralPath $webSource -Destination $webTarget -Recurse
& (Join-Path $PSScriptRoot 'prepare-bundled-models.ps1') -AcceptModelTerms:$AcceptModelTerms
& (Join-Path $bin 'FaceLoginDeploy.exe') verify-bundled-models (Join-Path $projectRoot '.deps/bundled-models')
if($LASTEXITCODE -ne 0){throw 'Bundled model verification failed'}
if ($Release) {
    $acceptance=Get-Content (Join-Path $projectRoot 'validation/acceptance.json') -Raw | ConvertFrom-Json
    if (@($acceptance.PSObject.Properties | Where-Object { $_.Value -ne 'passed' }).Count) { throw 'Release blocked: acceptance matrix is incomplete' }
    if($CertificateThumbprint -notmatch '^[a-fA-F0-9]{40}$'){throw 'A trusted signing certificate thumbprint is required'}
    foreach($name in @('FaceLoginBroker.exe','FaceLoginCapture.exe','FaceLoginVision.exe','FaceLoginDeploy.exe','FaceLoginConsole.exe','FaceLoginCredentialProvider.dll')){
        & (Join-Path $PSScriptRoot 'sign.ps1') -Path (Join-Path $bin $name) -CertificateThumbprint $CertificateThumbprint
    }
    foreach ($binary in Get-ChildItem -LiteralPath $bin -File | Where-Object { $_.Extension -in @('.exe','.dll') -and $_.Name -ne 'fl_tests.exe' }) {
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
Get-ChildItem -LiteralPath $bin -File | Where-Object { $_.Extension -in @('.exe','.dll') } | ForEach-Object { [ordered]@{name=$_.Name;sha256=(Get-FileHash -LiteralPath $_.FullName).Hash;signature=(Get-AuthenticodeSignature -LiteralPath $_.FullName).Status.ToString()} } | ConvertTo-Json | Set-Content (Join-Path $dist 'binaries.json') -Encoding utf8
Copy-Item -LiteralPath (Join-Path $projectRoot 'dependencies.lock.json'),(Join-Path $projectRoot 'web/package-lock.json'),(Join-Path $projectRoot 'models/catalog.json'),(Join-Path $dist 'models.json') -Destination $notices
if(-not $Compiler){$Compiler=Join-Path $projectRoot '.deps/inno/ISCC.exe'}
if(-not(Test-Path -LiteralPath $Compiler)){throw 'Inno Setup compiler missing. Run scripts/get-inno.ps1.'}
if($Release){
    $sdkRoot=Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin'
    $signTool=Get-ChildItem -LiteralPath $sdkRoot -Directory | Where-Object Name -match '^10\.' | Sort-Object Name -Descending | ForEach-Object {Join-Path $_.FullName 'x64/signtool.exe'} | Where-Object {Test-Path -LiteralPath $_} | Select-Object -First 1
    if(-not $signTool){throw 'signtool missing'}
    $signCommand='"'+$signTool+'" sign /sha1 '+$CertificateThumbprint+' /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 $f'
    & $Compiler '/DSigningEnabled=1' ('/SFaceLoginSign='+$signCommand) (Join-Path $projectRoot 'installer/FaceLogin.iss')
}else{& $Compiler (Join-Path $projectRoot 'installer/FaceLogin.iss')}
if($LASTEXITCODE -ne 0){throw 'Installer compilation failed'}
if($Release){if((Get-AuthenticodeSignature -LiteralPath (Join-Path $dist 'FaceLogin3Setup.exe')).Status -ne 'Valid'){throw 'Final installer signature invalid'}}
