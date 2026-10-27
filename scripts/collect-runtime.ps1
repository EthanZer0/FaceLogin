param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference='Stop'
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vsPath=& $vswhere -latest -products '*' -property installationPath
$version=Get-Content (Join-Path $vsPath 'VC/Auxiliary/Build/Microsoft.VCRedistVersion.default.txt') -Raw
$runtimeRoot=Join-Path $vsPath ("VC/Redist/MSVC/"+$version.Trim()+"/x64/Microsoft.VC143.CRT")
if(-not(Test-Path -LiteralPath $runtimeRoot)){throw 'MSVC redistributable files missing'}
Get-ChildItem -LiteralPath $runtimeRoot -Filter '*.dll' | ForEach-Object {
    $destination=Join-Path $OutputDirectory $_.Name
    if((Test-Path -LiteralPath $destination) -and (Get-FileHash -LiteralPath $_.FullName).Hash -eq (Get-FileHash -LiteralPath $destination).Hash){return}
    Copy-Item -LiteralPath $_.FullName -Destination $OutputDirectory
}
