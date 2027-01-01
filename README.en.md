# VAS5054A Win11 x64 – RESURRECTED

[Deutsch](README.md) | **English**

The VAS5054A on Windows 11 x64 – with Memory Integrity enabled, on Windows' own WinUSB driver and without modifying the diagnostic software.

<img src="images/vas5054a_en.webp" alt="VAS5054A: gateway 3Q0907530AA flashed on the test bench in 1 min 48 s" width="100%">

**Gateway flash in 1:48 min:** 3Q0907530AA, software 5366, version 2.0.0, with licensed OEM software and other well-known diagnostic programs that support J2534 (Blue Gecko, DiagRA-D), among others. Development environment: HIL test bench.

Version 1.0.2 took 4:16 to 4:20 min, other VAS5054A J2534 integrations take (or took) up to 17 min. “World record” refers to the VAS5054A: we know of no faster flash of this gateway with this interface.

<a id="contents"></a>
## Contents
1. [Purpose](#purpose)
2. [Architecture](#architecture)
3. [Requirements](#requirements)
4. [Installation](#installation)
5. [Status and limitations](#status)
6. [Background](#background)
7. [Building from source](#build)
8. [License and trademarks](#license)

<a id="purpose"></a>
## 1. Purpose
The VAS5054A was discontinued years ago, and with it support in the Volkswagen Group's diagnostic software such as ODIS ended. Since then there has been no official way to run many perfectly working units on current Windows systems.

“In the spirit of the **Right to Repair**, this project brings the VAS5054A back to life – because those who repair should be free to choose which tools they use and for how long, regardless of the manufacturer’s obsolescence policy.”

There is also a technical obstacle: the original Softing kernel driver `edicusb7x64.sys` is not compatible with Memory Integrity (HVCI). Windows 11 therefore refuses to load it on systems with Memory Integrity enabled – the default on current machines.

Numerous makeshift solutions have circulated since: packages of unclear origin that dig deep into the system, disable security features or overwrite other vendors' configuration. That is not acceptable in a workshop.

This project brings the VAS5054A back the clean way:

- **No security feature is disabled.** Memory Integrity and Secure Boot stay on.
- **No third-party kernel driver.** The VCI runs on Windows' own, Microsoft-signed WinUSB driver.
- **No changes to the diagnostic software.** ODIS, DiagRA-D and the VW D-PDU API remain untouched.
- **Open, traceable code** under GPL-3.0, built reproducibly.

[↑ Contents](#contents)

<a id="architecture"></a>
## 2. Architecture
```
VAS5054A ── USB ── WinUSB driver (Windows, signed by Microsoft)
         └─ edicusb.dll ............ this project: replaces Softing's driver interface
         └─ Softing D-PDU API 1.20.042 (manufacturer's original setup)
         └─ vas5054a_j2534.dll ..... this project: SAE J2534 interface
         └─ diagnostic software (ODIS, DiagRA-D, …) via the standard J2534 registration
```

| Path | Content |
|---|---|
| `src/` | `edicusb.dll` – WinUSB replacement for Softing's driver interface |
| `j2534/src/` | `vas5054a_j2534.dll` – J2534 04.04 interface (raw CAN, ISO-TP) |
| `j2534/vas5054a_j2534_pairs.ini` | CAN ID pairs of the ECUs, functional IDs, settings |
| `installer/` | installer: setup script, WinUSB binding, Inno Setup wrapper |
| `test/` | test programs: J2534 smoke test, UDS read, sequence test, D-PDU test |
| `tools/` | helpers: CAN ID extraction from PDX data, passive PCAN capture |
| `build.ps1`, `.github/workflows/` | reproducible build |

[↑ Contents](#contents)

<a id="requirements"></a>
## 3. Requirements
- Windows 11 x64. Memory Integrity and Secure Boot may stay enabled.
- Original VAS5054A connected via USB. **No clones:** Copies of the VAS5054A (clones, Chinese replicas) are explicitly not supported. They exist in countless revisions of widely varying quality, so reliable operation can be neither tested nor promised. Trademark reasons also apply.
- **Softing D-PDU API 1.20.042** from the manufacturer's original setup (digitally signed by Softing). It is not part of this project.
- Diagnostic software with J2534 support. Tested with **ODIS-Service 28.0.0** and **DiagRA D 26.12**.

No other drivers or tools are needed. The installer takes care of the WinUSB binding.

[↑ Contents](#contents)

<a id="installation"></a>
## 4. Installation
**Preparation**
1. Install the Softing D-PDU API 1.20.042.
2. Close the diagnostic software.
3. Connect the VAS5054A via USB and power it (vehicle or power supply).

**Install**
1. Download `VAS5054A_Setup_<version>.exe` from [Releases](../../releases).
2. Run it and confirm the Windows prompt for administrator rights.
3. Start the diagnostic software and select **"VAS5054A" (J2534)** as diagnostic interface.

If the VAS5054A was not connected during installation: plug it in and run **"VAS5054A verbinden"** from the Start menu.

**Update:** close the diagnostic software and run the new setup without uninstalling first. The backups of the originals are kept. The previous `vas5054a_j2534_pairs.ini` is saved as `vas5054a_j2534_pairs.ini.alt` in the program folder; copy your own entries from it if needed.

**What the installer changes**

| Change | Undone on uninstall |
|---|---|
| `C:\Windows\SysWOW64\edicusb.dll` is replaced by the WinUSB replacement | original is restored from the backup |
| Softing `vecomfw.ini`: `[VAS5054] DebugNoLoad=3` – prevents the D-PDU API from overwriting the VCI firmware | original value is restored, other entries are kept |
| program folder `C:\Program Files (x86)\VAS5054A_J2534` | deleted |
| J2534 entry `HKLM\SOFTWARE\WOW6432Node\PassThruSupport.04.04\VAS5054A` | deleted; a pre-existing third-party entry is restored |
| VCI is bound to the Windows WinUSB driver | binding is removed |

Backups are kept in `%ProgramData%\VAS5054A_J2534\backup`. Only administrators can write there.

If diagnostic software is still running during installation or uninstallation, the setup stops and leaves the existing installation in place. Close the diagnostic software and try again.

**Uninstall:** Windows Settings → Apps → "VAS5054A für Windows 11 (WinUSB + J2534)" → Uninstall.

**Logs**
- Installer: `%ProgramData%\VAS5054A_J2534\setup.log`
- J2534 interface: `C:\Users\Public\Documents\vas5054a_j2534.log` (detail level via `LogLevel` in `vas5054a_j2534_pairs.ini`)

[↑ Contents](#contents)

<a id="status"></a>
## 5. Status and limitations
**Tested with version 1.0.0** on a test bench and in a vehicle (passenger car):
- diagnostic session entry, identification, automatic installation list, reading coding
- physical and functional addressing, multi-frame responses
- **Flash programming successful.** Reference: gateway in 4:07 min
- installation, uninstallation (all originals restored) and reinstallation

**Version 1.0.2** has been tested on the bench: update, uninstallation, reinstallation, diagnostic entry, three gateway flashes in 4:16 to 4:20 min.

**Version 2.0.0** has been tested on the bench: update from 1.0.2, diagnostic entry, one gateway flash in 1:48 min. A passive CAN trace of that flash shows no missing frames and no rejected data block. Other ECUs and the test on a vehicle are still pending.

**Limitations**
- UDS on CAN, 500 kbit/s (ISO 15765). No TP 2.0/KWP 2000, no K-Line, no DoIP.
- Responses to functional requests are only received from ECUs currently addressed (up to 16 at a time).
- Frames are only sent on CAN IDs listed in `vas5054a_j2534_pairs.ini`. Other IDs are noted once in the log.
- The setup file is not code-signed, so Windows SmartScreen shows a warning on first launch.
- Use at your own risk. Follow the vehicle manufacturer's requirements before flashing, e.g. a stable supply voltage.

[↑ Contents](#contents)

<a id="background"></a>
## 6. Background
The project was developed independently. It is based on the signed original setup of the Softing D-PDU API 1.20.042, the ISO 22900-2 standard (D-PDU API) and SAE J2534-1. The interfaces of the Softing components were analysed solely to achieve interoperability. No third-party code is shipped and no file of the diagnostic software is modified.

**How it was done**
1. **Root cause found.** When loading `edicusb7x64.sys`, Windows logs CodeIntegrity event 3111: the driver is incompatible with Memory Integrity. The signature was not the problem – so the solution had to work without a kernel driver of its own.
2. **Driver interface rebuilt.** `edicusb.dll` is the layer through which Softing's programs talk to the kernel driver. The replacement has the same interface (19 functions, same ordinals) but talks to the device via WinUSB. Everything above – D-PDU API, configuration tool, firmware protocol – runs unchanged.
3. **Firmware protected.** Analysis of the D-PDU API start-up logic showed that, on a firmware version mismatch, it overwrites the VCI's boot code and system area. The installer deliberately disables this (`DebugNoLoad=3`) so no unit gets damaged.
4. **J2534 interface written.** VW diagnostics expects raw CAN via J2534 and handles ISO-TP itself, while the Softing D-PDU API only offers complete ISO-TP for the VAS5054A. `vas5054a_j2534.dll` bridges both worlds:
   - ISO-TP is segmented and reassembled in both directions, including flow control.
   - Each ECU gets its own connection, because the VCI sets only one receive filter per connection. The CAN ID pairs come from the communication parameters of official PDX data (139 pairs, 11 and 29 bit).
   - Long responses are reported immediately as "response pending" (`7F xx 78`) so the diagnostic software does not give up early. This makes e.g. a 259-byte installation list read reliably.
   - Functional requests (`0x700`, `0x7DF`) go out via dedicated send connections. That they had silently been sent physically to the gateway before only showed up in a passive capture with a second CAN interface.
   - Connections stay open across channel changes, which halved the time to enter diagnostics.
   - By default, the Softing D-PDU API waits 10 ms after each flow control frame from the ECU. Since version 2.0.0 the parameters `CP_Cs` and `CP_Br` are set to 0, as in the VW diagnostic data. The VCI still respects the minimum separation time requested by an ECU (`STmin`).
5. **Driver binding with Windows' own means.** The installer assigns Windows' own, Microsoft-signed WinUSB driver to the VCI. No driver file of its own and no certificate is installed.
6. **Traceable build.** The binaries are built without timestamps. The same sources and the same compiler version give byte-identical files – locally and on GitHub Actions, verifiable via `SHA256SUMS.txt`.

[↑ Contents](#contents)

<a id="build"></a>
## 7. Building from source
**Tools**

| Tool | Version | SHA-256 of the download |
|---|---|---|
| [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215) | 20261215, `llvm-mingw-20261215-ucrt-x86_64.zip` | `3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797` |
| [Inno Setup](https://github.com/jrsoftware/issrc/releases/tag/is-6_7_1) | 6.7.1, `innosetup-6.7.1.exe` | `4d11e8050b6185e0d49bd9e8cc661a7a59f44959a621d31d11033124c4e8a7b0` |

**Build**
```powershell
$env:LLVM_MINGW = 'C:\path\to\llvm-mingw-20261215-ucrt-x86_64'
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Version 2.0.0
```
Inno Setup is expected in `%LOCALAPPDATA%\Programs\Inno Setup 6`. Use `-Iscc <path to ISCC.exe>` for another location.

**Output** in `out\`:
- `VAS5054A_Setup_<version>.exe` – the installer
- `stage\` – the individual files of the installer
- `SHA256SUMS.txt` – checksums

**Verify:** the SHA-256 values of `edicusb.dll`, `vas5054a_j2534.dll` and `vas5054a_winusb_bind.exe` must match the release's `SHA256SUMS.txt`. The setup file itself contains a timestamp and is therefore not byte-identical.

GitHub Actions (`.github/workflows/build.yml`) builds the same way and checks the SHA-256 of both tools first.

[↑ Contents](#contents)

<a id="license"></a>
## 8. License and trademarks
GNU General Public License v3.0 (`GPL-3.0-only`), see [LICENSE](LICENSE).

VAS, ODIS and Volkswagen are trademarks of Volkswagen AG; Softing and EDIC are trademarks of Softing AG; DiagRA is a trademark of RA Consulting GmbH. This project is not affiliated with, endorsed or reviewed by these companies. The Softing D-PDU API and the diagnostic software are not part of this project and are subject to their manufacturers' licenses.

The software is provided without warranty (see GPL-3.0, sections 15 and 16).

[↑ Contents](#contents)
