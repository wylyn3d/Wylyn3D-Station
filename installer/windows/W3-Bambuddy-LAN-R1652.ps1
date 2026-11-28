#requires -Version 5.1
<#
R16.5.2 - companion Bambuddy LAN for the Wylyn3D Windows assistant.
Fresh-install path ONLY. It refuses an existing LAN proxy or an already
configured first account. No tunnel, no Station flash, no volume deletion.
The user must intentionally confirm bootstrap/activation.
#>
[CmdletBinding()]
param(
    [ValidateSet('Bootstrap','Activate','Status','StatusReport')]
    [string]$Action,
    [string]$ServerIP,
    [string]$ServerUser,
    [string]$LanCidr,
    [ValidateRange(1024,65535)][int]$Port = 19447,
    [string]$ReportPath = ''
)
Set-StrictMode -Version 2.0
$ErrorActionPreference='Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$payload = Join-Path $root 'payload'
$sourceHashes = @{
    'bambuddy_lan_proxy.py' = '9649315fc1c7bdcb2775305d6444771981cdfe4b2ab1d0e7349f865b2ce8c088'
    'bambuddy_lan_onboarding.py' = '27316c9e430a05392e43ec06518b1cea72df1f551c7d54cd7450669c825edad0'
}
$remoteFolder = 'w3d-lan-toolkit-r1652'
$dest = ''
$sshOptions = @('-T','-o','StrictHostKeyChecking=ask','-o','ConnectTimeout=10',
                '-o','NumberOfPasswordPrompts=3','-o','PubkeyAuthentication=no',
                '-o','PreferredAuthentications=password,keyboard-interactive')
$scpOptions = @('-O','-o','StrictHostKeyChecking=ask','-o','ConnectTimeout=10',
                '-o','NumberOfPasswordPrompts=3','-o','PubkeyAuthentication=no',
                '-o','PreferredAuthentications=password,keyboard-interactive')
