# vas5054a_setup.ps1 - richtet den VAS5054A fuer J2534-Diagnosesoftware unter Windows 11 x64 mit HVCI ein bzw. baut alles zurueck.
# Wird vom Inno-Setup-Installer aufgerufen, laeuft aber auch allein (als Administrator):
#   powershell -ExecutionPolicy Bypass -File vas5054a_setup.ps1 -Action Install|Remove|Bind
# Alle Dateien werden neben diesem Skript erwartet. Protokoll: %ProgramData%\VAS5054A_J2534\setup.log
# Rueckgabe: 0 = OK, 1 = Fehler (bei Install wurden die bis dahin gemachten Aenderungen zurueckgenommen).
#
# Was Install veraendert (und Remove zuruecknimmt):
#   1. C:\Windows\SysWOW64\edicusb.dll  -> WinUSB-Ersatz (Original wird gesichert)
#   2. Softing vecomfw.ini [VAS5054] DebugNoLoad=3 -> kein Firmware-Flash der VCI (Original wird gesichert,
#      Kodierung, BOM und Zeilenenden der Datei bleiben erhalten, nur diese eine Zeile aendert sich)
#   3. J2534-DLL + INI nach "C:\Program Files (x86)\VAS5054A_J2534" (Installer-Zielordner)
#   4. Registry HKLM\SOFTWARE\WOW6432Node\PassThruSupport.04.04\VAS5054A
#      (ein vorhandener fremder Eintrag wird vorher mit reg.exe exportiert und bei Remove wieder importiert)
#   5. VCI (USB 077E:0220) an den Windows-eigenen WinUSB-Treiber binden (winusb.inf von Microsoft)
# Keine Datei der Diagnosesoftware oder der VW D-PDU API wird veraendert.
#
# Zustandsdatei %ProgramData%\VAS5054A_J2534\state.json: jede durchgefuehrte Aenderung wird dort als Schritt
# protokolliert (Reihenfolge = Ausfuehrung). Remove und die Ruecknahme bei einem Fehler nehmen genau diese
# Schritte in umgekehrter Reihenfolge zurueck. Fehlt die Datei (Installation 1.0.0), gilt das Altverfahren
# ueber die Sicherungen in %ProgramData%\VAS5054A_J2534\backup.
#
# SPDX-License-Identifier: GPL-3.0-only
param([ValidateSet('Install', 'Remove', 'Bind')][string]$Action = 'Install')
$ErrorActionPreference = 'Stop'

$here      = $PSScriptRoot
$data      = Join-Path $env:ProgramData 'VAS5054A_J2534'
$backup    = Join-Path $data 'backup'
$stateFile = Join-Path $data 'state.json'
$sysDll    = Join-Path $env:SystemRoot 'SysWOW64\edicusb.dll'
$softing   = Join-Path ${env:ProgramFiles(x86)} 'Softing\D-PDU API\1.20.042'
$pduDll    = Join-Path $softing 'vecom\PDUAPI_SoftingAG_1.20.042.dll'
$vecom     = Join-Path $softing 'VeCom\vecomfw.ini'
$regKey    = 'HKLM:\SOFTWARE\WOW6432Node\PassThruSupport.04.04\VAS5054A'
# Schreibweise fuer reg.exe: expliziter WOW6432Node-Pfad + /reg:64 ist eindeutig, egal ob 32- oder 64-Bit-PowerShell
$regKeyExe = 'HKLM\SOFTWARE\WOW6432Node\PassThruSupport.04.04\VAS5054A'
$regBak    = Join-Path $backup 'passthru_vas5054a.reg'
$ourLib    = Join-Path $here 'vas5054a_j2534.dll'
$shimLog   = 'C:\Users\Public\Documents\vas5054a_j2534.log'
$bindExe   = Join-Path $here 'vas5054a_winusb_bind.exe'
$usbIdMask = 'USB\VID_077E&PID_0220\*'

New-Item -ItemType Directory -Force $data | Out-Null
$log = Join-Path $data 'setup.log'
function Write-Log([string]$m) { $l = '{0:yyyy-MM-dd HH:mm:ss}  {1}' -f (Get-Date), $m; Add-Content $log $l; Write-Host $l }

