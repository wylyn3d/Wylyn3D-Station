# Wylyn3D Station W3SETUP/2: USB first-time Wi-Fi transport.
# PRIVATE PROTOTYPE: do not invoke against an unqualified firmware.
# No auto-start, no Flash, no SSH, no Docker, no persistent secrets.
Set-StrictMode -Version 2.0
function Test-W3TargetSerialPort {
    param([Parameter(Mandatory=$true)][string]$Port)
    if($Port -notmatch '^COM[0-9]{1,4}$'){return $false}
    if(-not ([System.IO.Ports.SerialPort]::GetPortNames() -contains $Port)){return $false}
    $pnp=@(Get-CimInstance Win32_PnPEntity -Filter "Name LIKE '%(COM%'" -ErrorAction Stop)
    $needle=[regex]::Escape('('+$Port+')')
    foreach($node in $pnp){
        if(([string]$node.Name -match $needle) -and
           ([string]$node.PNPDeviceID -match '(?i)VID_303A&PID_1001')){return $true}
    }
    return $false
}
function ConvertTo-W3B64Url {
    param([Parameter(Mandatory=$true)][byte[]]$Bytes)
    return [Convert]::ToBase64String($Bytes).TrimEnd('=').Replace('+','-').Replace('/','_')
}
function Receive-W3SetupLine {
    param([Parameter(Mandatory=$true)][System.IO.Ports.SerialPort]$Serial,
          [Parameter(Mandatory=$true)][int]$TimeoutMs,
          [Parameter(Mandatory=$true)][string]$Pattern)
    $watch=[System.Diagnostics.Stopwatch]::StartNew()
    try {
        while($watch.ElapsedMilliseconds -lt $TimeoutMs){
            try {$line=$Serial.ReadLine().TrimEnd("`r")}
            catch [System.TimeoutException]{continue}
            # Never log or echo arbitrary serial data. Only return matched status.
            if($line -match $Pattern){return $Matches}
            if($line -eq 'W3SETUP/2 ERROR' -or $line -eq 'W3SETUP/2 REFUSED' -or
               $line -eq 'W3SETUP/2 WIFI=FAILED' -or $line -eq 'W3SETUP/2 WIFI=SAVE_ERROR'){
                throw 'Station: refus ou echec du provisioning USB (aucun retry automatique).'
            }
        }
        throw 'Aucune reponse W3SETUP valide du firmware dans le delai autorise.'
    } finally {$watch.Stop()}
}
function Invoke-W3FirstWifiOverUsb {
    [CmdletBinding()]
    param([Parameter(Mandatory=$true)][string]$Port,
          [Parameter(Mandatory=$true)][string]$SSID,
          [System.Security.SecureString]$WifiPassword,
          [switch]$OpenNetwork,
          [switch]$ConfirmedByUser)
    if(-not $ConfirmedByUser){throw 'Confirmation explicite requise avant transmission USB.'}
    if(-not (Test-W3TargetSerialPort -Port $Port)){throw 'Port non confirme comme USB natif ESP32-S3.'}
    $ssidBytes=[Text.Encoding]::UTF8.GetBytes($SSID)
    if($ssidBytes.Length -lt 1 -or $ssidBytes.Length -gt 32){throw 'SSID: 1 a 32 octets UTF-8 requis.'}
    $ssidB64=ConvertTo-W3B64Url -Bytes $ssidBytes
    $passwordB64='-'
    $passwordBytes=$null
    if(-not $OpenNetwork){
        if($null -eq $WifiPassword){throw 'Mot de passe Wi-Fi requis, sauf reseau ouvert confirme.'}
        $ptr=[IntPtr]::Zero
        try {
            $ptr=[Runtime.InteropServices.Marshal]::SecureStringToBSTR($WifiPassword)
            $plain=[Runtime.InteropServices.Marshal]::PtrToStringBSTR($ptr)
            $passwordBytes=[Text.Encoding]::UTF8.GetBytes($plain)
            $plain=$null
            if($passwordBytes.Length -lt 8 -or $passwordBytes.Length -gt 63){
                throw 'Mot de passe WPA2: entre 8 et 63 caracteres ASCII imprimables.'
            }
            foreach($b in $passwordBytes){if($b -lt 32 -or $b -gt 126){
                throw 'Mot de passe WPA2: caracteres ASCII imprimables requis.'
            }}
            $passwordB64=ConvertTo-W3B64Url -Bytes $passwordBytes
        } finally {if($ptr -ne [IntPtr]::Zero){[Runtime.InteropServices.Marshal]::ZeroFreeBSTR($ptr)}}
    }
    $serial=$null
    $nonce=''
    $transferAccepted=$false
    $confirmedSaved=$false
    $commitSent=$false
    try {
        $serial=[System.IO.Ports.SerialPort]::new($Port,115200,[System.IO.Ports.Parity]::None,8,[System.IO.Ports.StopBits]::One)
        $serial.ReadTimeout=350
        $serial.WriteTimeout=2000
        $serial.NewLine="`n"
        $serial.Open()
        Start-Sleep -Milliseconds 1000  # native ESP32 USB open may trigger reset
        $serial.DiscardInBuffer()
        $serial.Write("w3setup wifi begin`n")
        $ready=Receive-W3SetupLine -Serial $serial -TimeoutMs 8000 -Pattern '^W3SETUP/2 READY NONCE=(?<nonce>[0-9a-f]{16})$'
        $nonce=$ready['nonce']
        $command='w3setup wifi set '+$nonce+' '+$ssidB64+' '+$passwordB64
        if($command.Length -gt 190){throw 'Message USB trop long : aucun envoi.'}
        $serial.Write($command+"`n")
        $transferAccepted=$true
        $started=Receive-W3SetupLine -Serial $serial -TimeoutMs 8000 -Pattern '^W3SETUP/2 CONNECTING$'
        # Expect first-connect only; no retry or erase after timeout.
        $watch=[Diagnostics.Stopwatch]::StartNew()
        while($watch.ElapsedMilliseconds -lt 55000){
            $serial.Write("w3setup wifi status`n")
            $status=Receive-W3SetupLine -Serial $serial -TimeoutMs 3000 -Pattern '^W3SETUP/2 WIFI=(?<wifi>CONNECTED|OFFLINE) SAVED=(?<saved>YES|NO) IP=(?<ip>NONE|(?:[0-9]{1,3}\.){3}[0-9]{1,3})$'
            if($status['wifi'] -eq 'CONNECTED' -and $status['saved'] -eq 'NO' -and -not $commitSent){
                # Two-phase commit: never persist a Wi-Fi network solely on association.
                $serial.Write('w3setup wifi commit '+$nonce+"`n")
                $committed=Receive-W3SetupLine -Serial $serial -TimeoutMs 3000 -Pattern '^W3SETUP/2 COMMITTING$'
                $commitSent=$true
            }
            if($status['wifi'] -eq 'CONNECTED' -and $status['saved'] -eq 'YES'){
                if(-not $commitSent){throw 'Sauvegarde Wi-Fi inattendue avant COMMIT : arret.'}
                $parsed=$null
                if(-not [Net.IPAddress]::TryParse($status['ip'],[ref]$parsed) -or
                   $parsed.AddressFamily -ne [Net.Sockets.AddressFamily]::InterNetwork){
                    throw 'Station: adresse IPv4 annoncee invalide.'
                }
                $octets=$parsed.GetAddressBytes()
                $private=($octets[0] -eq 10 -or ($octets[0] -eq 172 -and $octets[1] -ge 16 -and $octets[1] -le 31) -or
                          ($octets[0] -eq 192 -and $octets[1] -eq 168))
                if(-not $private){throw 'Station: adresse LAN non privee.'}
                $confirmedSaved=$true
                return [pscustomobject]@{Connected=$true;StationIPv4=$parsed.ToString();Saved=$true}
            }
            Start-Sleep -Milliseconds 1200
        }
        throw 'Station: connexion Wi-Fi non confirmee dans les delais; aucune nouvelle tentative.'
    } finally {
        # If we close/timeout after credential transfer but before confirmed save,
        # explicitly cancel the accepted attempt. A connected Station may have
        # saved in the meantime; never claim rollback without its acknowledgement.
        if($transferAccepted -and -not $confirmedSaved -and $serial -and $serial.IsOpen -and
           $nonce -match '^[0-9a-f]{16}$'){
            try {$serial.Write('w3setup wifi cancel '+$nonce+"`n")}catch{}
        }
        $nonce=''
        $ssidB64=''
        $passwordB64=''
        if($passwordBytes){[Array]::Clear($passwordBytes,0,$passwordBytes.Length)}
        if($ssidBytes){[Array]::Clear($ssidBytes,0,$ssidBytes.Length)}
        if($null -ne $serial){
            if($serial.IsOpen){$serial.Close()}
            $serial.Dispose()
        }
    }
}
Export-ModuleMember -Function Invoke-W3FirstWifiOverUsb