function Assert-W3IP([string]$address) {
    $parsed = $null
    if(-not [System.Net.IPAddress]::TryParse($address,[ref]$parsed) -or
       $parsed.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) {
        throw 'Adresse IPv4 du serveur invalide'
    }
    $octets=$parsed.GetAddressBytes()
    if(-not ($octets[0] -eq 10 -or
            ($octets[0] -eq 172 -and $octets[1] -ge 16 -and $octets[1] -le 31) -or
            ($octets[0] -eq 192 -and $octets[1] -eq 168))) {
        throw 'Serveur : IPv4 LAN RFC1918 requise'
    }
}
function Assert-W3Inputs {
    if($ServerUser -cnotmatch '^[A-Za-z_][A-Za-z0-9_.-]{0,31}$') {
        throw 'Identifiant utilisateur Debian invalide'
    }
    Assert-W3IP $ServerIP
    if($LanCidr -notmatch '^(?:[0-9]{1,3}\.){3}[0-9]{1,3}/(2[4-9]|3[0-2])$') {
        throw 'LAN CIDR incorrect : /24 ou plus restrictif requis'
    }
    $part=$LanCidr.Split('/')[0]
    Assert-W3IP $part
    if($Port -in @(19443,19444,19446)) { throw 'Port W3D reserve' }
    if($null -eq (Get-Command ssh.exe -ErrorAction SilentlyContinue) -or
       $null -eq (Get-Command scp.exe -ErrorAction SilentlyContinue)) {
        throw 'OpenSSH Windows ou SCP absent'
    }
}
function Assert-W3Sources {
    foreach($name in @($sourceHashes.Keys)) {
        $p=Join-Path $payload $name
        if(-not (Test-Path -LiteralPath $p -PathType Leaf)) {
            throw ('Source LAN manquante : '+$name)
        }
        $hash=(Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant()
        if($hash -cne $sourceHashes[$name]) {
            throw ('STOP : SHA256 source incorrect : '+$name)
        }
    }
}
function Invoke-W3SSH([string]$command) {
    $reply = @(& ssh.exe @sshOptions $dest $command)
    $rc=$LASTEXITCODE
    $reply | ForEach-Object { Write-Host $_ }
    if($rc -ne 0) {throw ('SSH commande refusee (code '+$rc+')')}
    return $reply
}
function Assert-RemoteSources {
    # No 'cd', home path is fixed and not derived from a browser/user input.
    $check = 'set -eu; cd "$HOME/' + $remoteFolder + '"'
    foreach($name in @($sourceHashes.Keys | Sort-Object)) {
        $sha=$sourceHashes[$name]
        $check += "; test -f $name; test " + '$(sha256sum ' + $name +
                  " | cut -d' ' -f1)" + " = $sha"
    }
    $check += '; echo W3_LAN_REMOTE_HASHES_OK'
    $result=@(Invoke-W3SSH $check)
    if(-not ($result -contains 'W3_LAN_REMOTE_HASHES_OK')) {
        throw 'Impossible de confirmer les empreintes des sources Debian'
    }
}
function Remote-Script([string]$operation) {
    return 'python3 -B "$HOME/' + $remoteFolder +
        '/bambuddy_lan_onboarding.py" ' + $operation
}
function Run-Status {
    Assert-RemoteSources
    $result=@(Invoke-W3SSH (Remote-Script 'status'))
    if(-not ($result -match '^PROXY_MANAGED=YES; PHASE=')) {
        throw 'Etat du proxy LAN non authentifie'
    }
    return $result
}
try {
    Assert-W3Inputs
    Assert-W3Sources
    $dest=$ServerUser+'@'+$ServerIP
    if($Action -eq 'Bootstrap') {
        Write-Host 'R16.5.2 : Nouvelle installation, PAS un redeploiement.'
        Write-Host 'Acces Bambuddy uniquement depuis ce PC avant creation du compte.'
        $confirm=Read-Host 'Saisir INSTALLER pour autoriser la creation du proxy LAN'
        if($confirm -cne 'INSTALLER') { throw 'Operation annulee par utilisateur' }
        # Prevent silent overwrite of the staging directory. No retry if partially staged.
        $prepare='set -eu; umask 077; test ! -e "$HOME/' + $remoteFolder +
                 '"; mkdir -m 700 "$HOME/' + $remoteFolder + '"; echo W3_LAN_STAGE_EMPTY_OK'
        $reply=@(Invoke-W3SSH $prepare)
        if(-not ($reply -contains 'W3_LAN_STAGE_EMPTY_OK')) { throw 'Dossier distant non confirme' }
        $files=@()
        foreach($name in @($sourceHashes.Keys | Sort-Object)){
            $files+= (Join-Path $payload $name)
        }
        & scp.exe @scpOptions @files ($dest+':'+$remoteFolder+'/')
        if($LASTEXITCODE -ne 0) {
            throw 'SCP refuse : ne pas relancer Bootstrap automatiquement'
        }
        Assert-RemoteSources
        $args='--bind-ip '+$ServerIP+' --lan-cidr '+$LanCidr+' --port '+$Port
        $check=@(Invoke-W3SSH (Remote-Script ('check '+$args)))
        if(-not ($check -match '^BOOTSTRAP_PREFLIGHT_OK:')) {
            throw 'Etat Bambuddy vierge non atteste'
        }
        $created=@(Invoke-W3SSH (Remote-Script ('bootstrap '+$args+' --confirm-bootstrap')))
        if(-not ($created -match '^BOOTSTRAP_CREATED:')) {
            throw 'Proxy LAN initial non atteste'
        }
        Write-Host ('PROCHAINE ACTION : ouvrir https://'+$ServerIP+':'+$Port)
        Write-Host 'Creer le premier compte Bambuddy ; revenir dans assistant puis Activer LAN.'
    } elseif($Action -eq 'Activate') {
        Write-Host 'Activation uniquement APRES creation du premier compte.'
        $confirm=Read-Host 'Saisir ACTIVER pour verifier et ouvrir le LAN'
        if($confirm -cne 'ACTIVER') { throw 'Activation annulee' }
        Assert-RemoteSources
        $activated=@(Invoke-W3SSH (Remote-Script 'activate --confirm-activate'))
        if(-not ($activated -match '^LAN_ACTIVATED=')) {
            throw 'Activation LAN non attestee'
        }
        Write-Host 'Activation effectuee : cliquer Verifier LAN dans assistant.'
    } else {
        $lines=@(Run-Status)
        if($Action -eq 'StatusReport') {
            if($ReportPath -eq '' -or -not [IO.Path]::IsPathRooted($ReportPath)) {
                throw 'Chemin de rapport requis'
            }
            if(([IO.Path]::GetFullPath($ReportPath)) -notlike
               ([IO.Path]::GetFullPath($env:TEMP).TrimEnd('\')+'\*')) {
                throw 'Rapport hors du dossier temporaire Windows'
            }
            $out=@($lines)+@('W3_LAN_SSH_RC=0')
            $out | Set-Content -LiteralPath $ReportPath -Encoding UTF8 -ErrorAction Stop
        }
    }
} catch {
    Write-Host ('STOP LAN R16.5.2 : '+$_.Exception.Message) -ForegroundColor Red
    if($Action -eq 'StatusReport' -and $ReportPath -ne '') {
        try { 'W3_LAN_SSH_RC=1' | Set-Content -LiteralPath $ReportPath -Encoding ASCII } catch {}
    }
    exit 2
}
exit 0