# Fehlertext mit Skriptzeile ins Protokoll
function Write-ErrorLog($e) {
    $ii = $e.InvocationInfo
    $code = if ($ii -and $ii.Line) { $ii.Line.Trim() } else { '' }
    Write-Log ('FEHLER: {0} (Zeile {1}: {2})' -f $e.Exception.Message, $ii.ScriptLineNumber, $code)
}

# ---------------------------------------------------------------- externe Programme
# Ruft ein Programm auf, schreibt stdout+stderr ins Protokoll, liefert Rueckgabe und Zeilen.
# ErrorActionPreference lokal auf Continue: PS 5.1 macht sonst aus jeder stderr-Zeile einen Abbruch.
function Invoke-Native([string]$exe, [string[]]$argList) {
    if (-not (Get-Command $exe -ErrorAction SilentlyContinue)) { throw "Programm nicht gefunden: $exe" }
    $ErrorActionPreference = 'Continue'
    $out = & $exe @argList 2>&1
    $rc = $LASTEXITCODE
    $lines = @($out | ForEach-Object { "$_" } | Where-Object { $_ -ne '' })
    foreach ($l in $lines) { Write-Log "  $l" }
    [pscustomobject]@{ Rc = $rc; Lines = $lines }
}

# ---------------------------------------------------------------- Zustandsdatei
$script:steps = New-Object System.Collections.ArrayList

function Read-State {
    $script:steps.Clear()
    if (-not (Test-Path $stateFile)) { return $false }
    $o = [IO.File]::ReadAllText($stateFile) | ConvertFrom-Json
    foreach ($s in @($o.Steps)) { if ($null -ne $s) { [void]$script:steps.Add($s) } }
    return $true
}

function Save-State {
    if ($script:steps.Count -eq 0) { Remove-Item $stateFile -Force -ErrorAction SilentlyContinue; return }
    $json = [pscustomobject]@{ Version = 1; Steps = @($script:steps) } | ConvertTo-Json -Depth 4
    [IO.File]::WriteAllText($stateFile, $json, (New-Object System.Text.UTF8Encoding $false))
}

function Get-Step([string]$type) { @($script:steps | Where-Object { $_.Type -eq $type }) | Select-Object -First 1 }
function Add-Step($step) { [void]$script:steps.Add($step); Save-State }

# ---------------------------------------------------------------- vecomfw.ini
# Liest eine INI-Datei als Text. Kodierung: UTF-8-BOM, UTF-16-LE/BE-BOM, sonst ANSI (System-Codepage).
# Umkehrprobe: nur wenn Text -> Bytes wieder exakt die Datei ergibt, wird weitergemacht.
function Read-IniText([string]$path) {
    $bytes = [IO.File]::ReadAllBytes($path)
    if ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF) {
        $enc = New-Object System.Text.UTF8Encoding $false; $bom = 3; $name = 'UTF-8 mit BOM'
    } elseif ($bytes.Length -ge 2 -and $bytes[0] -eq 0xFF -and $bytes[1] -eq 0xFE) {
        $enc = New-Object System.Text.UnicodeEncoding $false, $false; $bom = 2; $name = 'UTF-16 LE mit BOM'
    } elseif ($bytes.Length -ge 2 -and $bytes[0] -eq 0xFE -and $bytes[1] -eq 0xFF) {
        $enc = New-Object System.Text.UnicodeEncoding $true, $false; $bom = 2; $name = 'UTF-16 BE mit BOM'
    } else {
        $enc = [System.Text.Encoding]::Default; $bom = 0; $name = "ANSI (Codepage $($enc.CodePage))"
    }
    $text = $enc.GetString($bytes, $bom, $bytes.Length - $bom)
    if ([Convert]::ToBase64String($enc.GetBytes($text)) -ne [Convert]::ToBase64String($bytes, $bom, $bytes.Length - $bom)) {
        throw "$path : Kodierung ($name) nicht verlustfrei lesbar, Datei bleibt unveraendert"
    }
    [pscustomobject]@{ Bytes = $bytes; Bom = $bom; Encoding = $enc; Name = $name; Text = $text }
}

