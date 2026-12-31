# vas5054a_setup.ps1 - richtet den VAS5054A fuer J2534-Diagnosesoftware unter Windows 11 x64 mit HVCI ein bzw. baut alles zurueck.
# Wird vom Inno-Setup-Installer aufgerufen, laeuft aber auch allein (als Administrator):
#   powershell -ExecutionPolicy Bypass -File vas5054a_setup.ps1 -Action Install|Remove|Bind
# Alle Dateien werden neben diesem Skript erwartet. Protokoll: %ProgramData%\VAS5054A_J2534\setup.log
#
# Rueckgabe:
#   0 = OK
#   1 = Fehler. Install: die Aenderungen dieses Laufs wurden zurueckgenommen, eine vorhandene Installation bleibt.
#       Remove: mindestens ein Schritt ist offen und in der Zustandsdatei vermerkt.
#   2 = eingerichtet, aber keine VCI angeschlossen (Bind spaeter nachholen)
#   3 = OK, Windows-Neustart noetig
#   4 = Install fehlgeschlagen und Ruecknahme unvollstaendig
#   5 = eingerichtet, aber die Treiberbindung ist fehlgeschlagen (Bind wiederholen)
#
# Was Install veraendert (und Remove zuruecknimmt):
#   1. Softing vecomfw.ini [VAS5054] DebugNoLoad=3 -> kein Firmware-Flash der VCI (nur diese eine Zeile)
#   2. C:\Windows\SysWOW64\edicusb.dll  -> WinUSB-Ersatz (Original wird gesichert)
#   3. J2534-DLL + INI nach "C:\Program Files (x86)\VAS5054A_J2534" (Installer-Zielordner)
#   4. Registry HKLM\SOFTWARE\WOW6432Node\PassThruSupport.04.04\VAS5054A
#      (ein vorhandener fremder Eintrag wird vorher mit reg.exe exportiert und bei Remove wieder importiert)
#   5. VCI (USB 077E:0220) an den Windows-eigenen WinUSB-Treiber binden (winusb.inf von Microsoft)
# Keine Datei der Diagnosesoftware oder der VW D-PDU API wird veraendert.
#
# Regeln:
#   - DebugNoLoad=3 bleibt gesetzt, solange der WinUSB-Ersatz in SysWOW64 liegt. Bind verlangt beides.
#   - Sicherungen werden einzeln und erst nach geprueftem Zurueckspielen geloescht.
#   - %ProgramData%\VAS5054A_J2534 ist nur fuer Administratoren und SYSTEM schreibbar. Sicherungen haben feste
#     Namen; aus der Zustandsdatei werden keine Pfade uebernommen.
#   - Zustandsdatei state.json: vermerkte Schritte. Fehlt sie oder ist sie unlesbar, werden die Schritte aus den
#     Sicherungen und dem Systemzustand abgeleitet (Installation 1.0.0).
#
# SPDX-License-Identifier: GPL-3.0-only
param([ValidateSet('Install', 'Remove', 'Bind')][string]$Action = 'Install')
$ErrorActionPreference = 'Stop'

$here      = $PSScriptRoot
$data      = Join-Path $env:ProgramData 'VAS5054A_J2534'
$backup    = Join-Path $data 'backup'
$stateFile = Join-Path $data 'state.json'
$log       = Join-Path $data 'setup.log'
$sysDll    = Join-Path $env:SystemRoot 'SysWOW64\edicusb.dll'
$softing   = Join-Path ${env:ProgramFiles(x86)} 'Softing\D-PDU API\1.20.042'
$pduDll    = Join-Path $softing 'vecom\PDUAPI_SoftingAG_1.20.042.dll'
$vecom     = Join-Path $softing 'VeCom\vecomfw.ini'
$regKey    = 'HKLM:\SOFTWARE\WOW6432Node\PassThruSupport.04.04\VAS5054A'
# Schreibweise fuer reg.exe: expliziter WOW6432Node-Pfad + /reg:64 ist eindeutig, egal ob 32- oder 64-Bit-PowerShell
$regKeyExe = 'HKLM\SOFTWARE\WOW6432Node\PassThruSupport.04.04\VAS5054A'
$bakDll    = Join-Path $backup 'edicusb.dll'
$bakIni    = Join-Path $backup 'vecomfw.ini'
$regBak    = Join-Path $backup 'passthru_vas5054a.reg'
$ourDll    = Join-Path $here 'edicusb.dll'
$ourLib    = Join-Path $here 'vas5054a_j2534.dll'
$shimLog   = 'C:\Users\Public\Documents\vas5054a_j2534.log'
$bindExe   = Join-Path $here 'vas5054a_winusb_bind.exe'
$ifaceGuid = '{f7695c56-cf80-4f7e-94fd-758af31bfb97}'
# edicusb.dll 4.3.0.4 aus dem Softing-Setup der D-PDU API 1.20.042
$knownDll  = 'B863A5FC8A25C90FA690AF418F7C374C203383244BC21F00EBC83EE11165634A'
$sidAdmin  = 'S-1-5-32-544'
$sidSystem = 'S-1-5-18'
$sidUsers  = 'S-1-5-32-545'

