# Requires a local Playwright installation (or FACELOGIN_PLAYWRIGHT_PATH) and Microsoft Edge.
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
Add-Type -AssemblyName System.Drawing
$images=[ordered]@{}
foreach($shape in @(@('landscape',64,36),@('portrait',36,64))){
    $bitmap=[Drawing.Bitmap]::new([int]$shape[1],[int]$shape[2])
    $graphics=[Drawing.Graphics]::FromImage($bitmap)
    $memory=[IO.MemoryStream]::new()
    try {
        $graphics.Clear([Drawing.Color]::LightSeaGreen)
        $bitmap.Save($memory,[Drawing.Imaging.ImageFormat]::Jpeg)
        $images[$shape[0]]='data:image/jpeg;base64,'+[Convert]::ToBase64String($memory.ToArray())
    }finally{$memory.Dispose();$graphics.Dispose();$bitmap.Dispose()}
}
$fixture=Join-Path $projectRoot 'out/preview-csp-images.json'
$images|ConvertTo-Json|Set-Content -LiteralPath $fixture -Encoding utf8
& node (Join-Path $PSScriptRoot 'test-preview-csp.mjs') $fixture
if($LASTEXITCODE -ne 0){throw 'Preview CSP browser regression failed'}
