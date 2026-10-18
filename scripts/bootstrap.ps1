param([switch]$SkipWeb)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$dependencyRoot = Join-Path $projectRoot '.deps'
$packagesRoot = Join-Path $dependencyRoot 'packages'
New-Item -ItemType Directory -Force -Path $packagesRoot | Out-Null
$dependencyLock = Get-Content (Join-Path $projectRoot 'dependencies.lock.json') -Raw | ConvertFrom-Json
foreach ($dependency in $dependencyLock.PSObject.Properties) {
    $definition = $dependency.Value
    $archivePath = Join-Path $dependencyRoot $definition.archive
    if (-not (Test-Path -LiteralPath $archivePath)) { Invoke-WebRequest -Uri $definition.url -OutFile $archivePath }
    if ((Get-FileHash -LiteralPath $archivePath -Algorithm SHA256).Hash -ne $definition.sha256.Replace(' ','')) { throw "Hash mismatch: $($dependency.Name)" }
    $packagePath = Join-Path $packagesRoot $dependency.Name
    if (-not (Test-Path -LiteralPath $packagePath)) {
        $extractionPath = Join-Path $dependencyRoot ("extract-" + $dependency.Name)
        Expand-Archive -LiteralPath $archivePath -DestinationPath $extractionPath -Force
        $sourcePath = if ($definition.root) { Join-Path $extractionPath $definition.root } else { $extractionPath }
        New-Item -ItemType Directory -Path $packagePath -Force | Out-Null
        Get-ChildItem -LiteralPath $sourcePath -Force | Copy-Item -Destination $packagePath -Recurse
    }
}
if (-not $SkipWeb) {
    Push-Location (Join-Path $projectRoot 'web')
    try {
        & npm.cmd ci
        if ($LASTEXITCODE -ne 0) { throw 'npm ci failed' }
        & npm.cmd run build
        if ($LASTEXITCODE -ne 0) { throw 'web build failed' }
    } finally { Pop-Location }
}