function Write-Log([string]$m) { $l = '{0:yyyy-MM-dd HH:mm:ss}  {1}' -f (Get-Date), $m; Add-Content $log $l; Write-Host $l }

# Fehlertext mit Skriptzeile ins Protokoll
function Write-ErrorLog($e) {
    $ii = $e.InvocationInfo
    $code = if ($ii -and $ii.Line) { $ii.Line.Trim() } else { '' }
    Write-Log ('FEHLER: {0} (Zeile {1}: {2})' -f $e.Exception.Message, $ii.ScriptLineNumber, $code)
}

# ---------------------------------------------------------------- geschuetzter Datenordner
function New-DataAcl([bool]$withUsers) {
    $sd = New-Object System.Security.AccessControl.DirectorySecurity
    $sd.SetAccessRuleProtection($true, $false)
    $rules = @(@($sidAdmin, 'FullControl'), @($sidSystem, 'FullControl'))
    if ($withUsers) { $rules += , @($sidUsers, 'ReadAndExecute') }
    foreach ($r in $rules) {
        $sid = New-Object System.Security.Principal.SecurityIdentifier $r[0]
        $sd.AddAccessRule((New-Object System.Security.AccessControl.FileSystemAccessRule $sid, $r[1], 'ContainerInherit, ObjectInherit', 'None', 'Allow'))
    }
    return $sd
}

# Geschuetzt = Besitzer Administratoren/SYSTEM, keine Vererbung, schreiben nur Administratoren und SYSTEM,
# Leserecht fuer Benutzer vorhanden. Das Leserecht wird erst als letzter Schritt vergeben: fehlt es, wurde ein
# frueherer Lauf vorzeitig beendet und der Inhalt gilt weiter als ungeprueft.
function Test-DataAcl([string]$path) {
    $a = Get-Acl -LiteralPath $path
    if (@($sidAdmin, $sidSystem) -notcontains $a.GetOwner([Security.Principal.SecurityIdentifier]).Value) { return $false }
    if ($path -eq $data -and -not $a.AreAccessRulesProtected) { return $false }
    $read = $false
    foreach ($rule in $a.GetAccessRules($true, $true, [Security.Principal.SecurityIdentifier])) {
        $who = $rule.IdentityReference.Value
        if (@($sidAdmin, $sidSystem) -contains $who) { continue }
        if (([int]$rule.FileSystemRights -band -bnot [int][Security.AccessControl.FileSystemRights]'ReadAndExecute, Synchronize') -ne 0) { return $false }
        if ($who -eq $sidUsers) { $read = $true }
    }
    return $read
}

