# vas5054a_setup.ps1 - richtet den VAS5054A fuer J2534-Diagnosesoftware unter Windows 11 x64 mit HVCI ein bzw. baut alles zurueck.
# Wird vom Inno-Setup-Installer aufgerufen, laeuft aber auch allein (als Administrator):
#   powershell -ExecutionPolicy Bypass -File vas5054a_setup.ps1 -Action Install|Remove|Bind
# Alle Dateien werden neben diesem Skript erwartet. Protokoll: %ProgramData%\VAS5054A_J2534\setup.log
#
# Was Install veraendert (und Remove zuruecknimmt):
#   1. C:\Windows\SysWOW64\edicusb.dll  -> WinUSB-Ersatz (Original wird gesichert)
#   2. Softing vecomfw.ini [VAS5054] DebugNoLoad=3 -> kein Firmware-Flash der VCI (Original wird gesichert)
#   3. J2534-DLL + INI nach "C:\Program Files (x86)\VAS5054A_J2534" (Installer-Zielordner)
#   4. Registry HKLM\SOFTWARE\WOW6432Node\PassThruSupport.04.04\VAS5054A
#   5. VCI (USB 077E:0220) an den Windows-eigenen WinUSB-Treiber binden (winusb.inf von Microsoft)
# Keine Datei der Diagnosesoftware oder der VW D-PDU API wird veraendert.
#
# SPDX-License-Identifier: GPL-3.0-only
param([ValidateSet('Install', 'Remove', 'Bind')][string]$Action = 'Install')
$ErrorActionPreference = 'Stop'

$here    = $PSScriptRoot
$data    = Join-Path $env:ProgramData 'VAS5054A_J2534'
$backup  = Join-Path $data 'backup'
$sysDll  = Join-Path $env:SystemRoot 'SysWOW64\edicusb.dll'
$softing = Join-Path ${env:ProgramFiles(x86)} 'Softing\D-PDU API\1.20.042'
$pduDll  = Join-Path $softing 'vecom\PDUAPI_SoftingAG_1.20.042.dll'
$vecom   = Join-Path $softing 'VeCom\vecomfw.ini'
$regKey  = 'HKLM:\SOFTWARE\WOW6432Node\PassThruSupport.04.04\VAS5054A'
$shimLog = 'C:\Users\Public\Documents\vas5054a_j2534.log'
$bindExe = Join-Path $here 'vas5054a_winusb_bind.exe'

New-Item -ItemType Directory -Force $backup | Out-Null
$log = Join-Path $data 'setup.log'
function Write-Log([string]$m) { $l = '{0:yyyy-MM-dd HH:mm:ss}  {1}' -f (Get-Date), $m; Add-Content $log $l; Write-Host $l }

function Invoke-Bind([string]$cmd) {
    $out = & $bindExe $cmd 2>&1; $rc = $LASTEXITCODE
    $out | ForEach-Object { Write-Log "  $_" }
    switch ($rc) {
        0 { Write-Log "WinUSB-Bindung ($cmd): OK" }
        2 { Write-Log 'VCI nicht angeschlossen - nach dem Anstecken im Startmenue "VAS5054A verbinden" ausfuehren' }
        3 { Write-Log 'WinUSB-Bindung: Neustart von Windows noetig' }
        default { throw "WinUSB-Bindung ($cmd) fehlgeschlagen, Rueckgabe $rc" }
    }
}

# [VAS5054] DebugNoLoad in vecomfw.ini setzen, sonst nichts an der Datei aendern
function Set-DebugNoLoad([string]$value) {
    $lines = [System.Collections.Generic.List[string]](Get-Content $vecom)
    $sec = $lines.FindIndex([Predicate[string]] { param($s) $s.Trim() -ieq '[VAS5054]' })
    if ($sec -lt 0) { $lines.Add('[VAS5054]'); $lines.Add("DebugNoLoad=$value") }
    else {
        $i = $sec + 1; $done = $false
        while ($i -lt $lines.Count -and -not $lines[$i].Trim().StartsWith('[')) {
            if ($lines[$i] -match '^\s*DebugNoLoad\s*=') { $lines[$i] = "DebugNoLoad=$value"; $done = $true; break }
            $i++
        }
        if (-not $done) { $lines.Insert($sec + 1, "DebugNoLoad=$value") }
    }
    Set-Content $vecom $lines -Encoding ASCII
}