# Setzt in [VAS5054] die Zeile DebugNoLoad=<value> (ersetzt die erste vorhandene oder fuegt sie ein).
# Alle anderen Bytes bleiben gleich: Zeilen werden nur an LF getrennt, ein CR bleibt Teil seiner Zeile.
# Neue Zeilen bekommen das Zeilenende der Datei (CRLF, wenn irgendwo CRLF vorkommt oder gar kein LF).
function Set-IniDebugNoLoad([string]$path, [string]$value) {
    $ini = Read-IniText $path
    $text = $ini.Text
    $cr = if ($text.Contains("`r`n") -or -not $text.Contains("`n")) { "`r" } else { '' }
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.AddRange([string[]]$text.Split([char]10))
    $new = "DebugNoLoad=$value"

    $sec = -1
    for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i].Trim() -ieq '[VAS5054]') { $sec = $i; break } }

    if ($sec -lt 0) {
        # Abschnitt fehlt: am Dateiende anhaengen
        $last = $lines.Count - 1
        if ($lines[$last] -ne '') { $lines[$last] += $cr; $lines.Add('') }
        $lines.Insert($lines.Count - 1, "[VAS5054]$cr")
        $lines.Insert($lines.Count - 1, "$new$cr")
    } else {
        $hit = -1
        for ($i = $sec + 1; $i -lt $lines.Count -and -not $lines[$i].Trim().StartsWith('['); $i++) {
            if ($lines[$i] -match '^\s*DebugNoLoad\s*=') { $hit = $i; break }
        }
        if ($hit -ge 0) {
            if ($lines[$hit].TrimEnd("`r") -match ('^\s*DebugNoLoad\s*=\s*' + [regex]::Escape($value) + '\s*$')) {
                return [pscustomobject]@{ Changed = $false; Encoding = $ini.Name }
            }
            $end = if ($lines[$hit].EndsWith("`r")) { "`r" } else { '' }
            $lines[$hit] = "$new$end"
        } elseif ($sec -eq $lines.Count - 1) {
            # Abschnittskopf ist die letzte Zeile ohne Zeilenende
            $lines[$sec] += $cr
            $lines.Add($new)
        } else {
            $end = if ($lines[$sec].EndsWith("`r")) { "`r" } else { '' }
            $lines.Insert($sec + 1, "$new$end")
        }
    }

    $body = $ini.Encoding.GetBytes(($lines -join "`n"))
    $all = New-Object byte[] ($ini.Bom + $body.Length)
    [Array]::Copy($ini.Bytes, 0, $all, 0, $ini.Bom)
    [Array]::Copy($body, 0, $all, $ini.Bom, $body.Length)
    [IO.File]::WriteAllBytes($path, $all)
    [pscustomobject]@{ Changed = $true; Encoding = $ini.Name }
}

# Prueft, ob im (ersten) Abschnitt [VAS5054] die erste DebugNoLoad-Zeile den Wert <value> hat
function Test-IniDebugNoLoad([string]$path, [string]$value) {
    $ini = Read-IniText $path
    $inSec = $false
    foreach ($l in $ini.Text.Split([char]10)) {
        $t = $l.Trim()
        if ($t.StartsWith('[')) { if ($inSec) { break }; $inSec = ($t -ieq '[VAS5054]'); continue }
        if ($inSec -and $t -match '^DebugNoLoad\s*=\s*(.*?)\s*$') { return ($Matches[1] -eq $value) }
    }
    return $false
}

# ---------------------------------------------------------------- Registry
function Get-FunctionLibrary {
    if (-not (Test-Path $regKey)) { return $null }
    (Get-ItemProperty -Path $regKey -ErrorAction SilentlyContinue).FunctionLibrary
}

