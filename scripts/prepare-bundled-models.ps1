param([switch]$AcceptModelTerms)
$ErrorActionPreference='Stop'
if(-not $AcceptModelTerms){throw 'Bundling InsightFace weights requires -AcceptModelTerms. Read models/MODEL_TERMS.txt.'}
$projectRoot=Split-Path -Parent $PSScriptRoot
$catalog=Get-Content (Join-Path $projectRoot 'models/catalog.json') -Raw|ConvertFrom-Json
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
    if($manifest.license -ne 'InsightFace pretrained weights: non-commercial research only' -or $manifest.id -ne $id -or $manifest.source -ne $entry.url -or @($manifest.files.PSObject.Properties).Count -ne 3 -or $manifest.threshold -ne 0.5 -or $manifest.margin -ne 0.08){throw "Invalid bundled manifest: $id"}
    $modelFiles=@()
    foreach($role in @('detector','recognizer','landmark')){
        $pin=$entry.files.$role;$item=$manifest.files.$role
        $file=Join-Path $directory $pin.name
        if($item.name -ne $pin.name -or $item.sha256 -ne $pin.sha256 -or (Get-FileHash -LiteralPath $file).Hash.ToLowerInvariant() -ne $pin.sha256){throw "Pinned model mismatch: $id/$role"}
        $size=(Get-Item -LiteralPath $file).Length;$total+=$size
        if(-not $sources.ContainsKey($pin.sha256)){$sources[$pin.sha256]=$file;$unique+=$size}
        $source=$sources[$pin.sha256]
        $lines+='Source: "'+$source+'"; DestDir: "{app}\bundled-models\'+$id+'"; DestName: "'+$pin.name+'"; Flags: ignoreversion'
        $modelFiles+=[ordered]@{role=$role;name=$pin.name;sha256=$pin.sha256;bytes=$size}
    }
    $lines+='Source: "'+$manifestPath+'"; DestDir: "{app}\bundled-models\'+$id+'"; Flags: ignoreversion'
    $records+=[ordered]@{id=$id;source=$entry.url;archive_sha256=$entry.sha256;license=$manifest.license;files=$modelFiles}
}
$lines|Set-Content (Join-Path $cache 'bundled-files.iss') -Encoding utf8BOM
$dist=Join-Path $projectRoot 'dist';New-Item -ItemType Directory -Path $dist -Force|Out-Null
[ordered]@{default='buffalo_l';installed_model_bytes=$total;unique_model_bytes=$unique;models=$records}|ConvertTo-Json -Depth 8|Set-Content (Join-Path $dist 'models.json') -Encoding utf8
Write-Host "Prepared two bundled models: $total bytes installed, $unique unique bytes."