Write-Log "=== $Action, Quelle $here"

if ($Action -eq 'Bind') { Invoke-Bind 'bind'; exit 0 }

if ($Action -eq 'Install') {
    # Voraussetzung: Softing D-PDU API 1.20.042 aus dem signierten Softing-Setup
    if (-not (Test-Path $pduDll) -or -not (Test-Path $vecom) -or -not (Test-Path $sysDll)) {
        throw 'Softing D-PDU API 1.20.042 nicht gefunden. Bitte zuerst das signierte Softing-Setup installieren.'
    }

    # 1. edicusb.dll: Original einmalig sichern, dann ersetzen
    $ours = (Get-FileHash (Join-Path $here 'edicusb.dll')).Hash
    if ((Get-FileHash $sysDll).Hash -ne $ours -and -not (Test-Path "$backup\edicusb.dll")) {
        Copy-Item $sysDll "$backup\edicusb.dll"; Write-Log 'Original edicusb.dll gesichert'
    }
    Copy-Item (Join-Path $here 'edicusb.dll') $sysDll -Force
    Write-Log "edicusb.dll eingespielt ($ours)"

    # 2. vecomfw.ini: Original einmalig sichern, DebugNoLoad=3
    if (-not (Test-Path "$backup\vecomfw.ini")) { Copy-Item $vecom "$backup\vecomfw.ini"; Write-Log 'Original vecomfw.ini gesichert' }
    Set-DebugNoLoad '3'
    Write-Log 'vecomfw.ini: [VAS5054] DebugNoLoad=3 (kein Firmware-Flash der VCI)'

    # 3. Paartabelle: Logdatei auf einen fuer alle Benutzer schreibbaren Ort setzen
    $ini = Join-Path $here 'vas5054a_j2534_pairs.ini'
    (Get-Content $ini | Where-Object { $_ -notmatch '^LogFile=' }) + "LogFile=$shimLog" | Set-Content $ini -Encoding ASCII

    # 4. J2534-Registrierung (32-Bit-Registry, J2534 04.04)
    New-Item -Path $regKey -Force | Out-Null
    $s = [ordered]@{ Vendor = 'Softing VAS5054A'; Name = 'VAS5054A'; FunctionLibrary = (Join-Path $here 'vas5054a_j2534.dll') }
    foreach ($k in $s.Keys) { New-ItemProperty -Path $regKey -Name $k -Value $s[$k] -PropertyType String -Force | Out-Null }
    $d = [ordered]@{ CAN = 1; ISO15765 = 1; ISO9141 = 0; ISO14230 = 0; J1850PWM = 0; J1850VPW = 0; SCI_A_ENGINE = 0; SCI_B_ENGINE = 0; SCI_A_TRANS = 0; SCI_B_TRANS = 0 }
    foreach ($k in $d.Keys) { New-ItemProperty -Path $regKey -Name $k -Value $d[$k] -PropertyType DWord -Force | Out-Null }
    Write-Log "J2534 registriert: $regKey"

    # 5. VCI an WinUSB binden (falls angeschlossen)
    Invoke-Bind 'bind'
    Write-Log '=== Installation fertig'
    exit 0
}

if ($Action -eq 'Remove') {
    try { Invoke-Bind 'unbind' } catch { Write-Log "Hinweis: $_" }
    if (Test-Path $regKey) { Remove-Item $regKey -Recurse; Write-Log 'J2534-Registrierung entfernt' }
    if (Test-Path "$backup\vecomfw.ini") { Copy-Item "$backup\vecomfw.ini" $vecom -Force; Write-Log 'vecomfw.ini wiederhergestellt' }
    if (Test-Path "$backup\edicusb.dll") { Copy-Item "$backup\edicusb.dll" $sysDll -Force; Write-Log 'Original edicusb.dll wiederhergestellt' }
    Remove-Item $backup -Recurse -Force -ErrorAction SilentlyContinue
    Write-Log '=== Entfernen fertig'
    exit 0
}
