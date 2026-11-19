param([Parameter(Mandatory)][string]$PackDirectory,[switch]$KeepLegacy)
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$catalog=Get-Content (Join-Path $projectRoot 'models/catalog.json') -Raw|ConvertFrom-Json
$live=$catalog.liveness
if(-not $live -or -not $live.name -or -not $live.url -or -not $live.sha256){throw 'Catalog is missing the pinned InsightFace liveness model'}
$expected=$live.sha256.ToLowerInvariant()
$model=Join-Path $projectRoot '.deps/addons/liveness.onnx'
New-Item -ItemType Directory -Path (Split-Path -Parent $model) -Force|Out-Null
if(-not(Test-Path -LiteralPath $model) -or (Get-FileHash -LiteralPath $model -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected){Invoke-WebRequest $live.url -OutFile $model}
if((Get-FileHash -LiteralPath $model -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected){throw 'Liveness hash mismatch'}
$manifestPath=Join-Path $PackDirectory 'manifest.json'
$manifest=Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
$name=$live.name
Copy-Item -LiteralPath $model -Destination (Join-Path $PackDirectory $name) -Force
$manifest.files | Add-Member -Force -NotePropertyName liveness -NotePropertyValue @{name=$name;sha256=$expected;source=$live.url;license=$live.license}
$manifest | Add-Member -Force -NotePropertyName liveness -NotePropertyValue @{adapter=$live.adapter;threshold=$live.threshold;calibration='UNVALIDATED: evaluate RGB photo/screen/video replay before release'}
if(-not $KeepLegacy){
    $legacy=$manifest.files.antispoof
    if($legacy){
        $legacyPath=Join-Path $PackDirectory $legacy.name
        if(Test-Path -LiteralPath $legacyPath){Remove-Item -LiteralPath $legacyPath -Force}
        if($manifest.files.PSObject.Properties['antispoof']){$manifest.files.PSObject.Properties.Remove('antispoof')}
    }
    if($manifest.PSObject.Properties['antispoof']){$manifest.PSObject.Properties.Remove('antispoof')}
}
[IO.File]::WriteAllText($manifestPath, ($manifest | ConvertTo-Json -Depth 12), (New-Object System.Text.UTF8Encoding -ArgumentList $false))
