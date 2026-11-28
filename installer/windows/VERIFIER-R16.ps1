# Verification de syntaxe PowerShell 5.1 et empreintes des fichiers livres.
# Ne se connecte ni au reseau, ni au port COM, ni a Docker.
Set-StrictMode -Version 2.0
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $MyInvocation.MyCommand.Path
$files=@('Wylyn3D-Setup-R16.ps1','payload\W3Setup-Wifi-Transport.psm1','payload\PREMIER-FLASH-W3D.ps1')
foreach($rel in $files){
    $p=Join-Path $root $rel
    if(-not (Test-Path -LiteralPath $p -PathType Leaf)){throw ('STOP : script absent '+$rel)}
    $tokens=$null; $errors=$null
    [void][System.Management.Automation.Language.Parser]::ParseFile($p,[ref]$tokens,[ref]$errors)
    if($errors.Count -gt 0){
        foreach($err in $errors){Write-Host ('ERREUR '+$rel+' ligne '+$err.Extent.StartLineNumber+' : '+$err.Message)}
        throw 'STOP : erreur de syntaxe PowerShell 5.1'
    }
}
$lines=@([System.IO.File]::ReadAllLines((Join-Path $root 'R16-SHA256SUMS.txt')))
$count=0
foreach($entry in $lines){
    $m=[regex]::Match($entry,'^([0-9a-f]{64})  ([A-Za-z0-9_./-]+)$')
    if(-not $m.Success){throw 'STOP : liste des empreintes invalide'}
    $expect=$m.Groups[1].Value
    $rel=$m.Groups[2].Value
    if($rel.Contains('..') -or $rel.StartsWith('/') -or $rel.Contains('//')){throw 'STOP : chemin interdit dans le manifeste'}
    $path=Join-Path $root ($rel.Replace('/','\'))
    if(-not (Test-Path -LiteralPath $path -PathType Leaf)){throw ('STOP : fichier absent '+$rel)}
    $actual=(Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
    if($actual -cne $expect){throw ('STOP : SHA-256 different '+$rel)}
    $count++
}
if($count -lt 15){throw 'STOP : manifeste incomplet'}
Write-Host ('R16 PREVOL OK : syntaxe PowerShell verifiee + '+$count+' fichiers SHA-256 conformes.') -ForegroundColor Green
