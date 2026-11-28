# Wylyn3D R16 - assistant guide pour installation NEUVE. Windows PowerShell 5.1 / WinForms.
# Aucun flash, ecriture NVS, Docker, cle API ou association sans action humaine.
# Ne jamais supposer qu'une action unique a reussi parce qu'une console a ete ouverte.
Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()

$script:Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$script:DirectRunner = Join-Path $script:Root 'W3-SSH-DIRECT.cmd'
$script:FirstFlash = Join-Path $script:Root 'payload\PREMIER-FLASH-W3D.ps1'
$script:WifiModule = Join-Path $script:Root 'payload\W3Setup-Wifi-Transport.psm1'
$script:Payload = Join-Path $script:Root 'payload\C5_SOURCE.zip'
$script:Hashes = @{
    'W3-SSH-DIRECT.cmd' = '017f46287dda124a7c23e84024a41819ab4193c50dad926f18b97433aed3d921'
    'payload/C5_SOURCE.zip' = '1fbbf036b50f4cb7b9907cebb19a70eea4bcabee1528be6342912d61f15c1728'
    'payload/r10_server_first_install.sh' = '89abccca1c4963b338d5e6d17d9c30a3506770a2629fd12ca6c6c08b7a5a0a0e'
    'payload/w3_c5_onboarding.py' = '67442074ed63f8b1f12396c401c678cd322fba04048bde670da729713d9c2341'
    'payload/W3Setup-Wifi-Transport.psm1' = '4740a67743f56207aa5dd7eb661069f8a255681aa935161390ca9897d6732db7'
    'payload/PREMIER-FLASH-W3D.ps1' = '5cbb2a1a03de6a1f46302e7dd3c6c9ec8d95f73fd0f86f8830c4811902982d96'
    'payload/firmware-R14-FIX14B2/W3_1894_AUTOZERO_HTTPS_READY.ino.bin' = '17e0ce59bcd386ba8d1c77f4809220dc1fb71b7c8f9f805274c8a9b28f42225a'
    'payload/firmware-R14-FIX14B2/W3_1894_AUTOZERO_HTTPS_READY.ino.bootloader.bin' = '84bb365666003b051f564d04380d0cf5d9d85c420ddaFE9fc863071b49e49bfc'
    'payload/firmware-R14-FIX14B2/W3_1894_AUTOZERO_HTTPS_READY.ino.partitions.bin' = 'ace02503447d0f470692e65fa76002f2d77a92dc81cd3813d8aa66718d716da9'
    'payload/firmware-R14-FIX14B2/W3_1894_AUTOZERO_HTTPS_READY.ino.merged.bin' = '08a66084b570d69db53b28246425d203744b87a6e5810308a60c19d098e5a82e'
    'payload/firmware-R14-FIX14B2/OTADATA-R14-INIT.bin' = 'f94c5d786a7a8fab06ac5d10e33bf37711a6697636dc037559ea19cc410a17f0'
}
$script:NameSteps = @('Bienvenue','Serveur Debian','Firmware Waveshare','Wi-Fi Station','Serveur C5.1','Bambuddy et P1S','Cle API Bambuddy','Autoriser IP Station','Bridge et appairage','Balance et NFC')
$script:Step = 0
$script:BundleOk = $false
$script:ServerOk = $false
$script:ServerStage = 'UNKNOWN'
$script:AuthorizedStationIP = ''
$script:ServerIPValue = ''
$script:ServerUserValue = ''
$script:PortChoice = ''
$script:FirmwareOk = $false
$script:StationMode = 'blank'  # choix d interface seulement, aucun indice de firmware
$script:FlashAttemptStarted = $false  # console lancee, pas une preuve de succes
$script:WifiOk = $false
$script:WifiIP = ''
$script:StationBridgeSeen = $false
$script:BridgeUsbChecked = $false
$script:VerifiedC5Actions = @{'4'=$false;'5'=$false;'6'=$false;'7'=$false}
$script:PendingC5Action = ''
$script:FirstServerCheckRecorded = $false
$script:ExistingAtFirstCheck = $false
$script:Completed = $false
$script:ManualBridge = $false
$script:ManualPairing = $false
$script:ManualPairingWeb = $false
$script:PairPhase = 0
$script:ManualCatalog = $false
$script:ManualScale = $false
$script:ManualNfcCreate = $false
$script:ManualNfcRepeat = $false
$script:UsbBusy = $false
$script:ReportPath = ''
$script:ReportProc = $null
$script:LastMessage = 'Aucune action sur le materiel ou le serveur n est automatique.'
$script:Log = [System.Collections.Generic.List[string]]::new()
$script:ConfigDir = Join-Path $env:LOCALAPPDATA 'Wylyn3D-Setup-R16'
$script:ConfigFile = Join-Path $script:ConfigDir 'preferences.json'
$script:Ink = [System.Drawing.Color]::FromArgb(37,48,66)
$script:Muted = [System.Drawing.Color]::FromArgb(92,103,118)
$script:Blue = [System.Drawing.Color]::FromArgb(20,95,185)
$script:Green = [System.Drawing.Color]::FromArgb(24,126,86)
$script:ExistingColor = [System.Drawing.Color]::FromArgb(115,91,46)
$script:Red = [System.Drawing.Color]::FromArgb(175,56,62)
$script:Background = [System.Drawing.Color]::FromArgb(247,249,252)

