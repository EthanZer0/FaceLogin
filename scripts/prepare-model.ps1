param([ValidateSet('buffalo_l','antelopev2')][string]$Model='buffalo_l',[string]$Archive='', [string]$Destination='', [switch]$AcceptModelTerms)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
if (-not $AcceptModelTerms) { throw 'InsightFace pretrained weights are non-commercial research only. Read THIRD_PARTY.md and pass -AcceptModelTerms when applicable.' }
$projectRoot=Split-Path -Parent $PSScriptRoot
$catalog=Get-Content (Join-Path $projectRoot 'models/catalog.json') -Raw | ConvertFrom-Json
$entry=$catalog.$Model
if (-not $Destination) { $Destination=Join-Path $projectRoot "dist/models/$Model" }
if (Test-Path -LiteralPath $Destination) { throw 'Destination must not exist; existing model packs are never overwritten.' }
if (-not $Archive) {
    $Archive=Join-Path $projectRoot ".deps/$Model.zip"
    if (-not (Test-Path -LiteralPath $Archive) -or (Get-FileHash -LiteralPath $Archive).Hash -ne $entry.sha256) {
        & curl.exe --fail --location --retry 3 --retry-delay 2 --continue-at - --output $Archive $entry.url
        if ($LASTEXITCODE -ne 0) { throw 'Model download failed; rerun to resume.' }
    }
}
if ((Get-FileHash -LiteralPath $Archive -Algorithm SHA256).Hash -ne $entry.sha256) { throw 'Model archive hash mismatch' }
New-Item -ItemType Directory -Path $Destination -Force | Out-Null
$zip=[IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $Archive))
try {
    $files=[ordered]@{}
    foreach ($role in @('detector','recognizer','landmark')) {
        $filename=$entry.$role
        $matches=@($zip.Entries | Where-Object { $_.Name -eq $filename })
        if ($matches.Count -ne 1) { throw "Expected exactly one $filename" }
        $target=Join-Path $Destination $filename
        [IO.Compression.ZipFileExtensions]::ExtractToFile($matches[0],$target,$false)
        $files[$role]=@{name=$filename;sha256=(Get-FileHash -LiteralPath $target).Hash.ToLowerInvariant()}
    }
    $live=$catalog.liveness
    if (-not $live -or -not $live.name -or -not $live.url -or -not $live.sha256) { throw 'Catalog is missing the pinned InsightFace liveness model' }
    $liveCache=Join-Path $projectRoot '.deps/addons/liveness.onnx'
    New-Item -ItemType Directory -Path (Split-Path -Parent $liveCache) -Force|Out-Null
    if (-not (Test-Path -LiteralPath $liveCache) -or (Get-FileHash -LiteralPath $liveCache -Algorithm SHA256).Hash.ToLowerInvariant() -ne $live.sha256) {
        & curl.exe --fail --location --retry 3 --retry-delay 2 --output $liveCache $live.url
        if ($LASTEXITCODE -ne 0) { throw 'Liveness download failed' }
    }
    if ((Get-FileHash -LiteralPath $liveCache -Algorithm SHA256).Hash.ToLowerInvariant() -ne $live.sha256) { throw 'Liveness hash mismatch' }
    Copy-Item -LiteralPath $liveCache -Destination (Join-Path $Destination $live.name)
    $files['liveness']=@{name=$live.name;sha256=$live.sha256;source=$live.url;license=$live.license}
    $manifest=[ordered]@{schema=1;id=$Model;source=$entry.url;license='InsightFace pretrained weights: non-commercial research only';embeddingDimension=512;preprocessing='arcface-rgb-127.5-v1';alignment='arcface-five-point-v1';threshold=0.5;margin=0.08;calibration='UNVALIDATED: development defaults; release requires held-out evaluation';files=$files;liveness=@{adapter=$live.adapter;threshold=$live.threshold;calibration='UNVALIDATED: evaluate RGB photo/screen/video replay before release'}}
    [IO.File]::WriteAllText((Join-Path $Destination 'manifest.json'), ($manifest | ConvertTo-Json -Depth 12), (New-Object System.Text.UTF8Encoding -ArgumentList $false))
    Copy-Item -LiteralPath (Join-Path $projectRoot 'THIRD_PARTY.md') -Destination $Destination
} finally { $zip.Dispose() }
Write-Output "Prepared $Destination. Import using FaceLoginDeploy import-model, then enable after testing."
