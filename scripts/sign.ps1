param([Parameter(Mandatory)][string]$Path,[Parameter(Mandatory)][ValidatePattern('^[A-Fa-f0-9]{40}$')][string]$CertificateThumbprint)
$ErrorActionPreference='Stop'
$existing=Get-AuthenticodeSignature -LiteralPath $Path
if($existing.Status -eq 'Valid'){return}
if($existing.Status -ne 'NotSigned'){throw "Refusing to replace an invalid signature: $Path"}
$sdkRoot=Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin'
$tool=Get-ChildItem -LiteralPath $sdkRoot -Directory | Where-Object Name -match '^10\.' | Sort-Object Name -Descending | ForEach-Object {Join-Path $_.FullName 'x64/signtool.exe'} | Where-Object {Test-Path -LiteralPath $_} | Select-Object -First 1
if(-not $tool){throw 'Windows SDK signtool missing'}
& $tool sign /sha1 $CertificateThumbprint /fd SHA256 /tr 'http://timestamp.digicert.com' /td SHA256 $Path
if($LASTEXITCODE -ne 0){throw 'Signing failed'}
if((Get-AuthenticodeSignature -LiteralPath $Path).Status -ne 'Valid'){throw 'Signature verification failed'}
