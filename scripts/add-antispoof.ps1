param([Parameter(Mandatory)][string]$PackDirectory)
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$source='https://github.com/facenox/face-antispoof-onnx/releases/download/v1.0.0/best_model_quantized.onnx'
$expected='fde20585635cae62ed1d41796f76b6f8bc4b92cd91ec1cf0f1bc6485d2d587a9'
$model=Join-Path $projectRoot '.deps/antispoof.onnx'
if(-not(Test-Path -LiteralPath $model)){Invoke-WebRequest $source -OutFile $model}
if((Get-FileHash -LiteralPath $model).Hash -ne $expected){throw 'Anti-spoof hash mismatch'}
$manifestPath=Join-Path $PackDirectory 'manifest.json'
$manifest=Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
$name='facenox-128-quantized.onnx'
Copy-Item -LiteralPath $model -Destination (Join-Path $PackDirectory $name)
$manifest.files | Add-Member -Force -NotePropertyName antispoof -NotePropertyValue @{name=$name;sha256=$expected;source=$source;license='Apache-2.0; upstream weight/dataset review remains required'}
$manifest | Add-Member -Force -NotePropertyName antispoof -NotePropertyValue @{adapter='facenox-bgr128-logits-v1';cropScale=1.5;threshold=0.0;calibration='UNVALIDATED: evaluate photo and replay attacks before release'}
$manifest | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $manifestPath -Encoding utf8