# Legt den Datenordner an bzw. stellt seine Rechte her. Liefert einen Hinweistext, wenn vorhandener Inhalt
# ungeschuetzt war: die Zustandsdatei wird dann verworfen (die Schritte werden neu abgeleitet), eine
# Registry-Sicherung beiseitegelegt und die uebrigen Sicherungen als neue Dateien angelegt, damit niemand
# mehr ueber ein vorher geoeffnetes Handle hineinschreibt. Geprueft werden sie vor der Verwendung.
function Protect-DataDir {
    $icacls = Join-Path $env:SystemRoot 'System32\icacls.exe'
    if (-not (Test-Path -LiteralPath $data)) { [void][IO.Directory]::CreateDirectory($data, (New-DataAcl $false)) }
    $item = Get-Item -LiteralPath $data -Force
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "$data ist kein normaler Ordner" }
    if (Test-DataAcl $data) { return $null }

    # icacls setzt den Besitzer auch dann, wenn die vorhandenen Rechte Administratoren aussperren
    & $icacls $data /setowner "*$sidAdmin" /Q | Out-Null
    [IO.Directory]::SetAccessControl($data, (New-DataAcl $false))

    # Ab hier kann niemand sonst etwas anlegen. Keine Verknuepfungen auf andere Orte zulassen
    $todo = New-Object System.Collections.Stack
    $todo.Push($data)
    $count = 0
    while ($todo.Count) {
        foreach ($c in @(Get-ChildItem -LiteralPath $todo.Pop() -Force)) {
            $count++
            if ($c.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Verknuepfung im Datenordner nicht erlaubt, bitte entfernen: $($c.FullName)" }
            if ($c.PSIsContainer) { $todo.Push($c.FullName) }
        }
    }
    if ($count) {
        & $icacls "$data\*" /setowner "*$sidAdmin" /T /L /Q | Out-Null
        & $icacls "$data\*" /reset /T /L /Q | Out-Null
        if (Test-Path -LiteralPath $stateFile) { [IO.File]::Delete($stateFile) }
        if (Test-Path -LiteralPath $regBak) { Move-Item -LiteralPath $regBak "$regBak.ungeprueft" -Force }
        foreach ($f in $bakDll, $bakIni) {
            if (-not (Test-Path -LiteralPath $f)) { continue }
            $tmp = '{0}.{1}' -f $f, [Guid]::NewGuid().ToString('N')
            [IO.File]::Copy($f, $tmp)
            [IO.File]::Delete($f)
            [IO.File]::Move($tmp, $f)
        }
    }
    [IO.Directory]::SetAccessControl($data, (New-DataAcl $true))
    foreach ($p in @($data) + @(Get-ChildItem -LiteralPath $data -Recurse -Force | ForEach-Object { $_.FullName })) {
        if (-not (Test-DataAcl $p)) {
            [IO.Directory]::SetAccessControl($data, (New-DataAcl $false))
            throw "Rechte nicht wie erwartet: $p"
        }
    }
    if ($count) { return 'Datenordner war nicht geschuetzt: Rechte gesetzt, Zustandsdatei verworfen, Sicherungen werden vor Verwendung geprueft' }
    return $null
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
$regExe = Join-Path $env:SystemRoot 'System32\reg.exe'

# ---------------------------------------------------------------- edicusb.dll erkennen
# Eigene DLL (jede Version): enthaelt den Text der Startmeldung
function Test-OurDll([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return $false }
    [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($path)).Contains('edicusb_winusb geladen')
}

# Ersetzt SysWOW64\edicusb.dll in einem Schritt: erst vollstaendig daneben schreiben und pruefen, dann tauschen.
# Ist die DLL geladen, scheitert der Tausch und die vorhandene Datei bleibt, wie sie ist.
function Set-SysDll([string]$source) {
    $h = (Get-FileHash -LiteralPath $source).Hash
    $tmp = "$sysDll.vas5054a_neu"
    try {
        Copy-Item -LiteralPath $source $tmp -Force
        if ((Get-FileHash -LiteralPath $tmp).Hash -ne $h) { throw 'edicusb.dll: Pruefsumme nach dem Kopieren stimmt nicht' }
        try { [IO.File]::Replace($tmp, $sysDll, [NullString]::Value) }
        catch { throw "SysWOW64\edicusb.dll laesst sich nicht ersetzen. Laeuft noch Diagnosesoftware? ($($_.Exception.Message))" }
    } finally { Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue }
    if ((Get-FileHash -LiteralPath $sysDll).Hash -ne $h) { throw 'edicusb.dll: Pruefsumme nach dem Ersetzen stimmt nicht' }
    return $h
}

# Unveraenderte, von Softing signierte Datei. Das Zertifikat ist abgelaufen und die Datei hat keinen Zeitstempel,
# deshalb zaehlt die Gueltigkeitsdauer nicht. Ein veraenderter Inhalt ergibt HashMismatch und faellt durch.
function Test-SoftingSignature([string]$path) {
    $s = Get-AuthenticodeSignature -LiteralPath $path
    if (@('Valid', 'UnknownError') -notcontains "$($s.Status)" -or -not $s.SignerCertificate) { return $false }
    if ($s.SignerCertificate.Subject -notmatch '(^|, )O=Softing AG(,|$)') { return $false }
    $c = New-Object System.Security.Cryptography.X509Certificates.X509Chain
    $c.ChainPolicy.RevocationMode = 'NoCheck'
    $c.ChainPolicy.VerificationFlags = 'IgnoreNotTimeValid'
    return $c.Build($s.SignerCertificate)
}

# Darf die Sicherung nach SysWOW64 zurueck? Bekannte Datei, Softing-Signatur oder von diesem Skript selbst gesichert
function Test-BackupDll {
    if (-not (Test-Path -LiteralPath $bakDll) -or (Test-OurDll $bakDll)) { return $false }
    $h = (Get-FileHash -LiteralPath $bakDll).Hash
    if ($h -eq $knownDll) { return $true }
    $step = Get-Step 'edicusb'
    if ($step -and $step.Sha256 -and $step.Sha256 -eq $h) { return $true }
    return (Test-SoftingSignature $bakDll)
}

# ---------------------------------------------------------------- Zustandsdatei
$script:steps    = New-Object System.Collections.ArrayList   # alle vermerkten Schritte
$script:runSteps = New-Object System.Collections.ArrayList   # davon in diesem Lauf neu
$script:reboot   = $false

# Nur bekannte Schritte und gepruefte Werte uebernehmen, keine Pfade
function ConvertTo-Step($s) {
    switch ("$($s.Type)") {
        'vecomfw'  { return [pscustomobject]@{ Type = 'vecomfw' } }
        'edicusb'  { return [pscustomobject]@{ Type = 'edicusb'; Sha256 = $(if ("$($s.Sha256)" -match '^[0-9A-Fa-f]{64}$') { "$($s.Sha256)" } else { $null }) } }
        'registry' { return [pscustomobject]@{ Type = 'registry'; Export = [bool]$s.Export } }
        'bind'     { if ("$($s.InstanceId)" -match '^USB\\VID_077E&PID_0220\\[^\\"\s]+$') { return [pscustomobject]@{ Type = 'bind'; InstanceId = "$($s.InstanceId)" } } }
    }
    return $null
}

function Read-State {
    $script:steps.Clear(); $script:runSteps.Clear()
    if (Test-Path -LiteralPath $stateFile) {
        try {
            $o = [IO.File]::ReadAllText($stateFile) | ConvertFrom-Json
            foreach ($s in @($o.Steps)) { $n = if ($null -ne $s) { ConvertTo-Step $s }; if ($n) { [void]$script:steps.Add($n) } }
        } catch { Write-Log "Zustandsdatei unlesbar: $($_.Exception.Message)"; $script:steps.Clear() }
        if ($script:steps.Count -eq 0) {
            Move-Item -LiteralPath $stateFile "$stateFile.defekt" -Force
            Write-Log "Zustandsdatei ohne gueltige Schritte, umbenannt in $stateFile.defekt"
        }
    }
    if ($script:steps.Count -eq 0) { Import-DerivedSteps }
}

# Schritte ohne Zustandsdatei ableiten (Installation 1.0.0 oder verlorene Zustandsdatei)
function Import-DerivedSteps {
    if (Test-Path -LiteralPath $bakIni) { [void]$script:steps.Add([pscustomobject]@{ Type = 'vecomfw' }) }
    if ((Test-Path -LiteralPath $bakDll) -or (Test-OurDll $sysDll)) { [void]$script:steps.Add([pscustomobject]@{ Type = 'edicusb'; Sha256 = $null }) }
    if ((Get-FunctionLibrary) -eq $ourLib) { [void]$script:steps.Add([pscustomobject]@{ Type = 'registry'; Export = (Test-Path -LiteralPath $regBak) }) }
    if ($script:steps.Count -eq 0) { return }
    # nur Instanzen, die am WinUSB-Treiber haengen und die Interface-GUID dieses Projekts tragen
    $id = $null; $svc = ''
    foreach ($l in (Invoke-Native $bindExe @('status')).Lines) {
        if ($l -match '^Geraet\s+(\S.*?)\s*$') { $id = $Matches[1]; $svc = '' }
        elseif ($l -match '^Dienst\s+(\S*)') { $svc = $Matches[1] }
        elseif ($id -and $svc -eq 'WinUSB' -and $l -match '^GUID\s+(\S+)' -and $Matches[1] -eq $ifaceGuid) {
            $n = ConvertTo-Step ([pscustomobject]@{ Type = 'bind'; InstanceId = $id })
            if ($n) { [void]$script:steps.Add($n) }
        }
    }
    Save-State
    Write-Log "Vorhandene Installation ohne Zustandsdatei erkannt: $(@($script:steps | ForEach-Object { $_.Type }) -join ', ')"
}

function Save-State {
    if ($script:steps.Count -eq 0) { Remove-Item -LiteralPath $stateFile -Force -ErrorAction SilentlyContinue; return }
    $json = [pscustomobject]@{ Version = 2; Steps = @($script:steps) } | ConvertTo-Json -Depth 4
    # erst vollstaendig schreiben, dann ersetzen: ein Abbruch hinterlaesst keine halbe Datei
    [IO.File]::WriteAllText("$stateFile.neu", $json, (New-Object System.Text.UTF8Encoding $false))
    Move-Item -LiteralPath "$stateFile.neu" $stateFile -Force
}

function Get-Step([string]$type) { @($script:steps | Where-Object { $_.Type -eq $type }) | Select-Object -First 1 }
function Add-Step($step) { [void]$script:steps.Add($step); [void]$script:runSteps.Add($step); Save-State }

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

# Erste DebugNoLoad-Zeile im (ersten) Abschnitt [VAS5054], ohne Zeilenende; $null = nicht vorhanden
function Get-IniDebugNoLoad([string]$path) {
    $inSec = $false
    foreach ($l in (Read-IniText $path).Text.Split([char]10)) {
        $t = $l.Trim()
        if ($t.StartsWith('[')) { if ($inSec) { break }; $inSec = ($t -ieq '[VAS5054]'); continue }
        if ($inSec -and $t -match '^DebugNoLoad\s*=') { return $l.TrimEnd("`r") }
    }
    return $null
}

function Test-IniDebugNoLoad([string]$path, [string]$value) {
    if (-not (Test-Path -LiteralPath $path)) { return $false }
    return ("$(Get-IniDebugNoLoad $path)" -match ('^\s*DebugNoLoad\s*=\s*' + [regex]::Escape($value) + '\s*$'))
}

# Setzt in [VAS5054] die DebugNoLoad-Zeile auf den Text $line (ersetzt die erste vorhandene oder fuegt sie ein);
# $line = $null entfernt sie. Alle anderen Bytes bleiben gleich: Zeilen werden nur an LF getrennt, ein CR bleibt
# Teil seiner Zeile. Neue Zeilen bekommen das Zeilenende der Datei (CRLF, wenn CRLF vorkommt oder gar kein LF).
function Set-IniDebugNoLoad([string]$path, $line) {
    $ini = Read-IniText $path
    $text = $ini.Text
    $cr = if ($text.Contains("`r`n") -or -not $text.Contains("`n")) { "`r" } else { '' }
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.AddRange([string[]]$text.Split([char]10))

    $sec = -1; $hit = -1
    for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i].Trim() -ieq '[VAS5054]') { $sec = $i; break } }
    if ($sec -ge 0) {
        for ($i = $sec + 1; $i -lt $lines.Count -and -not $lines[$i].Trim().StartsWith('['); $i++) {
            if ($lines[$i] -match '^\s*DebugNoLoad\s*=') { $hit = $i; break }
        }
    }
    if ($hit -ge 0) {
        if ($null -eq $line) { $lines.RemoveAt($hit) }
        else { $lines[$hit] = $line + $(if ($lines[$hit].EndsWith("`r")) { "`r" } else { '' }) }
    } elseif ($null -eq $line) {
        return
    } elseif ($sec -lt 0) {
        # Abschnitt fehlt: am Dateiende anhaengen
        $last = $lines.Count - 1
        if ($lines[$last] -ne '') { $lines[$last] += $cr; $lines.Add('') }
        $lines.Insert($lines.Count - 1, "[VAS5054]$cr")
        $lines.Insert($lines.Count - 1, "$line$cr")
    } elseif ($sec -eq $lines.Count - 1) {
        # Abschnittskopf ist die letzte Zeile ohne Zeilenende
        $lines[$sec] += $cr
        $lines.Add($line)
    } else {
        $lines.Insert($sec + 1, $line + $(if ($lines[$sec].EndsWith("`r")) { "`r" } else { '' }))
    }

    $body = $ini.Encoding.GetBytes(($lines -join "`n"))
    $all = New-Object byte[] ($ini.Bom + $body.Length)
    [Array]::Copy($ini.Bytes, 0, $all, 0, $ini.Bom)
    [Array]::Copy($body, 0, $all, $ini.Bom, $body.Length)
    [IO.File]::WriteAllBytes($path, $all)
}

