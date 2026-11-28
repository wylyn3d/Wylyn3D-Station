# R16.5.2 - immutable-base plus LAN add-on integrity verification.
# No Docker, network, SSH, flashing, or installation actions.
Set-StrictMode -Version 2.0
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $MyInvocation.MyCommand.Path
$originalVerifier=Join-Path $root 'VERIFIER-R16.ps1'
if(-not (Test-Path -LiteralPath $originalVerifier -PathType Leaf)){throw 'Ancien controle R16 absent'}
& $originalVerifier
$manifest=Join-Path $root 'R1652-SHA256SUMS.txt'
if(-not (Test-Path -LiteralPath $manifest -PathType Leaf)){throw 'Manifeste R16.5.2 absent'}
$lines=@(Get-Content -LiteralPath $manifest -Encoding UTF8)
$expected=@(
    'Wylyn3D-Setup-R1652.ps1',
    'W3-SSH-DIRECT-R1652.cmd',
    'W3-LAN-GUI-R1652.ps1',
    'W3-Bambuddy-LAN-R1652.ps1',
    'payload/bambuddy_lan_proxy.py',
    'payload/bambuddy_lan_onboarding.py',
    'VERIFIER-R1652.ps1',
    'LANCER-WYLYN3D-R1652.cmd'
)
if($lines.Count -ne $expected.Count){throw 'Nombre de fichiers R16.5.2 incorrect'}
for($i=0;$i -lt $expected.Count;$i++){
    $m=[regex]::Match($lines[$i],'^([0-9a-f]{64})  ([A-Za-z0-9_./-]+)$')
    if(-not $m.Success -or $m.Groups[2].Value -cne $expected[$i]){
        throw 'Manifeste R16.5.2 invalide ou hors ordre'
    }
    $p=Join-Path $root ($expected[$i].Replace('/','\'))
    if(-not (Test-Path -LiteralPath $p -PathType Leaf)){throw ('Fichier absent '+$expected[$i])}
    if((Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() -cne $m.Groups[1].Value){
        throw ('Fichier modifie : '+$expected[$i])
    }
}
foreach($name in @('Wylyn3D-Setup-R1652.ps1','W3-LAN-GUI-R1652.ps1','W3-Bambuddy-LAN-R1652.ps1')){
    $errors=$null;$tokens=$null
    $p=Join-Path $root $name
    [void][System.Management.Automation.Language.Parser]::ParseFile($p,[ref]$tokens,[ref]$errors)
    if($errors.Count -ne 0){throw ('Syntaxe PowerShell invalide : '+$name)}
}
Write-Host 'R16.5.2 : base originale et 8 fichiers verifies SHA-256. OK' -ForegroundColor Green
