param([Parameter(Mandatory)][string]$ServerIso,[Parameter(Mandatory)][string]$ClientIso,[string]$LabRoot='',[string]$Prefix='FaceLogin3Lab')
$ErrorActionPreference='Stop'
if(-not(Get-Command New-VM -ErrorAction SilentlyContinue)){throw 'Hyper-V PowerShell module is required'}
foreach($iso in @($ServerIso,$ClientIso)){if(-not(Test-Path -LiteralPath $iso -PathType Leaf)){throw "ISO not found: $iso"}}
if($Prefix -notmatch '^[A-Za-z0-9-]{1,32}$'){throw 'Invalid lab prefix'}
if(-not $LabRoot){$LabRoot=Join-Path (Get-Location) 'out/ad-lab'}
if(Test-Path -LiteralPath $LabRoot){throw 'Lab destination already exists'}
if(Get-VMSwitch -Name $Prefix -ErrorAction SilentlyContinue){throw 'Virtual switch already exists'}
New-Item -ItemType Directory -Path $LabRoot | Out-Null
New-VMSwitch -Name $Prefix -SwitchType Private | Out-Null
foreach($machine in @(@{name='DC';iso=$ServerIso;memory=4GB;disk=60GB},@{name='Client';iso=$ClientIso;memory=4GB;disk=64GB})){
    $name=$Prefix+'-'+$machine.name
    New-VM -Name $name -Generation 2 -MemoryStartupBytes $machine.memory -NewVHDPath (Join-Path $LabRoot ($name+'.vhdx')) -NewVHDSizeBytes $machine.disk -SwitchName $Prefix | Out-Null
    Set-VMProcessor -VMName $name -Count 2
    Add-VMDvdDrive -VMName $name -Path ([IO.Path]::GetFullPath($machine.iso))
    $dvd=Get-VMDvdDrive -VMName $name
    Set-VMFirmware -VMName $name -FirstBootDevice $dvd
}
Write-Output 'Isolated VMs created, powered off. Install licensed guest OSes, configure AD DS/DNS, then follow docs/testing/guide.md. No production network or credentials are used.'