# ---------------------------------------------------------------- Bindung
# bind: je gebundenem Geraet eine Zeile "BOUND <InstanceId>"; Rueckgabe 0 OK, 1 Fehler, 2 kein Geraet, 3 Neustart noetig
function Invoke-BindAndRecord([bool]$record) {
    $r = Invoke-Native $bindExe @('bind')
    # Instanzen zuerst festhalten, auch bei Fehler (dann nimmt die Ruecknahme sie wieder zurueck)
    foreach ($l in $r.Lines) {
        if ($l -match '^\s*BOUND\s+(\S.*?)\s*$') {
            $id = $Matches[1]
            if (-not $record) { Write-Log "Hinweis: keine Zustandsdatei (Altinstallation), Instanz nicht gespeichert: $id"; continue }
            if (@($script:steps | Where-Object { $_.Type -eq 'bind' -and $_.InstanceId -eq $id }).Count -eq 0) {
                Add-Step ([pscustomobject]@{ Type = 'bind'; InstanceId = $id })
                Write-Log "Instanz gespeichert: $id"
            }
        }
    }
    switch ($r.Rc) {
        0 { Write-Log 'WinUSB-Bindung: OK' }
        2 { Write-Log 'VCI nicht angeschlossen - nach dem Anstecken im Startmenue "VAS5054A verbinden" ausfuehren' }
        3 { Write-Log 'WinUSB-Bindung: Neustart von Windows noetig' }
        default { throw "WinUSB-Bindung fehlgeschlagen, Rueckgabe $($r.Rc)" }
    }
}

# unbind <InstanceId>: Rueckgabe 0 OK, 1 Fehler, 2 Instanz nicht gefunden, 4 Instanz gehoert nicht zu uns
# Rueckgabe $true = Schritt erledigt (aus der Zustandsdatei streichen), $false = bleibt fuer einen neuen Versuch
function Undo-Bind([string]$id) {
    $r = Invoke-Native $bindExe @('unbind', $id)
    switch ($r.Rc) {
        0 { Write-Log "WinUSB-Bindung geloest: $id"; return $true }
        2 { Write-Log "Hinweis: Instanz nicht mehr vorhanden: $id"; return $true }
        4 { Write-Log "Hinweis: Instanz gehoert nicht (mehr) zu diesem Paket, unveraendert: $id"; return $true }
        default { Write-Log "Hinweis: Loesen von $id fehlgeschlagen (Rueckgabe $($r.Rc))"; return $false }
    }
}

# ---------------------------------------------------------------- Install-Schritte
function Install-EdicUsb {
    $src  = Join-Path $here 'edicusb.dll'
    $ours = (Get-FileHash $src).Hash
    $step = Get-Step 'edicusb'
    $bak  = Join-Path $backup 'edicusb.dll'
    if ($step) { $bak = $step.Backup }
    elseif (Test-Path $bak) { Write-Log 'Vorhandene Sicherung der edicusb.dll wird verwendet' }
    elseif ((Get-FileHash $sysDll).Hash -ne $ours) { Copy-Item $sysDll $bak; Write-Log 'Original edicusb.dll gesichert' }
    else { Write-Log 'Warnung: SysWOW64 enthaelt bereits diese edicusb.dll, kein Original zum Sichern'; $bak = $null }

    try { Copy-Item $src $sysDll -Force }
    catch { if ($bak -and (Test-Path $bak)) { try { Copy-Item $bak $sysDll -Force } catch { } }; throw }
    if (-not $step) { Add-Step ([pscustomobject]@{ Type = 'edicusb'; Backup = $bak }) }
    if ((Get-FileHash $sysDll).Hash -ne $ours) { throw 'edicusb.dll: Pruefsumme nach dem Kopieren stimmt nicht' }
    Write-Log "edicusb.dll eingespielt ($ours)"
}

