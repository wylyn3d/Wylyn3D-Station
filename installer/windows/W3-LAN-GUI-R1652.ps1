# R16.5.2 - WinForms Bambuddy HTTPS LAN integration (dot-sourced by generated assistant).
# This module may only be loaded by the verified R16.5.2 GUI; no standalone calls.
$script:LanHelper=Join-Path $script:Root 'W3-Bambuddy-LAN-R1652.ps1'
$script:LanReady=$false
$script:LanCidrValue=''
$script:LanReportPath=''
$script:LanReportProc=$null

function Get-W3LanCidr {
    if($script:LanCidrValue -ne ''){return $script:LanCidrValue}
    if(-not (Test-W3LANIP $script:ServerIPValue)){return ''}
    $p=$script:ServerIPValue.Split('.')
    return ($p[0]+'.'+$p[1]+'.'+$p[2]+'.0/24')
}
function Open-W3Bambuddy {
    if(-not (Test-W3LANIP $script:ServerIPValue)){
        Write-W3Log 'IP du serveur non validee.';return
    }
    try { Start-Process ('https://'+$script:ServerIPValue+':19447/') | Out-Null }
    catch {Write-W3Log ('Ouverture HTTPS LAN impossible : '+$_.Exception.Message)}
}
function Start-W3LanAction([string]$action) {
    if($action -notin @('Bootstrap','Activate','StatusReport')){
        Write-W3Log 'Action LAN inconnue.';return
    }
    if(-not $script:BundleOk -or -not $script:ServerOk -or
       (Get-W3StageRank $script:ServerStage) -lt 1){
        Write-W3Log 'Verifier le serveur C5 avant de configurer Bambuddy LAN.';return
    }
    $cidr=Get-W3LanCidr
    if($cidr -cnotmatch '^[0-9./]{9,19}$'){
        Write-W3Log 'Sous-reseau LAN incorrect. Exemple : 192.168.1.0/24.';return
    }
    if($script:ServerUserValue -cnotmatch '^[A-Za-z_][A-Za-z0-9_.-]{0,31}$' -or
       -not (Test-W3LANIP $script:ServerIPValue)){
        Write-W3Log 'Utilisateur ou IP serveur incorrect.';return
    }
    $sha=(Get-FileHash -LiteralPath $script:LanHelper -Algorithm SHA256).Hash.ToLowerInvariant()
    if($sha -cne $script:Hashes['W3-Bambuddy-LAN-R1652.ps1']){
        Write-W3Log 'STOP : compagnon LAN modifie. Aucun transfert.';return
    }
    if($action -eq 'Bootstrap' -and $script:ExistingAtFirstCheck){
        Write-W3Log 'STOP : serveur deja installe lors du premier controle ; aucune deuxieme installation LAN.';return
    }
    if($action -eq 'Activate' -and $script:LanReady){
        Write-W3Log 'LAN deja valide : aucune activation supplementaire.';return
    }
    $argLine='-NoLogo -NoProfile -File "'+$script:LanHelper+'" -Action '+$action+
             ' -ServerIP '+$script:ServerIPValue+
             ' -ServerUser '+$script:ServerUserValue+
             ' -LanCidr '+$cidr+' -Port 19447'
    if($action -eq 'StatusReport'){
        if($null -ne $script:LanReportProc -and -not $script:LanReportProc.HasExited){
            Write-W3Log 'Controle LAN deja en cours.';return
        }
        $script:LanReady=$false
        $script:LanReportPath=Join-Path $env:TEMP ('wylyn3d-lan-'+[guid]::NewGuid().ToString('N')+'.txt')
        $argLine+=' -ReportPath "'+$script:LanReportPath+'"'
        try{
            $script:LanReportProc=Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') -ArgumentList $argLine -PassThru -ErrorAction Stop
            $script:LanReportTimer.Start()
            Write-W3Log 'Saisir le mot de passe Debian dans la console du controle LAN.'
        }catch{
            Write-W3Log ('Controle LAN non lance : '+$_.Exception.Message)
        }
    } else {
        try{
            [void](Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') -ArgumentList ('-NoExit '+$argLine) -PassThru -ErrorAction Stop)
            Write-W3Log ('Action '+$action+' ouverte dans la console. Confirmer son resultat avant de poursuivre.')
        }catch{
            Write-W3Log ('Action LAN non lancee : '+$_.Exception.Message)
        }
    }
    Update-W3Navigation
}
function Read-W3LanReport {
    $script:LanReportTimer.Stop()
    $file=$script:LanReportPath
    $script:LanReportPath=''
    $script:LanReady=$false
    try{
        if(-not (Test-Path -LiteralPath $file -PathType Leaf)){
            Write-W3Log 'Aucun rapport LAN. Verification refusee.';return
        }
        $lines=@(Get-Content -LiteralPath $file -Encoding UTF8)
        $url='LAN_URL=https://'+$script:ServerIPValue+':19447'
        if($lines -contains 'W3_LAN_SSH_RC=0' -and
           $lines -contains 'LAN_AUTH_VERIFIED=YES' -and
           $lines -contains 'PROXY_MANAGED=YES; PHASE=lan' -and
           $lines -contains $url){
            $script:LanReady=$true
            Write-W3Log 'Bambuddy LAN verifie : proxy gere, compte protege et acces autorise.'
        }else{
            Write-W3Log 'Bambuddy LAN non valide. Creer le compte, activer puis verifier.'
        }
    }catch{
        Write-W3Log ('Rapport LAN non lisible : '+$_.Exception.Message)
    }finally{
        if($file -ne ''){Remove-Item -LiteralPath $file -Force -ErrorAction SilentlyContinue}
        Render-W3
    }
}
function Show-W3LanStep5 {
    [void](Add-W3Text 'Bambuddy 1.3.0 HTTPS LAN : pas de tunnel SSH. Le premier acces est reserve a CE PC jusqu a la creation du compte.' 8 50 9.6 $true)
    $script:LanCidrBox=Add-W3Input (Get-W3LanCidr) 20 70 245
    $script:LanCidrBox.Add_TextChanged({
        $script:LanCidrValue=$script:LanCidrBox.Text.Trim()
        $script:LanReady=$false
        Update-W3Navigation
    })
    [void](Add-W3Text 'Reseau local autorise (/24 maximum)' 105 28 9.0)
    $prepare=Add-W3Button '1. Preparer HTTPS Bambuddy' 20 139 296 38
    $prepare.Enabled=($script:ServerOk -and (Get-W3StageRank $script:ServerStage) -ge 1 -and -not $script:ExistingAtFirstCheck)
    $prepare.Add_Click({Start-W3LanAction 'Bootstrap'})
    $open=Add-W3Button '2. Ouvrir Bambuddy' 340 139 282 38
    $open.Add_Click({Open-W3Bambuddy})
    [void](Add-W3Text '3. Creer le premier compte dans Bambuddy. 4. Revenir et activer le LAN. Les API doivent etre protegees avant le passage a la suite.' 183 56 9.5)
    $activate=Add-W3Button '4. Activer reseau LAN' 20 240 296 38
    $activate.Enabled=($script:ServerOk -and -not $script:LanReady)
    $activate.Add_Click({Start-W3LanAction 'Activate'})
    $check=Add-W3Button '5. Verifier LAN et securite' 340 240 282 38
    $check.Add_Click({Start-W3LanAction 'StatusReport'})
    $status=Add-W3Text ('Etat : '+$(if($script:LanReady){'VERIFIE - acces LAN protege'}else{'LAN non encore verifie'})) 289 23 9.6 $true
    if($script:LanReady){$status.ForeColor=$script:Green}
    if($script:ServerOk -and (Get-W3StageRank $script:ServerStage) -ge 2){
        [void](Add-W3Text 'P1S deja associee au Bridge selon C5 : aucune seconde association.' 315 38 9.1)
    }else{
        $choose=Add-W3Button '6. Associer P1S (une fois)' 20 315 296 38
        $choose.Enabled=($script:LanReady -and $script:ServerOk -and $script:ServerStage -eq 'READY_PRINTER')
        $choose.Add_Click({Start-W3Onboard 'PRINTER'})
        $verify=Add-W3Button 'Reverifier serveur C5' 340 315 282 38
        $verify.Add_Click({Start-W3ServerCheck})
    }
}
$script:LanReportTimer=New-Object System.Windows.Forms.Timer
$script:LanReportTimer.Interval=600
$script:LanReportTimer.Add_Tick({
    if($script:LanReportPath -ne '' -and
       (Test-Path -LiteralPath $script:LanReportPath -PathType Leaf)){
        Read-W3LanReport
    }elseif($null -ne $script:LanReportProc -and $script:LanReportProc.HasExited){
        $script:LanReportTimer.Stop()
        $script:LanReady=$false
        Write-W3Log 'Verification LAN terminee sans rapport : refus.'
        Render-W3
    }
})
