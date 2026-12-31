# build.ps1 - baut alles reproduzierbar und erzeugt den Installer im Ordner out\.
#   edicusb.dll (x86), vas5054a_j2534.dll (x86), vas5054a_winusb_bind.exe (x64), VAS5054A_Setup_<Version>.exe
# Aufruf: powershell -ExecutionPolicy Bypass -File build.ps1 -Version 0.3.0 [-Toolchain <llvm-mingw>] [-Iscc <ISCC.exe>]
# Ohne Zeitstempel im PE-Kopf: gleiche Quellen + gleiche llvm-mingw-Version = byte-gleiche Binaerdateien.
# SPDX-License-Identifier: GPL-3.0-only
param(
    [Parameter(Mandatory)][string]$Version,
    [string]$Toolchain = $env:LLVM_MINGW,
    [string]$Iscc = $env:ISCC
)
$ErrorActionPreference = 'Stop'
if (-not $Toolchain) { throw 'Pfad zu llvm-mingw per -Toolchain oder Umgebungsvariable LLVM_MINGW angeben' }
if (-not $Iscc) { $Iscc = Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe' }
$root  = $PSScriptRoot
$out   = Join-Path $root 'out'
$stage = Join-Path $out 'stage'
Remove-Item $out -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage | Out-Null

$cc32 = Join-Path $Toolchain 'bin\i686-w64-mingw32-clang.exe'
$cc64 = Join-Path $Toolchain 'bin\x86_64-w64-mingw32-clang.exe'
$common = @('-O2', '-Wall', '-Wextra', '-Wno-unused-parameter', '-static', '-s', '-Wl,--no-insert-timestamp')

function Invoke-Cc($cc, [string[]]$a) { & $cc @common @a; if ($LASTEXITCODE) { throw "Bau fehlgeschlagen: $($a -join ' ')" } }
Invoke-Cc $cc32 @('-shared', '-o', "$stage\edicusb.dll", "$root\src\edicusb_winusb.c", "$root\src\edicusb_winusb.def", '-lwinusb', '-lsetupapi', '-ladvapi32')
Invoke-Cc $cc32 @('-shared', '-o', "$stage\vas5054a_j2534.dll", "$root\j2534\src\vas5054a_j2534.c", "$root\j2534\src\vas5054a_j2534.def")
Invoke-Cc $cc64 @('-o', "$stage\vas5054a_winusb_bind.exe", "$root\installer\vas5054a_winusb_bind.c", '-lsetupapi', '-lcfgmgr32', '-lnewdev')

Copy-Item "$root\j2534\vas5054a_j2534_pairs.ini", "$root\installer\vas5054a_setup.ps1", "$root\LICENSE", "$root\README.md", "$root\README.en.md" $stage

& $Iscc /Q "/DAppVersion=$Version" "/DSrc=$stage" "/O$out" "$root\installer\vas5054a_setup.iss"
if ($LASTEXITCODE) { throw 'Installer-Bau fehlgeschlagen' }

$sums = Get-ChildItem $stage, "$out\VAS5054A_Setup_$Version.exe" -File | ForEach-Object { '{0}  {1}' -f (Get-FileHash $_.FullName).Hash.ToLower(), $_.Name }
$sums | Set-Content "$out\SHA256SUMS.txt" -Encoding ASCII
$sums
'Compiler: ' + (& $cc32 --version | Select-Object -First 1)