function Install-Vecom {
    $step = Get-Step 'vecomfw'
    $bak  = Join-Path $backup 'vecomfw.ini'
    if ($step) { $bak = $step.Backup }
    elseif (Test-Path $bak) { Write-Log 'Vorhandene Sicherung der vecomfw.ini wird verwendet' }
    else { Copy-Item $vecom $bak; Write-Log 'Original vecomfw.ini gesichert' }

    try { $res = Set-IniDebugNoLoad $vecom '3' }
    catch { if ($bak -and (Test-Path $bak)) { try { Copy-Item $bak $vecom -Force } catch { } }; throw }
    if (-not $step) { Add-Step ([pscustomobject]@{ Type = 'vecomfw'; Backup = $bak }) }
    if (-not (Test-IniDebugNoLoad $vecom '3')) { throw 'vecomfw.ini: [VAS5054] DebugNoLoad=3 nach dem Schreiben nicht nachweisbar' }
    if ($res.Changed) { Write-Log "vecomfw.ini: [VAS5054] DebugNoLoad=3 gesetzt (kein Firmware-Flash der VCI, Kodierung $($res.Encoding))" }
    else { Write-Log 'vecomfw.ini: [VAS5054] DebugNoLoad=3 war bereits gesetzt' }
}

function Install-Registry {
    $step    = Get-Step 'registry'
    $cur     = Get-FunctionLibrary
    $foreign = (Test-Path $regKey) -and ($cur -ne $ourLib)
    $export  = $null
    if ($foreign) {
        if ($step -and $step.Export) {
            Write-Log "Warnung: J2534-Eintrag zeigt auf $cur, eine fruehere Sicherung existiert bereits - wird ueberschrieben"
        } else {
            $r = Invoke-Native 'reg.exe' @('export', $regKeyExe, $regBak, '/reg:64', '/y')
            if ($r.Rc -ne 0 -or -not (Test-Path $regBak)) { throw "Sicherung des vorhandenen J2534-Eintrags fehlgeschlagen (reg.exe Rueckgabe $($r.Rc))" }
            $export = $regBak
            Write-Log "Vorhandener J2534-Eintrag (FunctionLibrary=$cur) gesichert: $regBak"
        }
    }
    # Schritt vor dem Schreiben festhalten: die Ruecknahme (Schluessel loeschen, ggf. Sicherung importieren)
    # ist in jedem Zwischenzustand richtig
    if (-not $step) { Add-Step ([pscustomobject]@{ Type = 'registry'; Export = $export }) }
    elseif ($export) { $step.Export = $export; Save-State }
    if ($foreign) { Remove-Item $regKey -Recurse -Force }

    if (-not (Test-Path $regKey)) { New-Item -Path $regKey -Force | Out-Null }
    $s = [ordered]@{ Vendor = 'Softing VAS5054A'; Name = 'VAS5054A'; FunctionLibrary = $ourLib }
    foreach ($k in $s.Keys) { New-ItemProperty -Path $regKey -Name $k -Value $s[$k] -PropertyType String -Force | Out-Null }
    $d = [ordered]@{ CAN = 1; ISO15765 = 1; ISO9141 = 0; ISO14230 = 0; J1850PWM = 0; J1850VPW = 0; SCI_A_ENGINE = 0; SCI_B_ENGINE = 0; SCI_A_TRANS = 0; SCI_B_TRANS = 0 }
    foreach ($k in $d.Keys) { New-ItemProperty -Path $regKey -Name $k -Value $d[$k] -PropertyType DWord -Force | Out-Null }
    if ((Get-FunctionLibrary) -ne $ourLib) { throw 'J2534-Registrierung: FunctionLibrary nach dem Schreiben falsch' }
    Write-Log "J2534 registriert: $regKey"
}

