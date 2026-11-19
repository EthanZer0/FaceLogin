param([switch]$AcceptModelTerms)
$ErrorActionPreference='Stop'
if(-not $AcceptModelTerms){throw 'Bundling InsightFace weights requires -AcceptModelTerms. Read models/MODEL_TERMS.txt.'}
$projectRoot=Split-Path -Parent $PSScriptRoot
$catalog=Get-Content (Join-Path $projectRoot 'models/catalog.json') -Raw|ConvertFrom-Json
$live=$catalog.liveness
if(-not $live -or -not $live.name -or -not $live.url -or -not $live.sha256){throw 'Catalog is missing the pinned InsightFace liveness model'}
$cache=Join-Path $projectRoot '.deps/bundled-models'
New-Item -ItemType Directory -Path $cache -Force|Out-Null
$records=@();$sources=@{};$lines=@('; Generated from pinned models/catalog.json. Do not edit.');$total=0L;$unique=0L
foreach($id in @('buffalo_l','antelopev2')){
    $entry=$catalog.$id;$directory=Join-Path $cache $id
    if(-not(Test-Path -LiteralPath $directory)){
        & (Join-Path $PSScriptRoot 'prepare-model.ps1') -Model $id -Destination $directory -AcceptModelTerms | Write-Host
    }
    $manifestPath=Join-Path $directory 'manifest.json'
    $manifest=Get-Content -LiteralPath $manifestPath -Raw|ConvertFrom-Json
    $needLive = -not $manifest.files.liveness -or $manifest.files.liveness.name -ne $live.name -or $manifest.files.liveness.sha256 -ne $live.sha256 -or $manifest.liveness.threshold -ne $live.threshold -or $manifest.liveness.adapter -ne $live.adapter -or -not (Test-Path -LiteralPath (Join-Path $directory $live.name))
    if($needLive){
        & (Join-Path $PSScriptRoot 'add-liveness.ps1') -PackDirectory $directory | Write-Host
        $manifest=Get-Content -LiteralPath $manifestPath -Raw|ConvertFrom-Json
    }
    if($manifest.license -ne 'InsightFace pretrained weights: non-commercial research only' -or $manifest.id -ne $id -or $manifest.source -ne $entry.url -or @($manifest.files.PSObject.Properties).Count -ne 4 -or $manifest.threshold -ne 0.5 -or $manifest.margin -ne 0.08){throw "Invalid bundled manifest: $id"}
    $modelFiles=@()
    foreach($role in @('detector','recognizer','landmark','liveness')){
        if($role -eq 'liveness'){$pin=$live;$item=$manifest.files.liveness}
        else{$pin=$entry.files.$role;$item=$manifest.files.$role}
        $file=Join-Path $directory $pin.name
        if($item.name -ne $pin.name -or $item.sha256 -ne $pin.sha256 -or (Get-FileHash -LiteralPath $file).Hash.ToLowerInvariant() -ne $pin.sha256){throw "Pinned model mismatch: $id/$role"}
        $size=(Get-Item -LiteralPath $file).Length;$total+=$size
        if(-not $sources.ContainsKey($pin.sha256)){$sources[$pin.sha256]=$file;$unique+=$size}
        $source=$sources[$pin.sha256]
        $license=if($role -eq 'liveness'){$live.license}else{$manifest.license}
        $lines+='Source: "'+$source+'"; DestDir: "{app}\bundled-models\'+$id+'"; DestName: "'+$pin.name+'"; Flags: ignoreversion'
        $modelFiles+=[ordered]@{role=$role;name=$pin.name;sha256=$pin.sha256;bytes=$size;license=$license}
    }
    $lines+='Source: "'+$manifestPath+'"; DestDir: "{app}\bundled-models\'+$id+'"; Flags: ignoreversion'
    $records+=[ordered]@{id=$id;source=$entry.url;archive_sha256=$entry.sha256;license=$manifest.license;files=$modelFiles}
}
[IO.File]::WriteAllText((Join-Path $cache 'bundled-files.iss'), (($lines -join "`r`n") + "`r`n"), (New-Object System.Text.UTF8Encoding -ArgumentList $true))
$dist=Join-Path $projectRoot 'dist';New-Item -ItemType Directory -Path $dist -Force|Out-Null
[IO.File]::WriteAllText((Join-Path $dist 'models.json'), ([ordered]@{default='buffalo_l';installed_model_bytes=$total;unique_model_bytes=$unique;models=$records}|ConvertTo-Json -Depth 8), (New-Object System.Text.UTF8Encoding -ArgumentList $false))
Write-Host "Prepared two bundled models: $total bytes installed, $unique unique bytes."
