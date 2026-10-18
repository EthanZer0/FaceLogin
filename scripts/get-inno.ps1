$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$setup=Join-Path $projectRoot '.deps/innosetup-6.5.4.exe'
if(-not(Test-Path -LiteralPath $setup)){Invoke-WebRequest 'https://github.com/jrsoftware/issrc/releases/download/is-6_5_4/innosetup-6.5.4.exe' -OutFile $setup}
if((Get-FileHash -LiteralPath $setup).Hash -ne 'FA73BF47A4DA250D185D07561C2BFDA387E5E20DB77E4570004CF6A133CC10B1'){throw 'Inno Setup hash mismatch'}
$compilerRoot=Join-Path $projectRoot '.deps/inno'
$process=Start-Process -FilePath $setup -ArgumentList @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/CURRENTUSER',('/DIR="'+$compilerRoot+'"')) -WindowStyle Hidden -Wait -PassThru
if($process.ExitCode -ne 0){throw 'Inno Setup installation failed'}