# ---------------------------------------------------------------- Ruecknahme
# Nimmt einen protokollierten Schritt zurueck. $true = erledigt, $false = fehlgeschlagen (bleibt in der Zustandsdatei)
function Undo-Step($s) {
    switch ($s.Type) {
        'bind' { return (Undo-Bind $s.InstanceId) }
        'registry' {
            $cur = Get-FunctionLibrary
            if ($cur -and $cur -ne $ourLib) {
                Write-Log "Hinweis: J2534-Eintrag zeigt inzwischen auf $cur - bleibt unveraendert"
                if ($s.Export) { Remove-Item $s.Export -Force -ErrorAction SilentlyContinue }
                return $true
            }
            if (Test-Path $regKey) { Remove-Item $regKey -Recurse -Force }
            if (-not $s.Export) { Write-Log 'J2534-Registrierung entfernt'; return $true }
            if (-not (Test-Path $s.Export)) { Write-Log "Warnung: Sicherung $($s.Export) fehlt, vorheriger J2534-Eintrag nicht wiederherstellbar"; return $true }
            $r = Invoke-Native 'reg.exe' @('import', $s.Export, '/reg:64')
            if ($r.Rc -ne 0) { Write-Log "Hinweis: reg.exe import fehlgeschlagen (Rueckgabe $($r.Rc)), Sicherung bleibt: $($s.Export)"; return $false }
            Remove-Item $s.Export -Force
            Write-Log 'J2534-Registrierung entfernt, vorheriger Eintrag wiederhergestellt'
            return $true
        }
        'vecomfw' {
            if (-not $s.Backup -or -not (Test-Path $s.Backup)) { Write-Log 'Warnung: Sicherung der vecomfw.ini fehlt, DebugNoLoad bleibt gesetzt'; return $true }
            if (-not (Test-Path (Split-Path $vecom))) { Write-Log 'Hinweis: Softing VeCom-Ordner nicht mehr vorhanden, vecomfw.ini nicht zurueckgespielt'; Remove-Item $s.Backup -Force; return $true }
            Copy-Item $s.Backup $vecom -Force; Remove-Item $s.Backup -Force
            Write-Log 'vecomfw.ini wiederhergestellt'
            return $true
        }
        'edicusb' {
            if (-not $s.Backup -or -not (Test-Path $s.Backup)) { Write-Log 'Warnung: Original edicusb.dll nicht gesichert, Ersatz bleibt in SysWOW64'; return $true }
            if (-not (Test-Path $sysDll)) { Write-Log 'Hinweis: SysWOW64\edicusb.dll nicht mehr vorhanden (Softing deinstalliert?), nicht zurueckgespielt'; Remove-Item $s.Backup -Force; return $true }
            Copy-Item $s.Backup $sysDll -Force; Remove-Item $s.Backup -Force
            Write-Log 'Original edicusb.dll wiederhergestellt'
            return $true
        }
        default { Write-Log "Hinweis: unbekannter Schritt '$($s.Type)' uebersprungen"; return $true }
    }
}

# Alle protokollierten Schritte in umgekehrter Reihenfolge zuruecknehmen; liefert die Zahl der Fehlschlaege
function Undo-Steps {
    $fail = 0
    for ($i = $script:steps.Count - 1; $i -ge 0; $i--) {
        $s = $script:steps[$i]
        $ok = $false
        try { $ok = [bool](Undo-Step $s) } catch { Write-Log "Hinweis: Ruecknahme '$($s.Type)' fehlgeschlagen: $($_.Exception.Message)" }
        if ($ok) { $script:steps.RemoveAt($i); Save-State } else { $fail++ }
    }
    if ($script:steps.Count -eq 0) { Remove-Item $backup -Recurse -Force -ErrorAction SilentlyContinue }
    return $fail
}

# Altverfahren fuer Installationen ohne Zustandsdatei (1.0.0)
function Invoke-LegacyRemove {
    Write-Log 'Keine Zustandsdatei (Installation 1.0.0) - Ruecknahme ueber die Sicherungen'
    $fail = 0
    $ids = @()
    try { $ids = @(Get-PnpDevice -InstanceId $usbIdMask -ErrorAction Stop | ForEach-Object { $_.InstanceId }) }
    catch { Write-Log 'Keine VAS5054A-Geraeteinstanz gefunden' }
    foreach ($id in $ids) {
        try { if (-not (Undo-Bind $id)) { $fail++ } } catch { Write-Log "Hinweis: $($_.Exception.Message)"; $fail++ }
    }
    try {
        $cur = Get-FunctionLibrary
        if ($cur -and (Split-Path $cur -Leaf) -eq 'vas5054a_j2534.dll') { Remove-Item $regKey -Recurse -Force; Write-Log 'J2534-Registrierung entfernt' }
        elseif (Test-Path $regKey) { Write-Log "Hinweis: J2534-Eintrag zeigt auf $cur - bleibt unveraendert" }
    } catch { Write-Log "Hinweis: $($_.Exception.Message)"; $fail++ }
    try { if (Test-Path "$backup\vecomfw.ini") { Copy-Item "$backup\vecomfw.ini" $vecom -Force; Write-Log 'vecomfw.ini wiederhergestellt' } }
    catch { Write-Log "Hinweis: $($_.Exception.Message)"; $fail++ }
    try { if (Test-Path "$backup\edicusb.dll") { Copy-Item "$backup\edicusb.dll" $sysDll -Force; Write-Log 'Original edicusb.dll wiederhergestellt' } }
    catch { Write-Log "Hinweis: $($_.Exception.Message)"; $fail++ }
    if ($fail -eq 0) { Remove-Item $backup -Recurse -Force -ErrorAction SilentlyContinue }
    return $fail
}