function Write-W3Log([string]$Line) {
    # Ne jamais transmettre ni afficher mots de passe, SSID ou cle API dans les journaux.
    $item = (Get-Date -Format 'HH:mm:ss') + '  ' + $Line
    [void]$script:Log.Add($item)
    if($script:Log.Count -gt 400){$script:Log.RemoveAt(0)}
    $script:LastMessage = $Line
    if($null -ne $script:MessageLabel){$script:MessageLabel.Text = $Line}
}
function Save-W3Preferences {
    try {
        [void][System.IO.Directory]::CreateDirectory($script:ConfigDir)
        $data = [pscustomobject]@{ServerIP=$script:ServerIPValue;ServerUser=$script:ServerUserValue;Port=$script:PortChoice}
        $tmp=$script:ConfigFile+'.tmp'
        [System.IO.File]::WriteAllText($tmp,($data|ConvertTo-Json -Compress),[System.Text.UTF8Encoding]::new($false))
        Move-Item -LiteralPath $tmp -Destination $script:ConfigFile -Force
    }catch{Write-W3Log 'Preferences locales non sauvegardees (sans impact sur les preuves).'}
}
function Load-W3Preferences {
    try {
        if(Test-Path -LiteralPath $script:ConfigFile -PathType Leaf){
            $data=Get-Content -LiteralPath $script:ConfigFile -Raw | ConvertFrom-Json
            if($data.ServerIP -and (Test-W3LANIP ([string]$data.ServerIP))){$script:ServerIPValue=[string]$data.ServerIP}
            if([string]$data.ServerUser -match '^[A-Za-z_][A-Za-z0-9_.-]{0,31}$'){$script:ServerUserValue=[string]$data.ServerUser}
            if([string]$data.Port -match '^COM[1-9][0-9]{0,3}$'){$script:PortChoice=[string]$data.Port}
        }
    }catch{}
}
function Test-W3LANIP([string]$value) {
    $parsed=$null
    if(-not [System.Net.IPAddress]::TryParse($value,[ref]$parsed)){return $false}
    if($parsed.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork){return $false}
    $o=$parsed.GetAddressBytes()
    return ($o[0] -eq 10 -or ($o[0] -eq 172 -and $o[1] -ge 16 -and $o[1] -le 31) -or
            ($o[0] -eq 192 -and $o[1] -eq 168))
}
function Check-W3Bundle {
    $script:BundleOk=$false
    foreach($key in $script:Hashes.Keys){
        $path=Join-Path $script:Root ($key.Replace('/','\'))
        if(-not (Test-Path -LiteralPath $path -PathType Leaf)){
            Write-W3Log ('STOP : fichier manquant '+$key)
            return
        }
        try{$actual=(Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()}
        catch{Write-W3Log ('STOP : empreinte illisible '+$key);return}
        if($actual -cne $script:Hashes[$key].ToLowerInvariant()){
            Write-W3Log ('STOP : empreinte incorrecte '+$key)
            return
        }
    }
    $script:BundleOk=$true
    Write-W3Log 'Fichiers d installation verifies automatiquement : serveur C5.1, firmware R14 et outils conformes.'
}
function Get-W3StageRank([string]$s) {
    switch($s){'READY_PRINTER'{return 1};'READY_KEY'{return 2};'READY_STATION'{return 3};'READY_WEB_PAIRING'{return 4};default{return 0}}
}
function Reset-W3Manual {
    $script:ManualBridge=$false;$script:ManualPairing=$false;$script:ManualPairingWeb=$false
    $script:PairPhase=0;$script:ManualCatalog=$false;$script:ManualScale=$false;$script:ManualNfcCreate=$false;$script:ManualNfcRepeat=$false
    $script:StationBridgeSeen=$false;$script:BridgeUsbChecked=$false
    $script:Completed=$false
}
function Test-W3Done([int]$idx) {
    switch($idx){
        0 {return $script:BundleOk}
        1 {return $script:ServerOk}
        2 {return $script:FirmwareOk}
        3 {return ($script:WifiOk -and (Test-W3LANIP $script:WifiIP))}
        4 {return ($script:ServerOk -and (Get-W3StageRank $script:ServerStage) -ge 1)}
        5 {return ($script:ServerOk -and (Get-W3StageRank $script:ServerStage) -ge 2)}
        6 {return ($script:ServerOk -and (Get-W3StageRank $script:ServerStage) -ge 3)}
        7 {return ($script:ServerOk -and (Get-W3StageRank $script:ServerStage) -ge 4 -and
                     (Test-W3LANIP $script:AuthorizedStationIP) -and
                     (-not $script:WifiOk -or $script:WifiIP -eq $script:AuthorizedStationIP))}
        8 {return ($script:PairPhase -eq 1 -and $script:ManualBridge -and $script:ManualPairing -and $script:ManualPairingWeb -and (-not $script:BridgeUsbChecked -or $script:StationBridgeSeen) -and (Test-W3Done 7))}
        9 {return ($script:ManualCatalog -and $script:ManualScale -and $script:ManualNfcCreate -and $script:ManualNfcRepeat -and (Test-W3Done 8))}
        default {return $false}
    }
}
function Get-W3Evidence([int]$idx) {
    if(-not (Test-W3Done $idx)){return 'ATTENTE'}
    if($idx -ge 4 -and $idx -le 7){
        if($script:VerifiedC5Actions[[string]$idx]){return 'VERIFIE'}
        return 'DEJA_CONFIGURE'
    }
    if($idx -ge 8){return 'MANUEL'}
    return 'VERIFIE'
}
function Get-W3Summary {
    $scenario=if($script:ExistingAtFirstCheck){'REPRISE d une installation existante'}else{'Parcours de premiere installation'}
    $bridge=if($script:StationBridgeSeen){'Configuration Bridge annoncee par USB ; connexion testee manuellement'}else{'Connexion Bridge testee manuellement'}
    $items=@(
        'Wylyn3D R16.5.1 - Bilan de l assistant',
        ('Scenario : '+$scenario),
        ('Serveur : '+$script:ServerIPValue+' / etat C5 '+$script:ServerStage),
        ('Station : '+$script:WifiIP+' / firmware et Wi-Fi confirmes par USB'),
        ('HTTP-LAN : http://'+$script:ServerIPValue+':19446'),
        ('Bridge : '+$bridge),
        'Association Web et Station : confirmees manuellement par utilisateur (deux controles distincts)',
        'Balance U177 : confirmee manuellement par utilisateur',
        'Catalogue matieres et couleurs : confirme manuellement par utilisateur',
        'Creation Bambuddy et double NFC : confirmee manuellement par utilisateur',
        'Retrait/repose et synchronisation : confirmes manuellement par utilisateur',
        'Attention : une reprise ne qualifie PAS une installation neuve complete.',
        'Aucune mise a jour de firmware/serveur ne resulte de ce bilan.'
    )
    return ($items -join [Environment]::NewLine)
}
function Render-W3Finish {
    $script:StepTitle.Text='Parcours termine  /  Bilan'
    $scenario=if($script:ExistingAtFirstCheck){'Reprise d installation existante'}else{'Parcours d installation guidee'}
    $head=Add-W3Text ('TERMINE - '+$scenario) 16 37 12 $true
    $head.ForeColor=$script:Green
    [void](Add-W3Text ('Serveur Debian : '+$script:ServerIPValue+'  |  Etat C5 : '+$script:ServerStage) 69 33 10.1)
    [void](Add-W3Text ('Station : '+$script:WifiIP+'  |  Firmware et Wi-Fi : verifies par USB') 107 35 10.1)
    [void](Add-W3Text ('Bridge : '+$(if($script:StationBridgeSeen){'configuration presente (USB) ; liaison confirmee par utilisateur'}else{'liaison confirmee par utilisateur'})) 145 35 10.1)
    [void](Add-W3Text 'Appairage des deux cotes, catalogue et NFC : CONFIRMATIONS HUMAINES.' 184 41 10 $true)
    [void](Add-W3Text 'Bilan local : il ne remplace pas les preuves de premiere installation ni les journaux physiques.' 230 68 9.7)
    $copy=Add-W3Button 'Copier le bilan (sans secrets)' 20 305 294 40
    $copy.Add_Click({[System.Windows.Forms.Clipboard]::SetText((Get-W3Summary));Write-W3Log 'Bilan copie dans le presse-papiers (sans secrets).'})
}
function New-W3Font([float]$size=10,[bool]$bold=$false){
    $style=[System.Drawing.FontStyle]::Regular
    if($bold){$style=[System.Drawing.FontStyle]::Bold}
    return [System.Drawing.Font]::new('Segoe UI',$size,$style)
}
function New-W3Label([string]$text,[int]$x,[int]$y,[int]$w,[int]$h,[float]$size=10,[bool]$bold=$false){
    $v=New-Object System.Windows.Forms.Label
    $v.Location=[System.Drawing.Point]::new($x,$y); $v.Size=[System.Drawing.Size]::new($w,$h)
    $v.Text=$text; $v.Font=New-W3Font $size $bold; $v.ForeColor=$script:Ink
    return $v
}
function Add-W3Text([string]$text,[int]$y,[int]$h=56,[float]$size=10.1,[bool]$bold=$false){
    $v=New-W3Label $text 20 $y 620 $h $size $bold
    $script:PagePanel.Controls.Add($v)
    return $v
}
function Add-W3Button([string]$text,[int]$x,[int]$y,[int]$w=245,[int]$h=38){
    $v=New-Object System.Windows.Forms.Button
    $v.Location=[System.Drawing.Point]::new($x,$y);$v.Size=[System.Drawing.Size]::new($w,$h)
    $v.Text=$text;$v.Font=New-W3Font 9.5
    $script:PagePanel.Controls.Add($v)
    return $v
}
function Add-W3Input([string]$text,[int]$x,[int]$y,[int]$w=235){
    $v=New-Object System.Windows.Forms.TextBox
    $v.Location=[System.Drawing.Point]::new($x,$y);$v.Size=[System.Drawing.Size]::new($w,29)
    $v.Text=$text;$v.Font=New-W3Font 10
    $script:PagePanel.Controls.Add($v)
    return $v
}
function Add-W3Checkbox([string]$text,[bool]$checked,[int]$y){
    $v=New-Object System.Windows.Forms.CheckBox
    $v.Location=[System.Drawing.Point]::new(20,$y);$v.Size=[System.Drawing.Size]::new(618,44)
    $v.Text=$text;$v.Font=New-W3Font 10;$v.Checked=$checked
    $script:PagePanel.Controls.Add($v)
    return $v
}
function Show-W3Info([string]$text){
    [void][System.Windows.Forms.MessageBox]::Show($text,'Wylyn3D R16.5.1',[System.Windows.Forms.MessageBoxButtons]::OK,[System.Windows.Forms.MessageBoxIcon]::Information)
}
function Confirm-W3([string]$text){
    $result=[System.Windows.Forms.MessageBox]::Show($text,'Wylyn3D - confirmation',[System.Windows.Forms.MessageBoxButtons]::YesNo,[System.Windows.Forms.MessageBoxIcon]::Warning,[System.Windows.Forms.MessageBoxDefaultButton]::Button2)
    return ($result -eq [System.Windows.Forms.DialogResult]::Yes)
}
function Test-W3NativeESP([string]$port){
    if($port -notmatch '^COM[1-9][0-9]{0,3}$'){return $false}
    try {
        $list=@(Get-CimInstance Win32_PnPEntity -Filter "Name LIKE '%(COM%'" -ErrorAction Stop)
        $needle=[regex]::Escape('('+$port+')')
        foreach($v in $list){
            if(([string]$v.Name -match $needle) -and ([string]$v.PNPDeviceID -match '(?i)VID_303A&PID_1001')){return $true}
        }
    }catch{}
    return $false
}
function Get-W3Ports {
    $result=[System.Collections.Generic.List[string]]::new()
    try{
        $names=@([System.IO.Ports.SerialPort]::GetPortNames() | Sort-Object -Unique)
        foreach($p in $names){if($p -match '^COM[1-9][0-9]{0,3}$'){[void]$result.Add($p)}}
    }catch{}
    return @($result.ToArray())
}
function Test-W3Tcp([string]$ip){
    $tcp=New-Object System.Net.Sockets.TcpClient
    $async=$null
    try{
        $async=$tcp.BeginConnect($ip,22,$null,$null)
        if(-not $async.AsyncWaitHandle.WaitOne(3000,$false)){return $false}
        $tcp.EndConnect($async)
        return $true
    }catch{return $false}
    finally{if($null -ne $async){$async.AsyncWaitHandle.Close()};$tcp.Close()}
}
function Start-W3Direct([string]$action,[string]$extra=''){
    if($action -notin @('CHECK','INSTALL','TUNNEL','PRINTER','KEY','STATION')){throw 'Action directe interdite'}
    if(-not $script:BundleOk){throw 'Paquet non qualifie'}
    if(-not (Test-W3LANIP $script:ServerIPValue) -or $script:ServerUserValue -notmatch '^[A-Za-z_][A-Za-z0-9_.-]{0,31}$'){
        throw 'Adresse serveur ou utilisateur SSH invalide'
    }
    if($action -eq 'STATION' -and (-not (Test-W3LANIP $extra) -or $extra -eq $script:ServerIPValue)){throw 'IP Station invalide'}
    if($action -eq 'CHECK' -and ($extra -eq '' -or $extra -match '["&|<>]')){throw 'Chemin rapport invalide'}
    $path=Join-Path $script:Root 'W3-SSH-DIRECT.cmd'
    $sha=(Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
    if($sha -cne $script:Hashes['W3-SSH-DIRECT.cmd']){throw 'Lanceur SSH modifie'}
    $args='W3-SSH-DIRECT.cmd '+$action+' '+$script:ServerUserValue+' '+$script:ServerIPValue
    if($action -eq 'CHECK'){$args+=' "'+$extra+'"'}
    if($action -eq 'STATION'){$args+=' '+$extra}
    return (Start-Process -FilePath (Join-Path $env:SystemRoot 'System32\cmd.exe') -ArgumentList @('/d','/c',$args) -WorkingDirectory $script:Root -PassThru -ErrorAction Stop)
}
function Start-W3ServerCheck {
    if($null -ne $script:ReportProc -and -not $script:ReportProc.HasExited){
        Write-W3Log 'Verification SSH deja en cours dans une autre fenetre.';return
    }
    if(-not $script:BundleOk){Write-W3Log 'STOP : integrite du paquet non validee.';return}
    if(-not (Test-W3LANIP $script:ServerIPValue) -or $script:ServerUserValue -notmatch '^[A-Za-z_][A-Za-z0-9_.-]{0,31}$'){
        Write-W3Log 'Renseigner une IP serveur privee et un identifiant SSH valides.';return
    }
    if(-not (Test-W3Tcp $script:ServerIPValue)){Write-W3Log 'SSH sur TCP 22 non accessible.';return}
    if($null -eq (Get-Command ssh.exe -ErrorAction SilentlyContinue)){Write-W3Log 'OpenSSH Windows introuvable.';return}
    $script:ServerOk=$false;$script:ServerStage='UNKNOWN';$script:AuthorizedStationIP=''
    $script:ReportPath=Join-Path $env:TEMP ('wylyn3d-r16-'+[guid]::NewGuid().ToString('N')+'.txt')
    try{
        $script:ReportProc=Start-W3Direct 'CHECK' $script:ReportPath
        $script:ReportTimer.Start()
        Write-W3Log 'Test SSH : entrer le mot de passe DEBIAN dans la console noire, puis revenir dans l assistant. Verification automatique du rapport.'
    }catch{Write-W3Log ('SSH : '+$_.Exception.Message);$script:ReportPath=''}
    Update-W3Navigation
}
function Read-W3SSHReport {
    $script:ReportTimer.Stop()
    $path=$script:ReportPath
    if($path -eq '' -or -not (Test-Path -LiteralPath $path -PathType Leaf)){
        Write-W3Log 'Verification SSH sans resultat. Aucune etape validee.';return
    }
    try{
        $lines=@([System.IO.File]::ReadAllLines($path))
        $os=($lines -contains 'W3_OS=Linux') -and ($lines -contains 'W3_ARCH=x86_64')
        $py=(@($lines | Where-Object { $_ -match '^W3_PY=Python 3\.(1[1-9]|[2-9][0-9])\.' }).Count -gt 0)
        $docker=(@($lines | Where-Object { $_ -match '^W3_DOCKER=(USER_OK|SUDO_OK)$' }).Count -gt 0)
        $compose=(@($lines | Where-Object { $_ -match '^W3_COMPOSE=Docker Compose version ' }).Count -gt 0)
        $stageLine=@($lines | Where-Object { $_ -match '^W3_SETUP=(NEW|READY_PRINTER|READY_KEY|READY_STATION|READY_WEB_PAIRING)$' })
        $runtime=($lines -contains 'W3_RUNTIME=ABSENT' -and $stageLine -contains 'W3_SETUP=NEW') -or
                 ($lines -contains 'W3_RUNTIME=PRESENT' -and $stageLine.Count -eq 1 -and $stageLine[0] -ne 'W3_SETUP=NEW')
        $script:ServerOk=($lines -contains 'W3_SSH_RC=0' -and $os -and $py -and $docker -and $compose -and $runtime -and $stageLine.Count -eq 1)
        if($script:ServerOk){
            $script:ServerStage=($stageLine[0] -split '=',2)[1]
            if(-not $script:FirstServerCheckRecorded){
                $script:ExistingAtFirstCheck=($script:ServerStage -ne 'NEW')
                $script:FirstServerCheckRecorded=$true
            }
            if($script:PendingC5Action -ne ''){
                $rank=(Get-W3StageRank $script:ServerStage)
                $min=@{INSTALL=1;PRINTER=2;KEY=3;STATION=4}
                $index=@{INSTALL=4;PRINTER=5;KEY=6;STATION=7}
                if($rank -ge $min[$script:PendingC5Action]){
                    $stepIndex=[string]$index[$script:PendingC5Action]
                    $script:VerifiedC5Actions[$stepIndex]=$true
                    Write-W3Log ('Action '+$script:PendingC5Action+' confirmee par un nouveau controle C5.')
                }else{Write-W3Log ('Action '+$script:PendingC5Action+' NON confirmee, ne pas relancer automatiquement.')}
                $script:PendingC5Action=''
            }
            $aclLines=@($lines | Where-Object { $_ -match '^W3_SETUP_STATION=(PENDING|(?:[0-9]{1,3}\.){3}[0-9]{1,3})$' })
            $script:AuthorizedStationIP=''
            if($aclLines.Count -eq 1){
                $aclIp=($aclLines[0] -split '=',2)[1]
                if(Test-W3LANIP $aclIp){$script:AuthorizedStationIP=$aclIp}
            }
            if($script:WifiOk -and (Get-W3StageRank $script:ServerStage) -eq 4 -and
               $script:AuthorizedStationIP -ne $script:WifiIP){
                Reset-W3Manual
                Write-W3Log 'ATTENTION : Station Wi-Fi et autorisation IP differents. Reconciliation requise.'
            }
            Write-W3Log ('Serveur verifie : '+$script:ServerStage+' ; controle SSH termine, poursuivre l etape affichee (aucun flash automatique).')
            $current=$script:Step
            if(($current -eq 1) -or ($current -ge 4 -and $current -le 7 -and (Test-W3Done $current))){Go-W3NextIfReady}
        }else{
            $script:ServerStage='UNKNOWN';$script:AuthorizedStationIP=''
            Write-W3Log 'STOP : etat serveur non reconnu / installation partielle. Ne pas relancer une action unique.'
        }
    }catch{$script:ServerOk=$false;$script:ServerStage='UNKNOWN';Write-W3Log 'Rapport SSH illisible : STOP.'}
    finally{Remove-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue;$script:ReportPath=''}
    Render-W3
}
function Read-W3USB {
    if($script:UsbBusy){return}
    $p=$script:PortChoice
    if($script:Step -eq 2 -and $script:StationMode -eq 'blank'){
        Write-W3Log 'Station declaree vierge : ne pas chercher W3SETUP avant installation du firmware. Utiliser le premier flash.';return
    }
    if(-not (Test-W3NativeESP $p) -or -not ((Get-W3Ports) -contains $p)){
        Write-W3Log 'Port USB Espressif natif non verifie ; choisir le bon COM.';return
    }
    if(-not (Confirm-W3 ('Lire le statut du Waveshare sur '+$p+' pendant 15 s ?'+"`n"+
              'L ouverture du port USB peut redemarrer l ESP32. Aucune ecriture ne sera faite.'))){return}
    $script:UsbBusy=$true
    $serial=$null
    $seenFirmware=$false
    $seenConnected=$false
    $seenSaved=$false
    $seenIP=''
    $seenBridge=$false
    $seenV1=$false
    try{
        $serial=[System.IO.Ports.SerialPort]::new($p,115200,[System.IO.Ports.Parity]::None,8,[System.IO.Ports.StopBits]::One)
        $serial.DtrEnable=$false;$serial.RtsEnable=$false
        $serial.ReadTimeout=250;$serial.WriteTimeout=1500
        $serial.Open()
        $end=(Get-Date).AddSeconds(15)
        Start-Sleep -Milliseconds 1300
        $serial.DiscardInBuffer()
        $serial.Write("w3setup wifi status`n")
        $serial.Write("w3setup status`n")
        $buffer=''
        while((Get-Date) -lt $end){
            $buffer += [string]$serial.ReadExisting()
            if($buffer.Length -gt 15000){$buffer=$buffer.Substring($buffer.Length-15000)}
            $v2=[regex]::Match($buffer,'(?m)^W3SETUP/2 WIFI=(?<wifi>CONNECTED|OFFLINE) SAVED=(?<saved>YES|NO) IP=(?<ip>NONE|(?:[0-9]{1,3}\.){3}[0-9]{1,3})\r?$')
            if($v2.Success){
                $seenFirmware=$true
                if($v2.Groups['wifi'].Value -eq 'CONNECTED' -and $v2.Groups['saved'].Value -eq 'YES'){
                    $candidate=$v2.Groups['ip'].Value
                    if(Test-W3LANIP $candidate){$seenConnected=$true;$seenSaved=$true;$seenIP=$candidate}
                }
            }
            $v1=[regex]::Match($buffer,'(?m)^W3SETUP/1 WIFI=(?<wifi>CONNECTED|OFFLINE) IP=(?<ip>NONE|(?:[0-9]{1,3}\.){3}[0-9]{1,3}) BRIDGE=(?<bridge>YES|NO)\r?$')
            if($v1.Success){
                # W3SETUP/1 renseigne la liaison mais ne qualifie pas le firmware R14.
                $seenV1=$true
                $seenBridge=($v1.Groups['bridge'].Value -eq 'YES')
                if($v1.Groups['wifi'].Value -eq 'CONNECTED' -and (Test-W3LANIP $v1.Groups['ip'].Value)){
                    $seenConnected=$true;$seenIP=$v1.Groups['ip'].Value
                }
                # Attendre la preuve SAVED de W3SETUP/2 si elle arrive.
            }
            # Attendre W3SETUP/1 ET W3SETUP/2 : le premier seul ne qualifie pas R14 ; BRIDGE=YES ne prouve pas HTTP.
            if($seenFirmware -and $seenV1){break}
            [System.Windows.Forms.Application]::DoEvents()
            Start-Sleep -Milliseconds 140
        }
        if($seenFirmware){$script:FirmwareOk=$true;$script:FlashAttemptStarted=$false}
        $script:BridgeUsbChecked=($seenFirmware -and $seenV1 -and $seenConnected -and $seenSaved -and $seenIP -eq $script:WifiIP)
        $script:StationBridgeSeen=($script:BridgeUsbChecked -and $seenBridge)
        if($seenConnected -and $seenSaved){
            $script:WifiOk=$true
            if($script:WifiIP -ne '' -and $script:WifiIP -ne $seenIP){Reset-W3Manual}
            $script:WifiIP=$seenIP
            Write-W3Log ('Waveshare : firmware et Wi-Fi CONFIRMES par USB ; Station '+$seenIP)
        }elseif($seenConnected){
            Write-W3Log ('Waveshare : IP '+$seenIP+' observee sans preuve SAVED ; verifier W3SETUP/2.')
        }elseif($seenFirmware){Write-W3Log 'Waveshare reconnu par USB ; Wi-Fi non confirme.'}
        else{Write-W3Log 'Aucune reponse W3SETUP/2 obtenue. Aucune validation inventee.'}
    }catch{
        if($script:Step -eq 2){Write-W3Log ('USB non lisible : '+$_.Exception.GetType().Name+'. Port occupe, instable ou firmware absent. Si vierge : BOOT + RESET, puis flash.')}
        else{Write-W3Log ('USB : '+$_.Exception.GetType().Name+' (verifier port COM libre et stable).')}
    }
    finally{
        if($null -ne $serial){try{if($serial.IsOpen){$serial.Close()}}catch{};try{$serial.Dispose()}catch{}}
        $script:UsbBusy=$false
    }
    if($script:Step -in @(2,3) -and (Test-W3Done $script:Step)){Go-W3NextIfReady}
    Render-W3
}
function Show-W3SSHHelp {
    Show-W3Info ('COMPRENDRE LES IDENTIFIANTS' + "`n`n" +
        'IP serveur : adresse locale du N150 Debian.' + "`n" +
        'Utilisateur SSH : nom du compte autorise sur le serveur Debian (pas le compte Bambuddy).' + "`n" +
        'Mot de passe SSH : mot de passe de CE compte Debian. Il se saisit dans la fenetre noire qui s ouvre APRES le clic sur Tester.' + "`n`n" +
        'Ce mot de passe est different du compte administrateur Bambuddy, de la cle API Bambuddy et du mot de passe Wi-Fi.' + "`n" +
        'Pendant la saisie SSH, le mot de passe peut ne pas s afficher : c est normal. Valider avec ENTREE.' + "`n" +
        'Une nouvelle fenetre SSH peut demander a nouveau le mot de passe pour une action ulterieure. L assistant ne le conserve jamais.' + "`n`n" +
        'Verification reussie : etat C5 reconnu, puis passage automatique a l ecran suivant. Ne pas fermer l assistant si seul le Waveshare fonctionne.')
}
function Show-W3ApiKeyHelp {
    Show-W3Info ('CLE API BAMBUDDY - AUTORISATIONS REQUISES PAR C5.1' + "`n`n" +
        'Dans Bambuddy, creer une cle pour Wylyn3D et cocher les permissions suivantes :' + "`n`n" +
        'printers:read' + "`n" +
        'printers:control' + "`n" +
        'inventory:read' + "`n" +
        'inventory:create' + "`n" +
        'inventory:update' + "`n" +
        'inventory:delete' + "`n" +
        'queue:create' + "`n" +
        'library:upload' + "`n" +
        'archives:create' + "`n" +
        'projects:create' + "`n" +
        'maintenance:create' + "`n`n" +
        'Copier la cle bb_... quand Bambuddy l affiche : elle ne sera peut-etre pas visible plus tard.' + "`n" +
        'Ne pas la coller dans le journal ni la montrer pendant la video.' + "`n" +
        'Le serveur teste les droits et l acces a la P1S AVANT d enregistrer la cle.')
}
function Test-W3LocalBambuddy {
    $client = New-Object System.Net.Sockets.TcpClient
    $connect = $null
    try {
        $connect=$client.BeginConnect('127.0.0.1',19445,$null,$null)
        if(-not $connect.AsyncWaitHandle.WaitOne(850,$false)){return $false}
        $client.EndConnect($connect)
        return $true
    } catch { return $false }
    finally {
        if($null -ne $connect){$connect.AsyncWaitHandle.Close()}
        $client.Close()
    }
}
function Open-W3Bambuddy {
    if(Test-W3LocalBambuddy){
        try{Start-Process 'http://127.0.0.1:19445/' | Out-Null}
        catch{Write-W3Log 'Impossible d ouvrir le navigateur Bambuddy.'}
    }else{
        Start-W3Tunnel
    }
}
function Show-W3BootHelp {
    Show-W3Info ('STATION VIERGE / USB INSTABLE' + "`n`n" +
       '1. Fermer le moniteur serie Arduino et tout outil utilisant le port COM.' + "`n" +
       '2. Laisser la Station branchee en USB de donnees.' + "`n" +
       '3. Maintenir BOOT, appuyer brievement sur RESET, puis relacher BOOT.' + "`n" +
       '4. Attendre que le port COM soit stable ; cliquer Actualiser COM.' + "`n" +
       '5. Choisir le COM Espressif puis Effacer + flasher. Le script verifiera ESP32-S3 et 16 Mio AVANT d effacer.' + "`n`n" +
       'Pas de firmware a verifier avant le premier flash. BOOT+RESET n efface pas la flash.' + "`n" +
       'APRES FLASH : attendre ECRITURE TERMINEE, fermer PowerShell ; si l ecran est noir, appuyer une fois sur RESET (sans BOOT). La Station doit afficher Configuration Wi-Fi.')
}
function Start-W3Flash {
    if(-not $script:BundleOk -or -not (Test-W3NativeESP $script:PortChoice)){
        Write-W3Log 'STOP : paquet ou port USB Espressif non confirme. Sur Station vierge, utiliser BOOT + RESET puis Actualiser COM.';return
    }
    $sha=(Get-FileHash -LiteralPath $script:FirstFlash -Algorithm SHA256).Hash.ToLowerInvariant()
    if($sha -cne $script:Hashes['payload/PREMIER-FLASH-W3D.ps1']){Write-W3Log 'STOP : script flash non conforme.';return}
    if(-not (Confirm-W3 ('EFFACEMENT TOTAL DE LA FLASH SUR '+$script:PortChoice+"`n"+
              'Efface firmware, Wi-Fi, NVS, calibration et donnees.'+"`n"+
              'Le script exigera une DEUXIEME confirmation exacte. Continuer ?'))){return}
    try{
        $args=@('-NoExit','-NoLogo','-NoProfile','-File',('"'+$script:FirstFlash+'"'),'-Port',$script:PortChoice,'-ExecuteFlash')
        [void](Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') -ArgumentList $args -ErrorAction Stop)
        $script:FirmwareOk=$false;$script:WifiOk=$false;$script:WifiIP='';$script:FlashAttemptStarted=$true;Reset-W3Manual
        Write-W3Log 'Console de flash ouverte : attendre ECRITURE TERMINEE, fermer la console ; si ecran noir appuyer sur RESET (sans BOOT) puis verifier USB. Aucun succes presume.'
    }catch{Write-W3Log ('Flash non lance : '+$_.Exception.Message)}
    Render-W3
}
function Start-W3Wifi {
    if(-not $script:BundleOk -or -not $script:FirmwareOk -or -not (Test-W3NativeESP $script:PortChoice)){
        Write-W3Log 'Verifier le firmware et le port USB avant le Wi-Fi.';return
    }
    $script:WifiDialog=New-Object System.Windows.Forms.Form
    $script:WifiDialog.Text='Wylyn3D - Configuration Wi-Fi USB';$script:WifiDialog.ClientSize=[System.Drawing.Size]::new(500,250)
    $script:WifiDialog.FormBorderStyle='FixedDialog';$script:WifiDialog.StartPosition='CenterParent';$script:WifiDialog.MaximizeBox=$false
    $script:WifiDialog.Controls.Add((New-W3Label 'Nom du Wi-Fi (SSID)' 18 22 170 25))
    $script:WifiNameBox=New-Object System.Windows.Forms.TextBox;$script:WifiNameBox.Location=[System.Drawing.Point]::new(188,20);$script:WifiNameBox.Width=280;$script:WifiDialog.Controls.Add($script:WifiNameBox)
    $script:WifiDialog.Controls.Add((New-W3Label 'Mot de passe Wi-Fi' 18 72 170 25))
    $script:WifiPasswordBox=New-Object System.Windows.Forms.TextBox;$script:WifiPasswordBox.Location=[System.Drawing.Point]::new(188,70);$script:WifiPasswordBox.Width=280
    $script:WifiPasswordBox.UseSystemPasswordChar=$true;$script:WifiDialog.Controls.Add($script:WifiPasswordBox)
    $script:WifiDialog.Controls.Add((New-W3Label 'Reseau WPA2 protege. Ne pas filmer les identifiants.' 18 124 460 50 9.4))
    $script:WifiSaveButton=New-Object System.Windows.Forms.Button;$script:WifiSaveButton.Text='Configurer';$script:WifiSaveButton.Location=[System.Drawing.Point]::new(184,188);$script:WifiSaveButton.Size=[System.Drawing.Size]::new(135,38);$script:WifiDialog.Controls.Add($script:WifiSaveButton)
    $cancel=New-Object System.Windows.Forms.Button;$cancel.Text='Annuler';$cancel.Location=[System.Drawing.Point]::new(333,188);$cancel.Size=[System.Drawing.Size]::new(135,38);$script:WifiDialog.Controls.Add($cancel)
    $cancel.Add_Click({$script:WifiDialog.Close()})
    $script:WifiSaveButton.Add_Click({
        $name=[string]$script:WifiNameBox.Text
        $secure=ConvertTo-SecureString -String ([string]$script:WifiPasswordBox.Text) -AsPlainText -Force
        $script:WifiPasswordBox.Clear()
        if(-not (Confirm-W3 ('Envoyer ce reseau Wi-Fi au Waveshare via '+$script:PortChoice+' ?'))){$secure.Dispose();return}
        $script:WifiSaveButton.Enabled=$false
        try{
            Import-Module -Name $script:WifiModule -Force -ErrorAction Stop
            $outcome=Invoke-W3FirstWifiOverUsb -Port $script:PortChoice -SSID $name -WifiPassword $secure -ConfirmedByUser
            if($outcome.Connected -and $outcome.Saved -and (Test-W3LANIP $outcome.StationIPv4)){
                $script:WifiIP=[string]$outcome.StationIPv4;$script:WifiOk=$true
                Write-W3Log ('Wi-Fi USB CONNECTE et SAUVEGARDE ; IP Station '+$script:WifiIP)
                $script:WifiDialog.Close()
            }else{Write-W3Log 'Wi-Fi : resultat USB insuffisant ; verification requise.'}
        }catch{
            Write-W3Log ('Wi-Fi USB : erreur/resultat incertain ('+$_.Exception.GetType().Name+'). Ne pas relancer sans diagnostic.')
            Show-W3Info 'Ecriture Wi-Fi non confirmee. Lire le statut USB/Station avant de retenter.'
        }finally{$secure.Dispose();$script:WifiSaveButton.Enabled=$true}
    })
    [void]$script:WifiDialog.ShowDialog($script:Form)
    $script:WifiDialog.Dispose()
    if($script:Step -eq 3 -and (Test-W3Done 3)){Go-W3NextIfReady}
    Render-W3
}
function Start-W3ServerInstall {
    if(-not $script:ServerOk -or $script:ServerStage -ne 'NEW' -or -not $script:BundleOk){Write-W3Log 'STOP : serveur pas en etat NEW / paquet non valide.';return}
    if(-not (Test-W3Tcp $script:ServerIPValue)){Write-W3Log 'SSH indisponible.';return}
    Check-W3Bundle
    if(-not $script:BundleOk){return}
    if(-not (Confirm-W3 ('INSTALLATION C5.1 sur '+$script:ServerIPValue+"`n"+
        'Creation de cinq conteneurs sur un serveur NEUF verifie.'+"`n"+
        'Action a usage unique. Ne pas relancer apres erreur sans diagnostic.'))){return}
    try{
        [void](Start-W3Direct 'INSTALL')
        $script:ServerOk=$false;$script:ServerStage='UNKNOWN';$script:PendingC5Action='INSTALL'
        Write-W3Log 'C5.1 : console ouverte. Lancer le DIAGNOSTIC serveur apres la fin pour prouver le resultat.'
    }catch{Write-W3Log ('C5.1 non lance : '+$_.Exception.Message)}
    Render-W3
}
function Start-W3Onboard([string]$action,[string]$stationIP=''){
    $expected=@{PRINTER='READY_PRINTER';KEY='READY_KEY';STATION='READY_STATION'}
    if($action -notin @('PRINTER','KEY','STATION')){return}
    if(-not $script:ServerOk -or $script:ServerStage -cne $expected[$action]){
        Write-W3Log 'STOP : etat C5 incoherent. Relire le statut serveur.';return
    }
    if($action -eq 'STATION'){
        if(-not (Test-W3LANIP $stationIP) -or $stationIP -eq $script:ServerIPValue){Write-W3Log 'IP Station invalide.';return}
        if($script:WifiOk -and $script:WifiIP -ne $stationIP){Write-W3Log 'IP differente de celle verifiee par USB ; aucune autorisation.';return}
    }
    $description='Operation de configuration a executer UNE SEULE FOIS pour le serveur '+$script:ServerIPValue+"`n"+
                 'La connexion SSH peut demander le mot de passe du compte Debian avant toute confirmation.'+"`n"+
                 'Une confirmation exacte sera demandee ensuite par le serveur. Ne pas relancer automatiquement.'
    if($action -eq 'KEY'){
        $description='LIAISON DE LA CLE API : une seule operation sur le serveur.'+"`n`n"+
                     'La confirmation de cette fenetre remplace toute saisie du mot LIER.'+"`n"+
                     '1. Invite SSH password: = mot de passe du compte DEBIAN.'+"`n"+
                     '2. Invite Cle API Bambuddy (masquee): = coller la nouvelle cle bb_... puis ENTREE.'+"`n`n"+
                     'ATTENTION : ne coller la cle QUE lorsque la demande MASQUEE est affichee.'+"`n"+
                     'Ne jamais partager de capture avec une cle visible. Une nouvelle connexion SSH peut redemander le mot de passe Debian.'
    }
    if(-not (Confirm-W3 $description)){return}
    try{
        [void](Start-W3Direct $action $stationIP)
        $script:ServerOk=$false;$script:ServerStage='UNKNOWN';$script:PendingC5Action=$action
        Write-W3Log ('Action '+$action+' lancee. Re-verifier le statut C5 avant de continuer, sans relance automatique.')
    }catch{Write-W3Log ('Action non lancee : '+$_.Exception.Message)}
    Render-W3
}
function Start-W3Tunnel {
    if(-not $script:ServerOk -or (Get-W3StageRank $script:ServerStage) -lt 1){Write-W3Log 'Verifier le serveur C5 avant Bambuddy.';return}
    $listener=$null
    try{
        $listener=[System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback,19445)
        $listener.Start()
    }catch{Write-W3Log 'Port local 19445 deja occupe. Fermer un ancien tunnel avant de poursuivre.';return}
    finally{if($null -ne $listener){try{$listener.Stop()}catch{}}}
    try{
        [void](Start-W3Direct 'TUNNEL')
        Show-W3Info 'Entrer le mot de passe dans la fenetre SSH et la laisser ouverte. Quand le tunnel est pret, cliquer OK puis ouvrir Bambuddy.'
        Start-Process 'http://127.0.0.1:19445/' | Out-Null
        Write-W3Log 'Tunnel SSH ouvert (resultat a confirmer dans le navigateur).'
    }catch{Write-W3Log ('Tunnel non ouvert : '+$_.Exception.Message)}
}

$script:Form=New-Object System.Windows.Forms.Form
$script:Form.Text='Wylyn3D R16.5.1 - Assistant d installation guidee (candidat prive)'
$script:Form.ClientSize=[System.Drawing.Size]::new(940,625)
$script:Form.StartPosition='CenterScreen'
$script:Form.FormBorderStyle=[System.Windows.Forms.FormBorderStyle]::FixedDialog
$script:Form.MaximizeBox=$false
$script:Form.BackColor=$script:Background
$script:Form.Font=New-W3Font 10
$script:Header=New-W3Label 'Wylyn3D  /  Installation guidee' 22 12 895 41 19 $true
$script:Header.ForeColor=$script:Blue;$script:Form.Controls.Add($script:Header)
$script:SubHeader=New-W3Label 'R16.5.1 - Firmware R14 + FIX14B2  |  Serveur C5.1  |  HTTP-LAN 19446' 23 54 890 27 9.5
$script:SubHeader.ForeColor=$script:Muted;$script:Form.Controls.Add($script:SubHeader)
$script:Sidebar=New-Object System.Windows.Forms.Panel
$script:Sidebar.Location=[System.Drawing.Point]::new(16,94);$script:Sidebar.Size=[System.Drawing.Size]::new(246,420)
$script:Sidebar.BackColor=[System.Drawing.Color]::White;$script:Form.Controls.Add($script:Sidebar)
$script:StepTitle=New-W3Label '' 284 95 626 40 16 $true;$script:StepTitle.ForeColor=$script:Ink
$script:Form.Controls.Add($script:StepTitle)
$script:PagePanel=New-Object System.Windows.Forms.Panel
$script:PagePanel.Location=[System.Drawing.Point]::new(277,142);$script:PagePanel.Size=[System.Drawing.Size]::new(650,367)
$script:PagePanel.AutoScroll=$true;$script:PagePanel.BackColor=[System.Drawing.Color]::White
$script:Form.Controls.Add($script:PagePanel)
$script:MessageLabel=New-W3Label $script:LastMessage 23 527 882 27 9.5
$script:MessageLabel.ForeColor=$script:Muted;$script:Form.Controls.Add($script:MessageLabel)
$script:BackButton=New-Object System.Windows.Forms.Button
$script:BackButton.Text='Precedent';$script:BackButton.Location=[System.Drawing.Point]::new(510,568)
$script:BackButton.Size=[System.Drawing.Size]::new(127,38);$script:Form.Controls.Add($script:BackButton)
$script:NextButton=New-Object System.Windows.Forms.Button
$script:NextButton.Text='Suivant';$script:NextButton.Location=[System.Drawing.Point]::new(648,568)
$script:NextButton.Size=[System.Drawing.Size]::new(152,38);$script:Form.Controls.Add($script:NextButton)
$script:ReportButton=New-Object System.Windows.Forms.Button
$script:ReportButton.Text='Journal / copier';$script:ReportButton.Location=[System.Drawing.Point]::new(21,568)
$script:ReportButton.Size=[System.Drawing.Size]::new(172,38);$script:Form.Controls.Add($script:ReportButton)
$script:CloseButton=New-Object System.Windows.Forms.Button
$script:CloseButton.Text='Fermer';$script:CloseButton.Location=[System.Drawing.Point]::new(811,568)
$script:CloseButton.Size=[System.Drawing.Size]::new(110,38);$script:Form.Controls.Add($script:CloseButton)

function Update-W3Navigation {
    $script:BackButton.Enabled=($script:Step -gt 0 -and -not $script:UsbBusy)
    $script:NextButton.Enabled=((Test-W3Done $script:Step) -and -not $script:UsbBusy -and -not $script:Completed)
    $script:NextButton.Text='Suivant'
    if($script:Step -eq 9){$script:NextButton.Text='Terminer'}
    if($script:Completed){$script:NextButton.Text='Termine'}
    $script:Sidebar.SuspendLayout()
    try{
        foreach($old in @($script:Sidebar.Controls)){$script:Sidebar.Controls.Remove($old);$old.Dispose()}
        for($n=0;$n -lt $script:NameSteps.Count;$n++){
            $evidence=Get-W3Evidence $n
            $prefix='   '
            if($evidence -eq 'VERIFIE'){$prefix='OK '}
            elseif($evidence -eq 'DEJA_CONFIGURE'){$prefix='DEJA '}
            elseif($evidence -eq 'MANUEL'){$prefix='MAN. '}
            if($script:Step -eq $n -and -not $script:Completed){$prefix='> '}
            $entry=New-W3Label ($prefix+('{0:00}  ' -f ($n+1))+$script:NameSteps[$n]) 9 (9+$n*39) 231 32 9.0 ($script:Step -eq $n -and -not $script:Completed)
            if($evidence -eq 'VERIFIE'){$entry.ForeColor=$script:Green}
            if($evidence -eq 'DEJA_CONFIGURE'){$entry.ForeColor=$script:ExistingColor}
            if($evidence -eq 'MANUEL'){$entry.ForeColor=$script:Muted}
            if($script:Step -eq $n -and -not $script:Completed){$entry.ForeColor=$script:Blue}
            $script:Sidebar.Controls.Add($entry)
        }
    }finally{$script:Sidebar.ResumeLayout()}
}
function Go-W3([int]$step){
    if($step -lt 0 -or $step -gt 9){return}
    if($step -gt $script:Step -and -not (Test-W3Done $script:Step)){return}
    $script:Step=$step
    Render-W3
}
function Go-W3NextIfReady {
    if($script:Step -eq 4 -and (Test-W3Done 4)){
        # Reprise depuis l'etat reel C5, sans executer une etape deja terminee.
        $target=5
        if(Test-W3Done 5){$target=6}
        if(Test-W3Done 6){$target=7}
        if(Test-W3Done 7){$target=8}
        $script:Step=$target
    }elseif($script:Step -lt 9 -and (Test-W3Done $script:Step)){$script:Step++}
}
function Render-W3 {
    $script:StepTitle.Text=('{0:00}/10   ' -f ($script:Step+1))+$script:NameSteps[$script:Step]
    $script:PagePanel.SuspendLayout()
    try{
        foreach($old in @($script:PagePanel.Controls)){$script:PagePanel.Controls.Remove($old);$old.Dispose()}
        if($script:Completed){
            Render-W3Finish
        }else{
        switch($script:Step){
            0 {
                [void](Add-W3Text 'Installation complete = Waveshare + serveur C5 + Bambuddy + API + appairage + balance/NFC. Le demarrage du Waveshare seul ne termine PAS l installation.' 20 82 10.5 $true)
                [void](Add-W3Text 'Preparer : Waveshare 3.5B ESP32-S3, cable USB, serveur Debian x86_64, Wi-Fi, imprimante Bambu et deux tags NTAG215. Aucune installation ne demarre automatiquement.' 109 83)
                [void](Add-W3Text 'Pour recommencer de zero, effacer la Station et auditer separement C5 sur Debian. Aucun nettoyage du serveur dans cet assistant. Lire GUIDE-REMISE-A-ZERO.md.' 203 73)
                if($script:BundleOk){
                    $status=Add-W3Text 'Fichiers d installation verifies automatiquement : OK.' 290 40 10 $true
                    $status.ForeColor=$script:Green
                }else{
                    $status=Add-W3Text 'Controle des fichiers NON VALIDE. Fermer, corriger le paquet et relancer.' 284 58 10 $true
                    $status.ForeColor=$script:Red
                }
            }
            1 {
                # R16.1 : chaque libelle occupe toute la largeur ; les boutons doivent etre sur une ligne distincte.
                # Ancien chevauchement : 'Utilisateur SSH' (y=172..196) recouvrait le bouton (y=157..195).
                [void](Add-W3Text '1. Saisir l IP du serveur Debian et son utilisateur. 2. Cliquer Tester. 3. Entrer le mot de passe du compte Debian dans la fenetre SSH.' 16 58)
                [void](Add-W3Text 'IP du serveur' 84 24 9.6 $true)
                $script:IPBox=Add-W3Input $script:ServerIPValue 20 112 220
                [void](Add-W3Text 'Utilisateur SSH' 153 24 9.6 $true)
                $script:UserBox=Add-W3Input $script:ServerUserValue 20 182 220
                $script:IPBox.Add_TextChanged({$script:ServerIPValue=$script:IPBox.Text.Trim();$script:ServerOk=$false;$script:ServerStage='UNKNOWN';$script:AuthorizedStationIP='';$script:VerifiedC5Actions=@{'4'=$false;'5'=$false;'6'=$false;'7'=$false};$script:PendingC5Action='';$script:FirstServerCheckRecorded=$false;Reset-W3Manual;Update-W3Navigation})
                $script:UserBox.Add_TextChanged({$script:ServerUserValue=$script:UserBox.Text.Trim();$script:ServerOk=$false;$script:ServerStage='UNKNOWN';$script:AuthorizedStationIP='';$script:VerifiedC5Actions=@{'4'=$false;'5'=$false;'6'=$false;'7'=$false};$script:PendingC5Action='';$script:FirstServerCheckRecorded=$false;Reset-W3Manual;Update-W3Navigation})
                $test=Add-W3Button 'Tester le serveur via SSH' 20 224 330 42
                $test.Add_Click({Save-W3Preferences;Start-W3ServerCheck})
                $info=Add-W3Button 'Aide : mot de passe SSH' 366 224 252 42
                $info.Add_Click({Show-W3SSHHelp})
                $status=Add-W3Text ('Etat verifie : '+$script:ServerStage) 282 29 10 $true
                if($script:ServerOk){$status.ForeColor=$script:Green}
                [void](Add-W3Text 'Le mot de passe SSH est celui de Debian, PAS de Bambuddy. Il n est pas enregistre. L assistant controle Docker, Python et C5 puis avance si tout est valide.' 317 44 9.1)
            }
            2 {
                if($script:FlashAttemptStarted){
                    # R16.3.2 : apres le lancement du flash, guide explicite pour le RESET physique.
                    # Ce mode ne valide JAMAIS le firmware sans reponse USB W3SETUP/2.
                    [void](Add-W3Text 'FLASH LANCE - ETAPE MANUELLE AVANT LE Wi-Fi' 12 39 10.1 $true)
                    [void](Add-W3Text '1. Dans PowerShell, attendre ECRITURE TERMINEE et le retour a PS>. Si erreur : STOP, ne pas relancer. Fermer ensuite la fenetre PowerShell.' 52 67 9.7)
                    [void](Add-W3Text '2. Si le Waveshare reste noir, appuyer BRIÈVEMENT sur RESET (sans maintenir BOOT). Attendre l ecran Configuration Wi-Fi.' 126 66 9.7)
                    [void](Add-W3Text 'Port USB (le numero peut changer apres RESET)' 195 21 9.5 $true)
                    $script:PortCombo=New-Object System.Windows.Forms.ComboBox
                    $script:PortCombo.DropDownStyle='DropDownList';$script:PortCombo.Location=[System.Drawing.Point]::new(20,220)
                    $script:PortCombo.Size=[System.Drawing.Size]::new(228,29)
                    $ports=@(Get-W3Ports)
                    foreach($p in $ports){[void]$script:PortCombo.Items.Add($p)}
                    if($ports -contains $script:PortChoice){$script:PortCombo.SelectedItem=$script:PortChoice}
                    elseif($ports.Count -gt 0){$script:PortCombo.SelectedIndex=0;$script:PortChoice=[string]$script:PortCombo.SelectedItem}
                    $script:PagePanel.Controls.Add($script:PortCombo)
                    $script:PortCombo.Add_SelectedIndexChanged({
                        $selection=[string]$script:PortCombo.SelectedItem
                        if($script:PortChoice -ne $selection){
                            $script:PortChoice=$selection
                            $script:FirmwareOk=$false;$script:WifiOk=$false;$script:WifiIP=''
                            Reset-W3Manual;Save-W3Preferences;Update-W3Navigation
                        }
                        $script:ReadFirmwareButton.Enabled=($script:PostFlashAck.Checked -and (Test-W3NativeESP $script:PortChoice))
                    })
                    $refresh=Add-W3Button 'Actualiser COM' 264 219 178 31
                    $refresh.Add_Click({Render-W3})
                    $script:PostFlashAck=Add-W3Checkbox '3. ECRITURE TERMINEE dans la console ; RESET effectue si necessaire.' $false 253
                    $read=Add-W3Button 'Verifier le firmware, puis continuer vers le Wi-Fi' 20 302 425 39
                    $script:ReadFirmwareButton=$read
                    $read.Enabled=$false
                    $script:PostFlashAck.Add_CheckedChanged({
                        $script:ReadFirmwareButton.Enabled=($script:PostFlashAck.Checked -and (Test-W3NativeESP $script:PortChoice))
                    })
                    $read.Add_Click({
                        if(-not $script:PostFlashAck.Checked){Write-W3Log 'Confirmer la fin reelle du flash avant la lecture USB.';return}
                        $script:StationMode='installed'
                        Read-W3USB
                    })
                    [void](Add-W3Text 'Le firmware valide ne termine PAS l installation : poursuivre jusqu aux tests NFC.' 346 21 8.7)
                }else{
                # R16.3 : distinguer une Station vierge d une Station deja programmee.
                # Les boutons n ouvrent jamais le COM au simple affichage de cette page.
                [void](Add-W3Text 'Choisir le cas : le premier flash ne necessite PAS de verifier un firmware absent.' 12 39 10 $true)
                $script:BlankRadio=New-Object System.Windows.Forms.RadioButton
                $script:BlankRadio.Location=[System.Drawing.Point]::new(22,60)
                $script:BlankRadio.Size=[System.Drawing.Size]::new(596,28)
                $script:BlankRadio.Text='Station vierge / effacee : premier flash (mode recommande pour la video)'
                $script:BlankRadio.Font=New-W3Font 9.5
                $script:PagePanel.Controls.Add($script:BlankRadio)
                $script:InstalledRadio=New-Object System.Windows.Forms.RadioButton
                $script:InstalledRadio.Location=[System.Drawing.Point]::new(22,91)
                $script:InstalledRadio.Size=[System.Drawing.Size]::new(596,28)
                $script:InstalledRadio.Text='Station deja programmee : verifier le firmware par USB'
                $script:InstalledRadio.Font=New-W3Font 9.5
                $script:PagePanel.Controls.Add($script:InstalledRadio)
                $script:BlankRadio.Checked=($script:StationMode -eq 'blank')
                $script:InstalledRadio.Checked=($script:StationMode -eq 'installed')
                [void](Add-W3Text 'Port serie' 124 22 9.6 $true)
                $script:PortCombo=New-Object System.Windows.Forms.ComboBox
                $script:PortCombo.DropDownStyle='DropDownList';$script:PortCombo.Location=[System.Drawing.Point]::new(20,149)
                $script:PortCombo.Size=[System.Drawing.Size]::new(228,30)
                $ports=@(Get-W3Ports)
                foreach($p in $ports){[void]$script:PortCombo.Items.Add($p)}
                if($ports -contains $script:PortChoice){$script:PortCombo.SelectedItem=$script:PortChoice}
                elseif($ports.Count -gt 0){$script:PortCombo.SelectedIndex=0;$script:PortChoice=[string]$script:PortCombo.SelectedItem}
                $script:PagePanel.Controls.Add($script:PortCombo)
                $script:PortCombo.Add_SelectedIndexChanged({
                    $selection=[string]$script:PortCombo.SelectedItem
                    if($script:PortChoice -ne $selection){
                        $script:PortChoice=$selection;$script:FirmwareOk=$false;$script:WifiOk=$false;$script:WifiIP=''
                        Reset-W3Manual;Save-W3Preferences
                        $usbValid=Test-W3NativeESP $selection
                        $script:FlashButton.Enabled=($usbValid -and $script:BundleOk)
                        $script:ReadFirmwareButton.Enabled=($usbValid -and $script:StationMode -eq 'installed')
                        if($usbValid){$script:UsbPortStatusLabel.Text='USB Espressif present : controle ESP32-S3 / flash 16 Mio effectue AVANT ecriture.'}
                        else{$script:UsbPortStatusLabel.Text='USB Espressif non detecte : BOOT + RESET puis Actualiser COM.'}
                        $script:UsbPortStatusLabel.ForeColor=$(if($usbValid){$script:Ink}else{$script:Red})
                        Update-W3Navigation
                    }
                })
                $refresh=Add-W3Button 'Actualiser COM' 264 148 178 34
                $refresh.Add_Click({Render-W3})
                $hasEsp=(Test-W3NativeESP $script:PortChoice)
                $msg=if($hasEsp){'USB Espressif present : controle ESP32-S3 / flash 16 Mio effectue AVANT ecriture.'}else{'USB Espressif non detecte : si Windows bipe en boucle, BOOT + RESET puis Actualiser COM.'}
                $status=Add-W3Text $msg 186 51 9.5
                $script:UsbPortStatusLabel=$status
                if(-not $hasEsp){$status.ForeColor=$script:Red}
                $flash=Add-W3Button 'Premier flash R14 (effacement total)' 20 243 335 42
                $script:FlashButton=$flash
                $flash.Enabled=($hasEsp -and $script:BundleOk)
                $flash.Add_Click({Start-W3Flash})
                $read=Add-W3Button 'Verifier Station deja installee' 20 294 307 39
                $script:ReadFirmwareButton=$read
                $read.Enabled=($hasEsp -and $script:StationMode -eq 'installed')
                $read.Add_Click({Read-W3USB})
                $help=Add-W3Button 'Aide USB / BOOT + RESET' 342 294 283 39
                $help.Add_Click({Show-W3BootHelp})
                $script:BlankRadio.Add_CheckedChanged({
                    if($script:BlankRadio.Checked){
                        $script:StationMode='blank'
                        $script:ReadFirmwareButton.Enabled=$false
                    }
                })
                $script:InstalledRadio.Add_CheckedChanged({
                    if($script:InstalledRadio.Checked){
                        $script:StationMode='installed'
                        $script:ReadFirmwareButton.Enabled=(Test-W3NativeESP $script:PortChoice)
                    }
                })
                $proof=if($script:FirmwareOk){'OUI (W3SETUP/2)'}else{'NON - normal si Station vierge'}
                [void](Add-W3Text ('Firmware Wylyn3D verifie en execution : '+$proof) 340 24 9.5 $true)
                }
            }
            3 {
                [void](Add-W3Text 'Apres RESET, si Configuration Wi-Fi apparait sur le Waveshare, selectionner le reseau et saisir le mot de passe sur son ecran tactile. Sinon utiliser Configurer Wi-Fi par USB. Verifier ensuite la connexion et l IP par USB.' 16 83)
                [void](Add-W3Text ('Port Station : '+$script:PortChoice) 109 30)
                $wifi=Add-W3Button 'Configurer Wi-Fi par USB (alternative)' 20 159 290
                $wifi.Enabled=($script:FirmwareOk -and -not $script:WifiOk)
                $wifi.Add_Click({Start-W3Wifi})
                $test=Add-W3Button 'Verifier Wi-Fi et IP par USB' 326 159 290
                $test.Add_Click({Read-W3USB})
                [void](Add-W3Text ('IP Station confirmee : '+$(if($script:WifiOk){$script:WifiIP}else{'en attente'})) 229 39 10.2 $true)
                [void](Add-W3Text 'Cette adresse IP varie selon votre reseau. Ne pas recopier une IP d exemple.' 292 51)
            }
            4 {
                $rank=Get-W3StageRank $script:ServerStage
                if($script:ServerOk -and $rank -ge 1){
                    $status=Add-W3Text 'Installation C5 existante detectee. NE PAS reinstaller : poursuivre avec les services deja presents.' 19 75 10.2 $true
                    $status.ForeColor=$script:ExistingColor
                    [void](Add-W3Text ('Etat observe sur le serveur : '+$script:ServerStage) 112 43 10.2)
                    [void](Add-W3Text 'C5 deja present. L assistant relit sa progression mais ne compare pas toute son installation a l archive fournie. Ne pas reinstaller par-dessus.' 177 92 9.9)
                    $check=Add-W3Button 'Reverifier le serveur via SSH' 20 289 320 41
                    $check.Add_Click({Start-W3ServerCheck})
                }else{
                    [void](Add-W3Text 'Installer C5.1 et Bambuddy 1.3.0 sur un serveur neuf. Operation UNIQUE, strictement apres un diagnostic NEW.' 16 76)
                    [void](Add-W3Text ('Etat serveur : '+$script:ServerStage) 112 43 10.3 $true)
                    $check=Add-W3Button 'Verifier etat C5 par SSH' 20 173 294
                    $check.Add_Click({Start-W3ServerCheck})
                    $install=Add-W3Button 'Installer C5.1 (action unique)' 333 173 295
                    $install.Enabled=($script:ServerOk -and $script:ServerStage -eq 'NEW')
                    $install.Add_Click({Start-W3ServerInstall})
                    [void](Add-W3Text 'Si le serveur est partiel ou inconnu : STOP. Ne jamais relancer une installation apres une erreur sans diagnostic.' 260 78 9.7)
                }
            }
            5 {
                if($script:ServerOk -and (Get-W3StageRank $script:ServerStage) -ge 2){
                    $status=Add-W3Text 'P1S deja associee au Bridge selon le statut C5. Aucune nouvelle association necessaire.' 16 81 10.3 $true
                    $status.ForeColor=$script:ExistingColor
                    [void](Add-W3Text 'Vous pouvez consulter Bambuddy sans modifier l association de l imprimante.' 111 61 10)
                    $tunnel=Add-W3Button 'Ouvrir Bambuddy (SSH 19445)' 20 202 320
                    $tunnel.Add_Click({Start-W3Tunnel})
                    $verify=Add-W3Button 'Reverifier etat C5' 357 202 266
                    $verify.Add_Click({Start-W3ServerCheck})
                }else{
                    [void](Add-W3Text '1. Ouvrir Bambuddy. Dans la fenetre SSH noire, saisir le mot de passe DEBIAN et LAISSER la fenetre ouverte. Dans le navigateur, creer le compte Bambuddy et ajouter la P1S par son IP.' 16 81)
                    $tunnel=Add-W3Button 'Ouvrir Bambuddy (SSH 19445)' 20 120 306
                    $tunnel.Add_Click({Start-W3Tunnel})
                    [void](Add-W3Text '2. Quand la P1S apparait dans Bambuddy, cliquer Associer ci-dessous. Dans la console SSH, saisir ASSOCIER, puis revenir verifier le serveur.' 173 57)
                    $choose=Add-W3Button 'Associer la P1S (une fois)' 20 244 295
                    $choose.Enabled=($script:ServerOk -and $script:ServerStage -eq 'READY_PRINTER')
                    $choose.Add_Click({Start-W3Onboard 'PRINTER'})
                    $verify=Add-W3Button 'Verifier etape C5' 333 244 296
                    $verify.Add_Click({Start-W3ServerCheck})
                }
                [void](Add-W3Text ('Etat C5 : '+$script:ServerStage) 310 37 10 $true)
            }
            6 {
                if($script:ServerOk -and (Get-W3StageRank $script:ServerStage) -ge 3){
                    $status=Add-W3Text 'Cle API Bambuddy deja liee au Bridge selon la progression C5. Ne creez pas une seconde cle.' 16 83 10.4 $true
                    $status.ForeColor=$script:ExistingColor
                    [void](Add-W3Text 'La valeur de la cle reste volontairement invisible dans cet assistant.' 111 60 10)
                    $verify=Add-W3Button 'Reverifier etat C5' 20 206 317
                    $verify.Add_Click({Start-W3ServerCheck})
                }else{
                    [void](Add-W3Text 'ETAPE 1 / 3 : Dans Bambuddy, ouvrir la gestion des cles API et creer une cle nommee Wylyn3D. Ce n est PAS le mot de passe du compte Bambuddy.' 12 55 10.0 $true)
                    [void](Add-W3Text 'ETAPE 2 / 3 : Cocher les 11 autorisations requises (bouton ci-dessous). Copier la valeur bb_... de la nouvelle cle, sans la montrer a la camera.' 76 64 9.8)
                    [void](Add-W3Text 'ETAPE 3 / 3 : Cliquez Lier, puis dans la console : 1) password: = mot de passe SSH DEBIAN. 2) Cle API Bambuddy (masquee): = coller la nouvelle cle bb_... puis ENTREE. NE PAS taper LIER. La cle ne doit JAMAIS apparaitre a l ecran. Ensuite, verifier.' 148 96 9.8)
                    $open=Add-W3Button 'Ouvrir Bambuddy' 20 254 189 38
                    $open.Add_Click({Open-W3Bambuddy})
                    $help=Add-W3Button 'Voir les 11 droits' 222 254 181 38
                    $help.Add_Click({Show-W3ApiKeyHelp})
                    $key=Add-W3Button 'Lier la cle API' 415 254 210 38
                    $key.Enabled=($script:ServerOk -and $script:ServerStage -eq 'READY_KEY')
                    $key.Add_Click({Start-W3Onboard 'KEY'})
                    $verify=Add-W3Button 'Verifier la liaison C5' 20 304 270 38
                    $verify.Add_Click({Start-W3ServerCheck})
                }
                [void](Add-W3Text ('Etat C5 : '+$script:ServerStage) 345 21 9.4 $true)
            }
            7 {
                [void](Add-W3Text 'Etape 08 : ouvrir la passerelle HTTP-LAN pour l IP de la Station. Cela NE remplace PAS l appairage a 8 chiffres de l etape 09.' 16 75)
                [void](Add-W3Text ('Station verifiee par USB : '+$(if($script:WifiOk){$script:WifiIP}else{'inconnue'})) 104 35 10 $true)
                if($script:ServerOk -and $script:ServerStage -eq 'READY_WEB_PAIRING'){
                    $consistent=($script:WifiIP -eq $script:AuthorizedStationIP -and $script:WifiOk)
                    $status=Add-W3Text ('IP deja autorisee dans C5 : '+$script:AuthorizedStationIP) 158 36 10.1 $true
                    if($consistent){$status.ForeColor=$script:ExistingColor}
                    else{$status.ForeColor=$script:Red}
                    [void](Add-W3Text $(if($consistent){'Les IP concordent : ne pas relancer l autorisation.'}else{'STOP : IP du serveur et IP USB differentes. Aucun second enregistrement automatique.'}) 213 64 10)
                    $verify=Add-W3Button 'Reverifier autorisation C5' 20 296 310
                    $verify.Add_Click({Start-W3ServerCheck})
                }else{
                    $script:StationIPBox=Add-W3Input $script:WifiIP 20 157 220
                    $script:RouterCheck=Add-W3Checkbox 'Si USB indisponible, je confirme cette IP sur mon routeur.' $false 202
                    $authorize=Add-W3Button 'Autoriser IP (action unique)' 20 269 291
                    $authorize.Enabled=($script:ServerOk -and $script:ServerStage -eq 'READY_STATION')
                    $authorize.Add_Click({
                        $chosen=$script:StationIPBox.Text.Trim()
                        if(-not $script:WifiOk -and -not $script:RouterCheck.Checked){Write-W3Log 'Confirmer l adresse reelle sur le routeur, ou lire l USB.';return}
                        Start-W3Onboard 'STATION' $chosen
                    })
                    $verify=Add-W3Button 'Verifier etape C5' 329 269 290
                    $verify.Add_Click({Start-W3ServerCheck})
                }
            }
            8 {
                $url='http://'+$script:ServerIPValue+':19446'
                $web='https://'+$script:ServerIPValue+':19443/'
                if($script:PairPhase -eq 0){
                    [void](Add-W3Text '09A - TEST DU BRIDGE. Test HTTP reussi ne veut PAS dire Station associee.' 13 42 10.1 $true)
                    [void](Add-W3Text ('1. Sur Waveshare > Configuration Bridge, saisir : '+$url) 60 43 9.7)
                    [void](Add-W3Text '2. Sur Waveshare : TESTER (attendre TEST OK), puis ENREGISTRER la configuration. Si HTTP -1 ou erreur : STOP.' 111 53 9.7)
                    $usb=Add-W3Button 'Lire etat Bridge depuis USB' 20 207 298 36
                    $usb.Enabled=($script:FirmwareOk -and $script:WifiOk -and (Test-W3NativeESP $script:PortChoice))
                    $usb.Add_Click({Read-W3USB})
                    $state=if($script:BridgeUsbChecked){if($script:StationBridgeSeen){'BRIDGE=YES (configuration vue par USB)'}else{'BRIDGE=NO (controle USB)'}}else{'Etat USB non consulte'}
                    $line=Add-W3Text ('USB : '+$state+' ; ce n est PAS une preuve d appairage.') 170 32 9.2
                    if($script:StationBridgeSeen){$line.ForeColor=$script:Green}
                    elseif($script:BridgeUsbChecked){$line.ForeColor=$script:Red}
                    $script:BridgeCheck=Add-W3Checkbox 'Sur le Waveshare, TEST OK obtenu et configuration ENREGISTREE.' $script:ManualBridge 251
                    $script:PairContinueButton=Add-W3Button 'Continuer : associer le Waveshare' 20 307 445 42
                    $script:PairContinueButton.Enabled=$script:ManualBridge
                    $script:BridgeCheck.Add_CheckedChanged({
                        $script:ManualBridge=$script:BridgeCheck.Checked
                        $script:PairContinueButton.Enabled=$script:ManualBridge
                        if(-not $script:ManualBridge){$script:ManualPairing=$false;$script:ManualPairingWeb=$false}
                        Update-W3Navigation
                    })
                    $script:PairContinueButton.Add_Click({
                        if(-not $script:ManualBridge){return}
                        $script:PairPhase=1
                        Render-W3
                    })
                }else{
                    [void](Add-W3Text '09B - APPAIRAGE OBLIGATOIRE (distinct de l IP autorisee et de TEST OK).' 8 37 9.9 $true)
                    [void](Add-W3Text '1. Si deja associee, ne pas creer un nouveau code ! Sinon sur Waveshare > Bridge > ASSOCIER > NOUVEAU CODE (8 chiffres, 5 min).' 49 47 9.5)
                    [void](Add-W3Text ('2. Si nouveau code : Web '+$web+' > Stations associees > saisir les 8 chiffres > AUTORISER CETTE STATION.') 99 58 9.3)
                    [void](Add-W3Text '3. Si nouveau code, toucher VERIFIER : attendre ASSOCIATION TERMINEE. Si deja associee, verifier son statut sans recreer de code.' 160 42 9.4)
                    [void](Add-W3Text '4. Dans le Web, Actualiser les stations associees : verifier le Waveshare. En cas d absence d activite, ouvrir le catalogue sur la Station puis actualiser.' 204 38 9.3)
                    $open=Add-W3Button 'Ouvrir Web Wylyn3D' 20 249 266 34
                    $open.Add_Click({
                        if($script:ServerOk -and $script:ServerStage -eq 'READY_WEB_PAIRING'){
                            Start-Process ('https://'+$script:ServerIPValue+':19443/') | Out-Null
                        }else{Write-W3Log 'Verifier l etat C5 READY_WEB_PAIRING avant le Web.'}
                    })
                    $back=Add-W3Button 'Revoir test Bridge' 306 249 313 34
                    $back.Add_Click({$script:PairPhase=0;Render-W3})
                    $script:PairStationCheck=Add-W3Checkbox 'Waveshare : association confirmee (ou deja active).' $script:ManualPairing 288
                    $script:PairWebCheck=Add-W3Checkbox 'Web : Station visible, avec une activite recente.' $script:ManualPairingWeb 326
                    $script:PairStationCheck.Height=31;$script:PairWebCheck.Height=31
                    $script:PairWebCheck.Enabled=$script:ManualPairing
                    $script:PairStationCheck.Add_CheckedChanged({
                        $script:ManualPairing=$script:PairStationCheck.Checked
                        $script:PairWebCheck.Enabled=$script:ManualPairing
                        if(-not $script:ManualPairing){$script:PairWebCheck.Checked=$false}
                        Update-W3Navigation
                    })
                    $script:PairWebCheck.Add_CheckedChanged({$script:ManualPairingWeb=$script:PairWebCheck.Checked;Update-W3Navigation})
                }
            }
            9 {
                [void](Add-W3Text 'Essai REEL apres appairage. Les cases restent des confirmations manuelles, pas une telemetrie automatique.' 12 60 9.7)
                $script:CatalogCheck=Add-W3Checkbox 'Catalogue : matieres / couleurs / fabricants selectionnables.' $script:ManualCatalog 86
                $script:ScaleCheck=Add-W3Checkbox 'Balance U177 : tare, pose, puis retour vers zero.' $script:ManualScale 139
                $script:NfcCreateCheck=Add-W3Checkbox 'Bobine creee dans Bambuddy et deux tags NFC ecrits/valides.' $script:ManualNfcCreate 192
                $script:NfcRepeatCheck=Add-W3Checkbox 'Bobine retiree puis reposee : reconnue, poids synchronise.' $script:ManualNfcRepeat 245
                $script:CatalogCheck.Add_CheckedChanged({$script:ManualCatalog=$script:CatalogCheck.Checked;Update-W3Navigation})
                $script:ScaleCheck.Add_CheckedChanged({$script:ManualScale=$script:ScaleCheck.Checked;Update-W3Navigation})
                $script:NfcCreateCheck.Add_CheckedChanged({$script:ManualNfcCreate=$script:NfcCreateCheck.Checked;Update-W3Navigation})
                $script:NfcRepeatCheck.Add_CheckedChanged({$script:ManualNfcRepeat=$script:NfcRepeatCheck.Checked;Update-W3Navigation})
                [void](Add-W3Text 'Si matieres grisees ou « verification Bridge/Bambuddy impossible » : revenir a 09B et verifier l association Web. Ne pas effacer les NTAG de force.' 300 57 9.2)
            }
        }
        }
    }finally{$script:PagePanel.ResumeLayout()}
    Update-W3Navigation
}

$script:ReportTimer=New-Object System.Windows.Forms.Timer
$script:ReportTimer.Interval=600
$script:ReportTimer.Add_Tick({
    if($script:ReportPath -ne '' -and (Test-Path -LiteralPath $script:ReportPath -PathType Leaf)){
        Read-W3SSHReport
    }elseif($null -ne $script:ReportProc -and $script:ReportProc.HasExited){
        $script:ReportTimer.Stop();Write-W3Log 'Console SSH terminee sans rapport. Controle non valide.';Render-W3
    }
})
$script:BackButton.Add_Click({if($script:Completed){$script:Completed=$false;Render-W3}elseif($script:Step -gt 0){$script:Step--;Render-W3}})
$script:NextButton.Add_Click({
    if(-not (Test-W3Done $script:Step)){Write-W3Log 'Verifier cette etape avant de continuer.';return}
    if($script:Step -eq 9){
        $script:Completed=$true
        Write-W3Log 'Bilan R16.5.1 genere : etapes automatisees et confirmations humaines distinguees.'
        Render-W3
    }else{$script:Step++;Render-W3}
})
$script:ReportButton.Add_Click({
    $dlg=New-Object System.Windows.Forms.Form
    $dlg.Text='Wylyn3D - Journal (sans secrets)';$dlg.ClientSize=[System.Drawing.Size]::new(780,500);$dlg.StartPosition='CenterParent'
    $script:JournalBox=New-Object System.Windows.Forms.TextBox;$script:JournalBox.Multiline=$true;$script:JournalBox.ReadOnly=$true;$script:JournalBox.ScrollBars='Vertical'
    $script:JournalBox.Location=[System.Drawing.Point]::new(15,15);$script:JournalBox.Size=[System.Drawing.Size]::new(750,412)
    $script:JournalBox.Font=[System.Drawing.Font]::new('Consolas',9)
    $script:JournalBox.Text=($script:Log -join [Environment]::NewLine);$dlg.Controls.Add($script:JournalBox)
    $copy=New-Object System.Windows.Forms.Button;$copy.Text='Copier';$copy.Location=[System.Drawing.Point]::new(15,443);$copy.Size=[System.Drawing.Size]::new(150,37)
    $dlg.Controls.Add($copy);$copy.Add_Click({[System.Windows.Forms.Clipboard]::SetText($script:JournalBox.Text)})
    [void]$dlg.ShowDialog($script:Form);$dlg.Dispose()
})
$script:CloseButton.Add_Click({$script:Form.Close()})
$script:Form.Add_FormClosing({
    if(-not $script:Completed){
        $answer=[System.Windows.Forms.MessageBox]::Show(
            ('INSTALLATION NON TERMINEE' + "`n`n" +
             'Le Waveshare peut fonctionner sans que le serveur, la cle API ou les deux NFC soient configures.' + "`n" +
             'Fermer maintenant ? Vous pourrez relancer l assistant ; les etapes devront etre reverifiees, aucune action ne sera relancee automatiquement.'),
            'Wylyn3D R16.5.1 - Installation incomplete',
            [System.Windows.Forms.MessageBoxButtons]::YesNo,
            [System.Windows.Forms.MessageBoxIcon]::Warning,
            [System.Windows.Forms.MessageBoxDefaultButton]::Button2)
        if($answer -ne [System.Windows.Forms.DialogResult]::Yes){$_.Cancel=$true;return}
    }
    Save-W3Preferences
})
$script:Form.Add_Shown({
    Check-W3Bundle
    Load-W3Preferences
    Render-W3
})
[void]$script:Form.ShowDialog()
$script:ReportTimer.Stop()
$script:Form.Dispose()
