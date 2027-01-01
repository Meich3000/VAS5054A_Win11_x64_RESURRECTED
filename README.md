# VAS5054A Win11 x64 – RESURRECTED

**Deutsch** | [English](README.en.md)

Der VAS5054A unter Windows 11 x64 – mit eingeschalteter Speicherintegrität, über den Windows-eigenen WinUSB-Treiber und ohne Änderungen an der Diagnosesoftware.

<img src="images/vas5054a_de.webp" alt="VAS5054A: Gateway 3Q0907530AA am Prüfstand in 1 min 48 s geflasht" width="100%">

**Gateway-Flash in 1:48 min:** 3Q0907530AA, Software 5366, Version 2.0.0, mit lizenzierter OEM-Software. Läuft auch mit anderen bekannten Diagnoseprogrammen, die J2534 unterstützen (Blue Gecko, DiagRA-D). Entwicklungsumgebung: HIL-Prüfstand.

Mit Version 1.0.2 waren es 4:16 bis 4:20 min, andere VAS5054A-J2534-Integrationen brauch(t)en dafür bis zu 17 min. „Weltrekord“ bezieht sich auf den VAS5054A: Uns ist kein schnellerer Flash dieses Gateways mit diesem Interface bekannt.

<a id="inhalt"></a>
## Inhalt
1. [Zweck](#zweck)
2. [Aufbau](#aufbau)
3. [Voraussetzungen](#voraussetzungen)
4. [Installation](#installation)
5. [Stand und Grenzen](#stand)
6. [Herkunft](#herkunft)
7. [Bau aus den Quellen](#bau)
8. [Lizenz und Marken](#lizenz)

<a id="zweck"></a>
## 1. Zweck
Der VAS5054A wurde vor Jahren abgekündigt. Mit ihm endete die Unterstützung durch die Diagnosesoftware des Volkswagen-Konzerns, z. B. ODIS. Für viele funktionsfähige Geräte gibt es seitdem keinen offiziellen Weg mehr auf aktuelle Windows-Systeme. 

„Im Sinne des **Right to Repair** erweckt dieses Projekt den VAS5054A zu neuem Leben – denn wer repariert, sollte selbst entscheiden können, mit welchen Werkzeugen und wie lange er arbeitet, unabhängig von der Obsoleszenzpolitik des Herstellers.“

Dazu kommt ein technisches Hindernis: Der originale Softing-Kerneltreiber `edicusb7x64.sys` ist nicht mit der Speicherintegrität (HVCI) kompatibel. Windows 11 lädt ihn deshalb auf Systemen, auf denen die Speicherintegrität eingeschaltet ist – auf aktuellen Rechnern der Standard –, nicht mehr.

Im Umlauf sind seitdem zahlreiche Bastellösungen: Pakete unklarer Herkunft, die tief ins System eingreifen, Sicherheitsfunktionen abschalten oder fremde Konfigurationen überschreiben. Das ist für eine Werkstatt nicht akzeptabel.

Dieses Projekt bringt den VAS5054A auf einem sauberen Weg zurück:

- **Keine Sicherheitsfunktion wird abgeschaltet.** Speicherintegrität und Secure Boot bleiben an.
- **Kein fremder Kerneltreiber.** Die VCI läuft über den Windows-eigenen, von Microsoft signierten WinUSB-Treiber.
- **Keine Änderung an der Diagnosesoftware.** ODIS, DiagRA-D und die VW D-PDU API bleiben unverändert.
- **Offener, nachvollziehbarer Code** unter GPL-3.0, reproduzierbar gebaut.

[↑ Inhalt](#inhalt)

<a id="aufbau"></a>
## 2. Aufbau
```
VAS5054A ── USB ── WinUSB-Treiber (Windows, von Microsoft signiert)
         └─ edicusb.dll ............ dieses Projekt: ersetzt Softings Treiberanbindung
         └─ Softing D-PDU API 1.20.042 (Original-Setup des Herstellers)
         └─ vas5054a_j2534.dll ..... dieses Projekt: SAE-J2534-Schnittstelle
         └─ Diagnosesoftware (ODIS, DiagRA-D, …) über die Standard-J2534-Registrierung
```

| Pfad | Inhalt |
|---|---|
| `src/` | `edicusb.dll` – WinUSB-Ersatz für Softings Treiberanbindung |
| `j2534/src/` | `vas5054a_j2534.dll` – J2534-04.04-Schnittstelle (rohes CAN, ISO-TP) |
| `j2534/vas5054a_j2534_pairs.ini` | CAN-ID-Paare der Steuergeräte, funktionale IDs, Einstellungen |
| `installer/` | Installer: Setup-Skript, WinUSB-Bindung, Inno-Setup-Hülle |
| `test/` | Testprogramme: J2534-Smoketest, UDS-Lesen, Sequenztest, D-PDU-Test |
| `tools/` | Hilfsmittel: CAN-ID-Auswertung aus PDX-Daten, passiver PCAN-Mitschnitt |
| `build.ps1`, `.github/workflows/` | reproduzierbarer Bau |

[↑ Inhalt](#inhalt)

<a id="voraussetzungen"></a>
## 3. Voraussetzungen
- Windows 11 x64. Speicherintegrität und Secure Boot dürfen eingeschaltet bleiben.
- Original-VAS5054A, angeschlossen per USB. **Keine Clones:** Nachbauten des VAS5054A (Clones, China-Kopien) werden ausdrücklich nicht unterstützt. Davon gibt es unzählige Revisionen mit sehr unterschiedlicher Qualität, ein zuverlässiger Betrieb lässt sich dafür weder prüfen noch zusagen. Hinzu kommen markenrechtliche Gründe.
- **Softing D-PDU API 1.20.042** aus dem Original-Setup des Herstellers (digital signiert von Softing). Sie ist nicht Bestandteil dieses Projekts.
- Diagnosesoftware mit J2534-Anbindung. Getestet mit **ODIS-Service 28.0.0**, **DiagRA-D 26.12** und vielen weiteren ;o).

Weitere Treiber oder Werkzeuge sind nicht nötig. Die Bindung an WinUSB übernimmt der Installer.

[↑ Inhalt](#inhalt)

<a id="installation"></a>
## 4. Installation
**Vorbereitung**
1. Softing D-PDU API 1.20.042 installieren.
2. Diagnosesoftware schließen.
3. VAS5054A per USB anschließen und mit Spannung versorgen (Fahrzeug oder Netzteil).

**Installieren**
1. `VAS5054A_Setup_<Version>.exe` aus den [Releases](../../releases) herunterladen.
2. Ausführen und die Windows-Abfrage nach Administratorrechten bestätigen.
3. Nach Abschluss die Diagnosesoftware starten und als Diagnose-Interface **„VAS5054A“ (J2534)** auswählen.

War der VAS5054A beim Installieren nicht angeschlossen: anstecken und im Startmenü **„VAS5054A verbinden“** ausführen.

**Aktualisieren:** Diagnosesoftware schließen und das neue Setup ausführen, ohne vorher zu deinstallieren. Die Sicherungen der Originale bleiben erhalten. Die bisherige `vas5054a_j2534_pairs.ini` liegt danach als `vas5054a_j2534_pairs.ini.alt` im Programmordner; eigene Einträge daraus bei Bedarf übernehmen.

**Was der Installer ändert**

| Änderung | Rückbau bei Deinstallation |
|---|---|
| `C:\Windows\SysWOW64\edicusb.dll` wird durch den WinUSB-Ersatz ersetzt | Original wird aus der Sicherung zurückgespielt |
| Softing `vecomfw.ini`: `[VAS5054] DebugNoLoad=3` – verhindert, dass die D-PDU API die Firmware der VCI überschreibt | ursprünglicher Wert wird wieder eingetragen, andere Einträge bleiben |
| Programmordner `C:\Program Files (x86)\VAS5054A_J2534` | wird gelöscht |
| J2534-Eintrag `HKLM\SOFTWARE\WOW6432Node\PassThruSupport.04.04\VAS5054A` | wird gelöscht, ein vorher vorhandener fremder Eintrag wiederhergestellt |
| VCI wird an den Windows-WinUSB-Treiber gebunden | Bindung wird entfernt |

Sicherungen liegen in `%ProgramData%\VAS5054A_J2534\backup`. Schreiben dürfen dort nur Administratoren.

Läuft beim Installieren oder Deinstallieren noch Diagnosesoftware, bricht das Setup ab und lässt die vorhandene Einrichtung bestehen. Diagnosesoftware schließen und wiederholen.

**Deinstallieren:** Windows-Einstellungen → Apps → „VAS5054A für Windows 11 (WinUSB + J2534)“ → Deinstallieren.

**Protokolle**
- Installer: `%ProgramData%\VAS5054A_J2534\setup.log`
- J2534-Schnittstelle: `C:\Users\Public\Documents\vas5054a_j2534.log` (Detailstufe über `LogLevel` in `vas5054a_j2534_pairs.ini`)

[↑ Inhalt](#inhalt)

<a id="stand"></a>
## 5. Stand und Grenzen
**Getestet mit Version 1.0.0** am Prüfstand und am Fahrzeug (PKW):
- Diagnoseeinstieg, Identifikation, automatische Verbauliste, Codierung lesen
- physikalische und funktionale Adressierung, mehrteilige Antworten
- **Flashprogrammierung erfolgreich.** Referenz: Gateway in 4:07 min
- Installation, Deinstallation (alle Originale zurück) und Neuinstallation

**Version 1.0.2** ist am Prüfstand geprüft: Update, Deinstallation, Neuinstallation, Diagnoseeinstieg, drei Gateway-Flashs in 4:16 bis 4:20 min.

**Version 2.0.0** ist am Prüfstand geprüft: Update von 1.0.2, Diagnoseeinstieg, ein Gateway-Flash in 1:48 min. Ein passiver CAN-Mitschnitt zeigt dabei keine fehlenden Rahmen und keinen abgelehnten Datenblock. Weitere Steuergeräte und der Test am Fahrzeug stehen noch aus.

**Grenzen**
- UDS auf CAN, 500 kbit/s (ISO 15765). Kein TP 2.0/KWP 2000, keine K-Line, kein DoIP.
- Auf funktionale Anfragen kommen nur Antworten von Steuergeräten an, die gerade angesprochen sind (bis zu 16 gleichzeitig).
- Gesendet wird nur auf CAN-IDs, die in `vas5054a_j2534_pairs.ini` stehen. Andere IDs vermerkt das Protokoll einmalig.
- Die Setup-Datei ist nicht signiert. Windows SmartScreen zeigt deshalb beim ersten Start einen Hinweis.
- Nutzung auf eigene Verantwortung. Vor dem Flashen gelten die Vorgaben des Fahrzeugherstellers, z. B. stabile Bordnetzspannung.

[↑ Inhalt](#inhalt)

<a id="herkunft"></a>
## 6. Herkunft
Das Projekt ist eigenständig entwickelt. Grundlage sind das signierte Original-Setup der Softing D-PDU API 1.20.042, die Norm ISO 22900-2 (D-PDU API) und SAE J2534-1. Die Schnittstellen der Softing-Bausteine wurden ausschließlich analysiert, um die Interoperabilität herzustellen. Es wird kein fremder Code mitgeliefert, und keine Datei der Diagnosesoftware wird verändert.

**Der Weg dorthin**
1. **Ursache gefunden.** Windows protokolliert beim Laden von `edicusb7x64.sys` das CodeIntegrity-Ereignis 3111: Der Treiber ist mit der Speicherintegrität nicht vereinbar. An der Signatur lag es nicht – also musste ein Weg ohne eigenen Kerneltreiber her.
2. **Treiberanbindung neu gebaut.** `edicusb.dll` ist die Schicht, über die Softings Programme mit dem Kerneltreiber sprechen. Der Nachbau hat dieselbe Schnittstelle (19 Funktionen, gleiche Ordinalzahlen), spricht das Gerät aber über WinUSB an. Alles darüber – D-PDU API, Konfigurationsprogramm, Firmware-Protokoll – läuft unverändert.
3. **Firmware geschützt.** Die Analyse der Startlogik der D-PDU API zeigte: Bei abweichendem Firmwarestand überschreibt sie Bootcode und Systembereich der VCI. Der Installer schaltet das gezielt ab (`DebugNoLoad=3`), damit kein Gerät beschädigt wird.
4. **J2534-Schnittstelle geschrieben.** Die VW-Diagnose erwartet rohes CAN über J2534 und macht ISO-TP selbst; die Softing D-PDU API bietet für den VAS5054A aber nur fertiges ISO-TP. `vas5054a_j2534.dll` übersetzt zwischen beiden Welten:
   - ISO-TP wird in beide Richtungen zerlegt und zusammengesetzt, inklusive Flusssteuerung.
   - Für jedes Steuergerät gibt es eine eigene Verbindung, weil die VCI je Verbindung nur einen Empfangsfilter setzt. Die CAN-ID-Paare stammen aus den Kommunikationsparametern offizieller PDX-Daten (139 Paare, 11 und 29 Bit).
   - Lange Antworten meldet die Schnittstelle sofort als „Antwort ausstehend“ (`7F xx 78`), damit die Diagnosesoftware nicht vorzeitig abbricht. Dadurch wird z. B. eine Verbauliste mit 259 Byte zuverlässig gelesen.
   - Funktionale Anfragen (`0x700`, `0x7DF`) gehen über eigene Sendeverbindungen. Dass sie vorher unbemerkt physikalisch an das Gateway gingen, zeigte erst ein passiver Mitschnitt mit einem zweiten CAN-Interface.
   - Verbindungen bleiben beim Kanalwechsel offen; das halbierte die Einstiegszeit.
   - Die Softing D-PDU API wartet ab Werk 10 ms nach jeder Freigabe (Flow Control) des Steuergeräts. Ab Version 2.0.0 stehen die Parameter `CP_Cs` und `CP_Br` auf 0, wie in den VW-Diagnosedaten. Den Mindestabstand, den ein Steuergerät selbst vorgibt (`STmin`), hält die VCI weiterhin ein.
5. **Treiberbindung mit Windows-Bordmitteln.** Der Installer weist der VCI den Windows-eigenen, von Microsoft signierten WinUSB-Treiber zu. Es wird weder eine eigene Treiberdatei noch ein Zertifikat installiert.
6. **Nachvollziehbar gebaut.** Die Binärdateien entstehen ohne Zeitstempel. Aus denselben Quellen und mit derselben Compiler-Version ergeben sich byte-gleiche Dateien – lokal wie auf GitHub Actions, prüfbar über `SHA256SUMS.txt`.

[↑ Inhalt](#inhalt)

<a id="bau"></a>
## 7. Bau aus den Quellen
**Werkzeuge**

| Werkzeug | Version | SHA-256 des Downloads |
|---|---|---|
| [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215) | 20261215, `llvm-mingw-20261215-ucrt-x86_64.zip` | `3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797` |
| [Inno Setup](https://github.com/jrsoftware/issrc/releases/tag/is-6_7_1) | 6.7.1, `innosetup-6.7.1.exe` | `4d11e8050b6185e0d49bd9e8cc661a7a59f44959a621d31d11033124c4e8a7b0` |

**Bauen**
```powershell
$env:LLVM_MINGW = 'C:\Pfad\zu\llvm-mingw-20261215-ucrt-x86_64'
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Version 2.0.0
```
Inno Setup wird unter `%LOCALAPPDATA%\Programs\Inno Setup 6` erwartet. Einen anderen Ort gibt man mit `-Iscc <Pfad zu ISCC.exe>` an.

**Ergebnis** im Ordner `out\`:
- `VAS5054A_Setup_<Version>.exe` – der Installer
- `stage\` – die einzelnen Dateien des Installers
- `SHA256SUMS.txt` – Prüfsummen

**Prüfen:** Die SHA-256-Werte von `edicusb.dll`, `vas5054a_j2534.dll` und `vas5054a_winusb_bind.exe` müssen mit der `SHA256SUMS.txt` des Releases übereinstimmen. Die Setup-Datei selbst enthält einen Zeitstempel und ist daher nicht byte-gleich.

GitHub Actions (`.github/workflows/build.yml`) baut auf dieselbe Weise und prüft vorher die SHA-256-Werte beider Werkzeuge.

[↑ Inhalt](#inhalt)

<a id="lizenz"></a>
## 8. Lizenz und Marken
GNU General Public License v3.0 (`GPL-3.0-only`), siehe [LICENSE](LICENSE).

VAS, ODIS und Volkswagen sind Marken der Volkswagen AG; Softing und EDIC sind Marken der Softing AG; DiagRA ist eine Marke der RA Consulting GmbH. Dieses Projekt steht in keiner Verbindung zu diesen Unternehmen und wird von ihnen weder unterstützt noch geprüft. Die Softing D-PDU API und die Diagnosesoftware sind nicht Bestandteil dieses Projekts und unterliegen den Lizenzen ihrer Hersteller.

Die Software wird ohne Gewährleistung bereitgestellt (siehe GPL-3.0, Abschnitte 15 und 16).

[↑ Inhalt](#inhalt)