# ---------------------------------------------------------------- Registry
function Get-FunctionLibrary {
    if (-not (Test-Path $regKey)) { return $null }
    (Get-ItemProperty -Path $regKey -ErrorAction SilentlyContinue).FunctionLibrary
}

# Die Sicherung darf nur den eigenen J2534-Schluessel (und Unterschluessel) enthalten
function Test-RegBackup {
    if (-not (Test-Path -LiteralPath $regBak)) { return $false }
    $heads = @([IO.File]::ReadAllLines($regBak) | Where-Object { $_ -match '^\s*\[' })
    if ($heads.Count -eq 0) { return $false }
    foreach ($h in $heads) { if ($h -notmatch '^\[HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\PassThruSupport\.04\.04\\VAS5054A(\\[^\]]+)?\]$') { return $false } }
    return $true
}

# ---------------------------------------------------------------- Bindung
# bind: je gebundenem Geraet eine Zeile "BOUND <InstanceId>"; Rueckgabe 0 OK, 1 Fehler, 2 kein Geraet, 3 Neustart noetig
# Liefert die Rueckgabe dieses Skripts (0, 2, 3, 5)
function Invoke-BindAndRecord {
    # Ohne Flash-Sperre darf die VCI nicht erreichbar werden: die D-PDU API wuerde sie bei abweichender Firmware flashen
    if (-not (Test-IniDebugNoLoad $vecom '3')) { throw "vecomfw.ini: [VAS5054] DebugNoLoad=3 fehlt - Bindung verweigert. Bitte das Setup erneut ausfuehren." }
    if (-not (Test-OurDll $sysDll)) { throw 'SysWOW64\edicusb.dll ist nicht der WinUSB-Ersatz - Bindung verweigert. Bitte das Setup erneut ausfuehren.' }
    $r = Invoke-Native $bindExe @('bind')
    foreach ($l in $r.Lines) {
        if ($l -match '^\s*BOUND\s+(\S.*?)\s*$') {
            $n = ConvertTo-Step ([pscustomobject]@{ Type = 'bind'; InstanceId = $Matches[1] })
            if ($n -and @($script:steps | Where-Object { $_.Type -eq 'bind' -and $_.InstanceId -eq $n.InstanceId }).Count -eq 0) { Add-Step $n }
        }
    }
    switch ($r.Rc) {
        0 { Write-Log 'WinUSB-Bindung: OK'; return 0 }
        2 { Write-Log 'VCI nicht angeschlossen - nach dem Anstecken im Startmenue "VAS5054A verbinden" ausfuehren'; return 2 }
        3 { Write-Log 'WinUSB-Bindung: Neustart von Windows noetig'; return 3 }
        default { Write-Log "WinUSB-Bindung fehlgeschlagen (Rueckgabe $($r.Rc)) - VCI neu anstecken und im Startmenue `"VAS5054A verbinden`" ausfuehren"; return 5 }
    }
}

# ---------------------------------------------------------------- Install-Schritte
function Install-Vecom {
    if (-not (Test-Path -LiteralPath $bakIni)) { Copy-Item -LiteralPath $vecom $bakIni; Write-Log 'Original vecomfw.ini gesichert' }
    if (-not (Get-Step 'vecomfw')) { Add-Step ([pscustomobject]@{ Type = 'vecomfw' }) }
    if (Test-IniDebugNoLoad $vecom '3') { Write-Log 'vecomfw.ini: [VAS5054] DebugNoLoad=3 ist gesetzt'; return }
    Set-IniDebugNoLoad $vecom 'DebugNoLoad=3'
    if (-not (Test-IniDebugNoLoad $vecom '3')) { throw 'vecomfw.ini: [VAS5054] DebugNoLoad=3 nach dem Schreiben nicht nachweisbar' }
    Write-Log 'vecomfw.ini: [VAS5054] DebugNoLoad=3 gesetzt (kein Firmware-Flash der VCI)'
}

function Install-EdicUsb {
    $ours = (Get-FileHash -LiteralPath $ourDll).Hash
    $step = Get-Step 'edicusb'
    if (-not (Test-OurDll $sysDll)) {
        # In SysWOW64 liegt das Original (Erstinstallation oder Softing-Setup zwischenzeitlich erneut gelaufen)
        $h = (Get-FileHash -LiteralPath $sysDll).Hash
        Copy-Item -LiteralPath $sysDll "$bakDll.neu" -Force
        if ((Get-FileHash -LiteralPath "$bakDll.neu").Hash -ne $h) { throw 'edicusb.dll: Sicherung stimmt nicht mit dem Original ueberein' }
        Move-Item -LiteralPath "$bakDll.neu" $bakDll -Force
        if ($step) { $step.Sha256 = $h; Save-State } else { Add-Step ([pscustomobject]@{ Type = 'edicusb'; Sha256 = $h }) }
        Write-Log "Original edicusb.dll gesichert ($h)"
    } elseif (-not (Test-BackupDll)) {
        throw 'In SysWOW64 liegt bereits der WinUSB-Ersatz, aber es gibt keine pruefbare Sicherung des Softing-Originals. Bitte das Softing-Setup der D-PDU API 1.20.042 reparieren oder neu installieren und danach dieses Setup erneut ausfuehren.'
    }
    if ((Get-FileHash -LiteralPath $sysDll).Hash -eq $ours) { Write-Log 'edicusb.dll ist bereits aktuell'; return }
    [void](Set-SysDll $ourDll)
    Write-Log "edicusb.dll eingespielt ($ours)"
}

function Install-Registry {
    $step    = Get-Step 'registry'
    $cur     = Get-FunctionLibrary
    $foreign = (Test-Path $regKey) -and ($cur -ne $ourLib)
    if ($foreign) {
        $r = Invoke-Native $regExe @('export', $regKeyExe, $regBak, '/reg:64', '/y')
        if ($r.Rc -ne 0 -or -not (Test-RegBackup)) { throw "Sicherung des vorhandenen J2534-Eintrags fehlgeschlagen (reg.exe Rueckgabe $($r.Rc))" }
        Write-Log "Vorhandener J2534-Eintrag (FunctionLibrary=$cur) gesichert: $regBak"
    }
    # Schritt vor dem Schreiben festhalten: die Ruecknahme (Schluessel loeschen, ggf. Sicherung importieren)
    # ist in jedem Zwischenzustand richtig
    if (-not $step) { Add-Step ([pscustomobject]@{ Type = 'registry'; Export = $foreign }) }
    elseif ($foreign) { $step.Export = $true; Save-State }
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
# Je Schritt: $true = erledigt, $false = offen (bleibt in der Zustandsdatei, Sicherung bleibt erhalten)
function Undo-Step($s) {
    switch ($s.Type) {
        'bind' {
            # unbind: 0 OK, 1 Fehler, 2 Instanz nicht gefunden, 3 OK mit Neustart, 4 Instanz gehoert nicht zu uns
            $r = Invoke-Native $bindExe @('unbind', $s.InstanceId)
            switch ($r.Rc) {
                0 { Write-Log "WinUSB-Bindung geloest: $($s.InstanceId)"; return $true }
                2 { Write-Log "Hinweis: Instanz nicht mehr vorhanden: $($s.InstanceId)"; return $true }
                3 { Write-Log "WinUSB-Bindung geloest, Neustart von Windows noetig: $($s.InstanceId)"; $script:reboot = $true; return $true }
                4 { Write-Log "Hinweis: Instanz gehoert nicht (mehr) zu diesem Paket, unveraendert: $($s.InstanceId)"; return $true }
                default { Write-Log "Hinweis: Loesen von $($s.InstanceId) fehlgeschlagen (Rueckgabe $($r.Rc))"; return $false }
            }
        }
        'registry' {
            $cur = Get-FunctionLibrary
            if ($cur -and $cur -ne $ourLib) {
                Write-Log "Hinweis: J2534-Eintrag zeigt inzwischen auf $cur - bleibt unveraendert"
                return $true
            }
            if ($s.Export -and -not (Test-RegBackup)) { Write-Log "Warnung: Sicherung $regBak fehlt oder ist ungueltig, vorheriger J2534-Eintrag nicht wiederherstellbar"; $s.Export = $false }
            if (Test-Path $regKey) { Remove-Item $regKey -Recurse -Force }
            if (-not $s.Export) { Write-Log 'J2534-Registrierung entfernt'; return $true }
            $r = Invoke-Native $regExe @('import', $regBak, '/reg:64')
            if ($r.Rc -ne 0) { Write-Log "Hinweis: reg.exe import fehlgeschlagen (Rueckgabe $($r.Rc)), Sicherung bleibt: $regBak"; return $false }
            Remove-Item -LiteralPath $regBak -Force
            Write-Log 'J2534-Registrierung entfernt, vorheriger Eintrag wiederhergestellt'
            return $true
        }
        'edicusb' {
            if (-not (Test-OurDll $sysDll)) {
                Write-Log 'SysWOW64\edicusb.dll ist nicht (mehr) der WinUSB-Ersatz - bleibt unveraendert'
                Remove-Item -LiteralPath $bakDll -Force -ErrorAction SilentlyContinue
                return $true
            }
            if (-not (Test-BackupDll)) { Write-Log 'Warnung: keine pruefbare Sicherung der edicusb.dll. Bitte das Softing-Setup der D-PDU API 1.20.042 reparieren, dann erneut entfernen.'; return $false }
            [void](Set-SysDll $bakDll)
            Remove-Item -LiteralPath $bakDll -Force
            Write-Log 'Original edicusb.dll wiederhergestellt'
            return $true
        }
        'vecomfw' {
            if (Test-OurDll $sysDll) { Write-Log 'vecomfw.ini: DebugNoLoad=3 bleibt gesetzt, solange der WinUSB-Ersatz in SysWOW64 liegt'; return $false }
            if (-not (Test-Path -LiteralPath $vecom)) { Write-Log 'Hinweis: vecomfw.ini nicht mehr vorhanden (Softing deinstalliert?)'; Remove-Item -LiteralPath $bakIni -Force -ErrorAction SilentlyContinue; return $true }
            if (-not (Test-Path -LiteralPath $bakIni)) { Write-Log 'Warnung: Sicherung der vecomfw.ini fehlt, DebugNoLoad bleibt gesetzt'; return $true }
            $old = Get-IniDebugNoLoad $bakIni
            Set-IniDebugNoLoad $vecom $old
            if ("$(Get-IniDebugNoLoad $vecom)" -cne "$old") { Write-Log 'Hinweis: vecomfw.ini nicht zurueckgesetzt, Sicherung bleibt'; return $false }
            Remove-Item -LiteralPath $bakIni -Force
            Write-Log 'vecomfw.ini: DebugNoLoad auf den urspruenglichen Wert zurueckgesetzt'
            return $true
        }
    }
    return $true
}

# Nimmt die uebergebenen Schritte zurueck; liefert die Zahl der offenen Schritte.
# Feste Reihenfolge: Geraet loesen, Registrierung, edicusb.dll und zuletzt die Flash-Sperre.
function Undo-Steps($list) {
    $open = 0
    foreach ($type in 'bind', 'registry', 'edicusb', 'vecomfw') {
        foreach ($s in @($list | Where-Object { $_.Type -eq $type })) {
            $ok = $false
            try { $ok = [bool](Undo-Step $s) } catch { Write-Log "Hinweis: Ruecknahme '$type' fehlgeschlagen: $($_.Exception.Message)" }
            if ($ok) { $script:steps.Remove($s); Save-State } else { $open++ }
        }
    }
    if ((Test-Path -LiteralPath $backup) -and @(Get-ChildItem -LiteralPath $backup -Force).Count -eq 0) { Remove-Item -LiteralPath $backup -Force }
    return $open
}

# ---------------------------------------------------------------- Ablauf
$id = New-Object Security.Principal.WindowsPrincipal ([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $id.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { Write-Host 'FEHLER: bitte als Administrator ausfuehren'; exit 1 }
try { $note = Protect-DataDir } catch { Write-Host "FEHLER: Datenordner nicht abgesichert: $($_.Exception.Message)"; exit 1 }
Write-Log "=== $Action, Quelle $here"
if ($note) { Write-Log $note }

if ($Action -eq 'Bind') {
    try {
        Read-State
        exit (Invoke-BindAndRecord)
    } catch { Write-ErrorLog $_; exit 1 }
}

if ($Action -eq 'Install') {
    # Voraussetzung: Softing D-PDU API 1.20.042 aus dem signierten Softing-Setup
    if (-not (Test-Path $pduDll) -or -not (Test-Path $vecom) -or -not (Test-Path $sysDll)) {
        Write-Log 'FEHLER: Softing D-PDU API 1.20.042 nicht gefunden. Bitte zuerst das signierte Softing-Setup installieren. Nichts veraendert.'
        exit 1
    }
    try {
        Read-State
        New-Item -ItemType Directory -Force $backup | Out-Null

        # 1. Flash-Sperre setzen, bevor die VCI ueber den Ersatz erreichbar wird
        Install-Vecom

        # 2. edicusb.dll: Original sichern, dann ersetzen
        Install-EdicUsb

        # 3. Paartabelle (Installer-Zielordner): Logdatei auf einen fuer alle Benutzer schreibbaren Ort setzen
        $ini = Join-Path $here 'vas5054a_j2534_pairs.ini'
        (Get-Content $ini | Where-Object { $_ -notmatch '^LogFile=' }) + "LogFile=$shimLog" | Set-Content $ini -Encoding ASCII

        # 4. J2534-Registrierung (32-Bit-Registry, J2534 04.04)
        Install-Registry
    } catch {
        Write-ErrorLog $_
        Write-Log "Nehme $($script:runSteps.Count) Aenderung(en) dieses Laufs zurueck"
        $open = Undo-Steps @($script:runSteps)
        if ($open -eq 0) { Write-Log '=== Installation fehlgeschlagen, Aenderungen dieses Laufs zurueckgenommen'; exit 1 }
        Write-Log "=== Installation fehlgeschlagen, $open Aenderung(en) NICHT zurueckgenommen (siehe oben), Zustand: $stateFile"
        exit 4
    }

    # 5. VCI an WinUSB binden (falls angeschlossen). Ein Fehler hier laesst die Einrichtung bestehen.
    $rc = 5
    try { $rc = Invoke-BindAndRecord } catch { Write-ErrorLog $_ }
    Write-Log "=== Installation fertig (Rueckgabe $rc)"
    exit $rc
}

if ($Action -eq 'Remove') {
    try {
        Read-State
        $open = Undo-Steps @($script:steps)
        if ($open -ne 0) { Write-Log "=== Entfernen beendet, $open Schritt(e) offen (siehe oben)"; exit 1 }
        Write-Log '=== Entfernen fertig'
        if ($script:reboot) { exit 3 }
        exit 0
    } catch { Write-ErrorLog $_; exit 1 }
}
