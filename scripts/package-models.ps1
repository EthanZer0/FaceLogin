param([Parameter(Mandatory)][string]$Root,[Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference='Stop'
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$records=foreach ($id in @('buffalo_l','antelopev2')) {
    $source=Join-Path $Root $id
    $manifest=Get-Content -LiteralPath (Join-Path $source 'manifest.json') -Raw | ConvertFrom-Json
    if ($manifest.id -ne $id) { throw "Wrong manifest for $id" }
    $names=@('manifest.json') + @($manifest.files.PSObject.Properties.Value.name)
    $name="$id-facelogin-model.zip"
    $destination=Join-Path $OutputDirectory $name
    $staging=Join-Path $OutputDirectory (".$name."+ [Guid]::NewGuid().ToString('N'))
    try {
        $archive=[IO.Compression.ZipFile]::Open($staging,[IO.Compression.ZipArchiveMode]::Create)
        try {
            foreach ($file in ($names | Sort-Object -CaseSensitive)) {
                $entry=$archive.CreateEntry($file,[IO.Compression.CompressionLevel]::Optimal)
                $entry.LastWriteTime=[DateTimeOffset]::new(2025,1,1,0,0,0,[TimeSpan]::Zero)
                $inputFile=[IO.File]::OpenRead((Join-Path $source $file))
                try {
                    $outputFile=$entry.Open()
                    try { $inputFile.CopyTo($outputFile) } finally { $outputFile.Dispose() }
                } finally { $inputFile.Dispose() }
            }
        } finally { $archive.Dispose() }
        Move-Item -LiteralPath $staging -Destination $destination -Force
    } finally {
        if (Test-Path -LiteralPath $staging) { Remove-Item -LiteralPath $staging -Force }
    }
    [ordered]@{
        id=$id
        filename=$name
        bytes=(Get-Item -LiteralPath $destination).Length
        sha256=(Get-FileHash -LiteralPath $destination).Hash.ToLowerInvariant()
    }
}
[IO.File]::WriteAllText((Join-Path $OutputDirectory 'index.json'),
    ($records | ConvertTo-Json -Depth 4), [Text.UTF8Encoding]::new($false))