# ---------------------------------------------------------------- Ablauf
Write-Log "=== $Action, Quelle $here"

if ($Action -eq 'Bind') {
    try {
        $haveState = Read-State
        Invoke-BindAndRecord $haveState
        exit 0
    } catch { Write-ErrorLog $_; exit 1 }
}

if ($Action -eq 'Install') {
    # Voraussetzung: Softing D-PDU API 1.20.042 aus dem signierten Softing-Setup
    if (-not (Test-Path $pduDll) -or -not (Test-Path $vecom) -or -not (Test-Path $sysDll)) {
        Write-Log 'FEHLER: Softing D-PDU API 1.20.042 nicht gefunden. Bitte zuerst das signierte Softing-Setup installieren. Nichts veraendert.'
        exit 1
    }
    try { [void](Read-State) }
    catch { Write-ErrorLog $_; Write-Log "FEHLER: Zustandsdatei $stateFile unlesbar - Installation abgebrochen, nichts veraendert"; exit 1 }
    if ($script:steps.Count -gt 0) { Write-Log "Vorhandene Installation: $($script:steps.Count) Schritt(e) in der Zustandsdatei" }

    try {
        New-Item -ItemType Directory -Force $backup | Out-Null

        # 1. edicusb.dll: Original einmalig sichern, dann ersetzen
        Install-EdicUsb

        # 2. vecomfw.ini: Original einmalig sichern, DebugNoLoad=3
        Install-Vecom

        # 3. Paartabelle (Installer-Zielordner): Logdatei auf einen fuer alle Benutzer schreibbaren Ort setzen
        $ini = Join-Path $here 'vas5054a_j2534_pairs.ini'
        (Get-Content $ini | Where-Object { $_ -notmatch '^LogFile=' }) + "LogFile=$shimLog" | Set-Content $ini -Encoding ASCII

        # 4. J2534-Registrierung (32-Bit-Registry, J2534 04.04)
        Install-Registry

        # 5. VCI an WinUSB binden (falls angeschlossen)
        Invoke-BindAndRecord $true

        Write-Log '=== Installation fertig'
        exit 0
    } catch {
        Write-ErrorLog $_
        Write-Log "Nehme $($script:steps.Count) protokollierte Aenderung(en) in umgekehrter Reihenfolge zurueck"
        $fail = Undo-Steps
        if ($fail -eq 0) { Write-Log '=== Installation fehlgeschlagen, alle Aenderungen zurueckgenommen' }
        else { Write-Log "=== Installation fehlgeschlagen, $fail Aenderung(en) NICHT zurueckgenommen (siehe oben), Zustand: $stateFile" }
        exit 1
    }
}

if ($Action -eq 'Remove') {
    try {
        $haveState = $false
        try { $haveState = Read-State }
        catch { Write-ErrorLog $_; Write-Log 'Zustandsdatei unlesbar - Ruecknahme ueber die Sicherungen' }
        if ($haveState) { $fail = Undo-Steps } else { $fail = Invoke-LegacyRemove }
        if ($fail -eq 0) { Write-Log '=== Entfernen fertig'; exit 0 }
        Write-Log "=== Entfernen mit $fail offenem Schritt/offenen Schritten beendet (siehe oben)"
        exit 1
    } catch { Write-ErrorLog $_; exit 1 }
}
