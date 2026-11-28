# WYLYN3D R15: premier flash seulement, ESP32-S3 16 Mio.
# Sans -ExecuteFlash : controles locaux uniquement, aucune commande esptool.
# Mode destructif exige -ExecuteFlash ET validation manuelle dans la console.
[CmdletBinding()]
param(
    [string]$Port='',
    [switch]$ExecuteFlash
)
Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'
function Stop-W3([string]$reason) {throw ('STOP SANS NOUVEL ESSAI AUTOMATIQUE : '+$reason)}
$firmwareDir=Join-Path $PSScriptRoot 'firmware-R14-FIX14B2'
$expected=@(
    @('W3_1894_AUTOZERO_HTTPS_READY.ino.bootloader.bin',19968,'84BB365666003B051F564D04380D0CF5D9D85C420DDAFE9FC863071B49E49BFC'),
    @('W3_1894_AUTOZERO_HTTPS_READY.ino.partitions.bin',3072,'ACE02503447D0F470692E65FA76002F2D77A92DC81CD3813D8AA66718D716DA9'),
    @('W3_1894_AUTOZERO_HTTPS_READY.ino.bin',1799104,'17E0CE59BCD386BA8D1C77F4809220DC1FB71B7C8F9F805274C8A9B28F42225A'),
    @('W3_1894_AUTOZERO_HTTPS_READY.ino.merged.bin',16777216,'08A66084B570D69DB53B28246425D203744B87A6E5810308A60C19D098E5A82E'),
    @('OTADATA-R14-INIT.bin',8192,'F94C5D786A7A8FAB06AC5D10E33BF37711A6697636DC037559EA19CC410A17F0')
)
$bytes=@{}
foreach($row in $expected){
    $file=Join-Path $firmwareDir $row[0]
    if(-not (Test-Path -LiteralPath $file -PathType Leaf)){Stop-W3 ('Fichier absent: '+$row[0])}
    if((Get-Item -LiteralPath $file).Length -ne [int64]$row[1]){Stop-W3 ('Taille incorrecte: '+$row[0])}
    if((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToUpperInvariant() -cne $row[2]){
        Stop-W3 ('Empreinte SHA256 incorrecte: '+$row[0])
    }
    $bytes[$row[0]]=[System.IO.File]::ReadAllBytes($file)
}
$merged=$bytes['W3_1894_AUTOZERO_HTTPS_READY.ino.merged.bin']
foreach($region in @(
    @('W3_1894_AUTOZERO_HTTPS_READY.ino.bootloader.bin',0),
    @('W3_1894_AUTOZERO_HTTPS_READY.ino.partitions.bin',32768),
    @('OTADATA-R14-INIT.bin',57344),
    @('W3_1894_AUTOZERO_HTTPS_READY.ino.bin',65536)
)){
    $small=$bytes[$region[0]]
    $start=[int]$region[1]
    for($i=0;$i -lt $small.Length;$i++){
        if($small[$i] -ne $merged[$start+$i]){Stop-W3 ('Incoherence de l image fusionnee: '+$region[0])}
    }
}
if($merged[0] -ne 0xE9 -or $merged[0x10000] -ne 0xE9 -or
   $merged[0x8000] -ne 0xAA -or $merged[0x8001] -ne 0x50){
    Stop-W3 'En-tetes ESP32-S3/partitions invalides.'
}
# NVS, autre emplacement OTA et FFAT restent totalement effaces.
foreach($region in @(@(0x9000,0xE000),@(0x310000,0xFF0000))){
    for($i=$region[0];$i -lt $region[1];$i++){
        if($merged[$i] -ne 0xFF){Stop-W3 ('Region non vierge: 0x{0:X}' -f $i)}
    }
}
Write-Host 'PREVOL R15 OK: R14+FIX14B2, 16 Mio, 5 artefacts SHA256, app0, NVS/FFAT/app1 vierges.' -ForegroundColor Green
if(-not $ExecuteFlash){
    Write-Host 'MODE CONTROLE UNIQUEMENT. Aucun acces au COM, aucun effacement, aucun flash.' -ForegroundColor Cyan
    exit 0
}
if($Port -notmatch '^COM[1-9][0-9]{0,3}$'){Stop-W3 'Port COM manquant ou mal forme.'}
$serialPorts=@([System.IO.Ports.SerialPort]::GetPortNames())
if(-not ($serialPorts -contains $Port)){Stop-W3 ('Port '+$Port+' introuvable.')}
$devices=@(Get-CimInstance Win32_PnPEntity -Filter "Name LIKE '%(COM%'" -ErrorAction Stop)
$rx=[regex]::Escape(('('+$Port+')'))
$matches=@($devices | Where-Object {
    [string]$_.Name -match $rx -and [string]$_.PNPDeviceID -match '(?i)VID_303A&PID_1001'
})
if($matches.Count -ne 1){Stop-W3 'Port non confirme comme USB natif Espressif 303A:1001.'}
$toolsRoot=Join-Path $env:LOCALAPPDATA 'Arduino15\packages\esp32\tools\esptool_py'
if(-not (Test-Path -LiteralPath $toolsRoot -PathType Container)){
    Stop-W3 'esptool Arduino ESP32 non installe (aucune installation automatique).'
}
$exe=@(Get-ChildItem -LiteralPath $toolsRoot -Recurse -File -Filter 'esptool.exe' |
    Sort-Object FullName -Descending | Select-Object -First 1)
if($exe.Count -ne 1){Stop-W3 'esptool.exe introuvable ou ambigu.'}
$esptool=$exe[0].FullName
Write-Host ('Controle materiel en lecture seule : '+$Port) -ForegroundColor Cyan
$ident=@(& $esptool --chip esp32s3 --port $Port --baud 460800 flash_id 2>&1)
if($LASTEXITCODE -ne 0){Stop-W3 'Identification ROM impossible (COM occupe ou puce non reconnue).'}
$identityText=($ident -join [Environment]::NewLine)
if($identityText -notmatch '(?i)ESP32-S3'){Stop-W3 'La puce ESP32-S3 n est pas confirmee.'}
if($identityText -notmatch '(?i)16\s*(MB|MBytes|MiB)'){
    Stop-W3 'La taille de flash de 16 Mio n est pas confirmee.'
}
Write-Host ('Puce ESP32-S3 / flash 16 Mio confirmee sur '+$Port) -ForegroundColor Green
Write-Host 'ATTENTION : tout le contenu existant sera efface : firmware, NVS, Wi-Fi, calibration et donnees.' -ForegroundColor Yellow
Write-Host 'Ne pas utiliser avec une carte autre que le Waveshare Station Wylyn3D.' -ForegroundColor Yellow
$required='EFFACER'
$answer=Read-Host ('Pour effacer completement cette Station, saisir exactement : '+$required)
if($answer -cne $required){Stop-W3 'Confirmation incorrecte. Rien n a ete efface.'}
Write-Host 'ETAPE 1/2: effacement complet de la flash 16 Mio.' -ForegroundColor Yellow
& $esptool --chip esp32s3 --port $Port --baud 460800 erase_flash
if($LASTEXITCODE -ne 0){Stop-W3 'Effacement echoue. Etat materiel incertain ; ne pas relancer automatiquement.'}
Write-Host 'ETAPE 2/2: ecriture du bootloader, de la table, d OTADATA et de l application R14.' -ForegroundColor Cyan
& $esptool --chip esp32s3 --port $Port --baud 460800 write_flash `
    0x0 (Join-Path $firmwareDir 'W3_1894_AUTOZERO_HTTPS_READY.ino.bootloader.bin') `
    0x8000 (Join-Path $firmwareDir 'W3_1894_AUTOZERO_HTTPS_READY.ino.partitions.bin') `
    0xE000 (Join-Path $firmwareDir 'OTADATA-R14-INIT.bin') `
    0x10000 (Join-Path $firmwareDir 'W3_1894_AUTOZERO_HTTPS_READY.ino.bin')
if($LASTEXITCODE -ne 0){Stop-W3 'Ecriture ou verification MD5 echouee. Ne pas executer d autre flash a l aveugle.'}
Write-Host 'ECRITURE TERMINEE : verification automatique des blocs par esptool.' -ForegroundColor Green
Write-Host 'NON ENCORE VALIDE : le premier demarrage reel, le Wi-Fi, le serveur C5, U177 et NFC.'
Write-Host 'Fermer le terminal, puis Rechercher / Lire les informations USB dans l assistant.'
