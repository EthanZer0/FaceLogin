param([Parameter(Mandatory)][string]$PackDirectory)
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$catalog=Get-Content (Join-Path $projectRoot 'models/catalog.json') -Raw|ConvertFrom-Json
$anti=$catalog.antispoof
if(-not $anti -or -not $anti.name -or -not $anti.url -or -not $anti.sha256){throw 'Catalog is missing the pinned anti-spoof model'}
$expected=$anti.sha256.ToLowerInvariant()
$model=Join-Path $projectRoot '.deps/antispoof.onnx'
if(-not(Test-Path -LiteralPath $model) -or (Get-FileHash -LiteralPath $model -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected){Invoke-WebRequest $anti.url -OutFile $model}
if((Get-FileHash -LiteralPath $model -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected){throw 'Anti-spoof hash mismatch'}
$manifestPath=Join-Path $PackDirectory 'manifest.json'
$manifest=Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
$name=$anti.name
Copy-Item -LiteralPath $model -Destination (Join-Path $PackDirectory $name) -Force
$manifest.files | Add-Member -Force -NotePropertyName antispoof -NotePropertyValue @{name=$name;sha256=$expected;source=$anti.url;license=$anti.license}
$manifest | Add-Member -Force -NotePropertyName antispoof -NotePropertyValue @{adapter=$anti.adapter;cropScale=$anti.cropScale;threshold=$anti.threshold;calibration='UNVALIDATED: evaluate RGB photo/screen replay before release'}
[IO.File]::WriteAllText($manifestPath, ($manifest | ConvertTo-Json -Depth 12), (New-Object System.Text.UTF8Encoding -ArgumentList $false))
$facenox=Join-Path $projectRoot 'models/FACENOX-LICENSE.txt'
if(Test-Path -LiteralPath $facenox){Copy-Item -LiteralPath $facenox -Destination $PackDirectory -Force}
