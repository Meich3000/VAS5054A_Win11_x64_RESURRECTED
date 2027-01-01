; vas5054a_setup.iss - Inno-Setup-Huelle fuer den VAS5054A-Installer.
; Die eigentliche Arbeit macht vas5054a_setup.ps1 (lesbar, auch allein nutzbar).
; Bau: ISCC.exe /DAppVersion=0.3.0 /DSrc=<Ordner mit den gebauten Dateien> /O<Ausgabeordner> vas5054a_setup.iss
; SPDX-License-Identifier: GPL-3.0-only

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef Src
  #define Src "stage"
#endif

[Setup]
AppId={{4BEB1E3E-D5DC-4247-8679-97F7651F3F45}
AppName=VAS5054A für Windows 11 (WinUSB + J2534)
AppVersion={#AppVersion}
AppPublisher=VAS5054A_Win11_x64_RESURRECTED
AppPublisherURL=https://github.com/Meich3000/VAS5054A_Win11_x64_RESURRECTED
AppSupportURL=https://github.com/Meich3000/VAS5054A_Win11_x64_RESURRECTED/issues
AppUpdatesURL=https://github.com/Meich3000/VAS5054A_Win11_x64_RESURRECTED/releases
DefaultDirName={commonpf32}\VAS5054A_J2534
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
LicenseFile={#Src}\LICENSE
InfoBeforeFile=hinweis_kostenlos.txt
OutputBaseFilename=VAS5054A_Setup_{#AppVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayName=VAS5054A für Windows 11 (WinUSB + J2534)
CloseApplications=no

[Languages]
Name: "de"; MessagesFile: "compiler:Languages\German.isl"

[Files]
Source: "{#Src}\edicusb.dll";                 DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\vas5054a_j2534.dll";          DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\vas5054a_j2534_pairs.ini";    DestDir: "{app}"; Flags: ignoreversion; BeforeInstall: KeepOldIni
Source: "{#Src}\vas5054a_winusb_bind.exe";    DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\vas5054a_setup.ps1";          DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\LICENSE";                     DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\README.md";                   DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\README.en.md";                DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\VAS5054A verbinden"; Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; \
  Parameters: "-NoProfile -WindowStyle Hidden -Command ""Start-Process '{sys}\WindowsPowerShell\v1.0\powershell.exe' -Verb RunAs -ArgumentList '-NoProfile -ExecutionPolicy Bypass -NoExit -File \""{app}\vas5054a_setup.ps1\"" -Action Bind'"""; \
  Comment: "VAS5054A an den Windows-WinUSB-Treiber binden (nach dem ersten Anstecken)"

[UninstallDelete]
Type: files; Name: "{app}\vas5054a_j2534_pairs.ini.alt"

[Code]
{ Bisherige INI aufheben, damit eigene Einträge nach einem Update übernommen werden können }
procedure KeepOldIni;
begin
  CopyFile(ExpandConstant('{app}\vas5054a_j2534_pairs.ini'), ExpandConstant('{app}\vas5054a_j2534_pairs.ini.alt'), False);
end;

function RunSetupScript(Action: String): Integer;
begin
  if not Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
       '-NoProfile -ExecutionPolicy Bypass -File "' + ExpandConstant('{app}\vas5054a_setup.ps1') + '" -Action ' + Action,
       '', SW_HIDE, ewWaitUntilTerminated, Result) then
    Result := -1;
end;

function LogHint: String;
begin
  Result := #13#10#13#10 + 'Protokoll: ' + ExpandConstant('{commonappdata}\VAS5054A_J2534\setup.log');
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep <> ssPostInstall then
    Exit;
  WizardForm.StatusLabel.Caption := 'Richte VAS5054A ein (Treiberbindung, Registry) ...';
  case RunSetupScript('Install') of
    0: ;
    2: SuppressibleMsgBox('VAS5054A ist eingerichtet, aber es ist kein Gerät angeschlossen.' + #13#10 +
         'Bitte das Gerät anstecken und im Startmenü "VAS5054A verbinden" ausführen.', mbInformation, MB_OK, IDOK);
    3: SuppressibleMsgBox('VAS5054A ist eingerichtet. Bitte Windows neu starten, bevor das Gerät benutzt wird.',
         mbInformation, MB_OK, IDOK);
    4: SuppressibleMsgBox('Die Einrichtung ist fehlgeschlagen und konnte NICHT vollständig zurückgenommen werden.' + #13#10 +
         'Bitte alle Diagnoseprogramme schließen und dieses Setup erneut ausführen. Das Gerät bis dahin nicht benutzen.' + LogHint, mbError, MB_OK, IDOK);
    5: SuppressibleMsgBox('VAS5054A ist eingerichtet, aber das Gerät konnte nicht an den WinUSB-Treiber gebunden werden.' + #13#10 +
         'Bitte das Gerät neu anstecken und im Startmenü "VAS5054A verbinden" ausführen.' + LogHint, mbError, MB_OK, IDOK);
  else
    SuppressibleMsgBox('Die Einrichtung ist fehlgeschlagen. Eine vorher vorhandene Einrichtung bleibt bestehen.' + #13#10 +
         'Bitte alle Diagnoseprogramme schließen und dieses Setup erneut ausführen.' + LogHint, mbError, MB_OK, IDOK);
  end;
end;

{ Erst zurückbauen, dann Dateien löschen. Bleibt ein Schritt offen, wird die Deinstallation abgebrochen,
  damit das Skript für einen weiteren Versuch vorhanden ist. }
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  rc: Integer;
begin
  if CurUninstallStep <> usUninstall then
    Exit;
  rc := RunSetupScript('Remove');
  while (rc <> 0) and (rc <> 3) do
  begin
    if SuppressibleMsgBox('Der Rückbau ist nicht vollständig.' + #13#10 +
         'Bitte alle Diagnoseprogramme schließen und wiederholen. Bei Abbruch bleibt das Programm installiert.' + LogHint,
         mbError, MB_RETRYCANCEL, IDCANCEL) <> IDRETRY then
      Abort;
    rc := RunSetupScript('Remove');
  end;
  if rc = 3 then
    SuppressibleMsgBox('Bitte Windows neu starten, um den Rückbau abzuschließen.', mbInformation, MB_OK, IDOK);
end;
