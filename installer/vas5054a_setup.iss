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
DefaultDirName={commonpf32}\VAS5054A_J2534
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
LicenseFile={#Src}\LICENSE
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
Source: "{#Src}\vas5054a_j2534_pairs.ini";    DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\vas5054a_winusb_bind.exe";    DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\vas5054a_setup.ps1";          DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\LICENSE";                     DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\README.md";                   DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\README.en.md";                DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\VAS5054A verbinden"; Filename: "powershell.exe"; \
  Parameters: "-NoProfile -WindowStyle Hidden -Command ""Start-Process powershell -Verb RunAs -ArgumentList '-NoProfile -ExecutionPolicy Bypass -NoExit -File \""{app}\vas5054a_setup.ps1\"" -Action Bind'"""; \
  Comment: "VAS5054A an den Windows-WinUSB-Treiber binden (nach dem ersten Anstecken)"

[UninstallRun]
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\vas5054a_setup.ps1"" -Action Remove"; \
  Flags: runhidden waituntilterminated; RunOnceId: "VAS5054A_Remove"

[Code]
procedure CurStepChanged(CurStep: TSetupStep);
var
  rc: Integer;
begin
  if CurStep = ssPostInstall then
  begin
    WizardForm.StatusLabel.Caption := 'Richte VAS5054A ein (Treiberbindung, Registry) ...';
    if not Exec('powershell.exe',
         '-NoProfile -ExecutionPolicy Bypass -File "' + ExpandConstant('{app}\vas5054a_setup.ps1') + '" -Action Install',
         '', SW_HIDE, ewWaitUntilTerminated, rc) or (rc <> 0) then
      SuppressibleMsgBox('Die Einrichtung ist fehlgeschlagen (Rückgabe ' + IntToStr(rc) + ').' + #13#10 +
             'Die bis dahin vorgenommenen Änderungen am System wurden zurückgenommen (Einzelheiten im Protokoll).' + #13#10 +
             'Bitte das Programm über Einstellungen > Apps deinstallieren und nach Behebung der Ursache erneut installieren.' + #13#10 +
             'Protokoll: ' + ExpandConstant('{commonappdata}\VAS5054A_J2534\setup.log'), mbError, MB_OK, IDOK);
  end;
end;
