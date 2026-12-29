/*
 * vas5054a_winusb_bind.c - bindet den VAS5054A (USB 077E:0220) an den Windows-eigenen WinUSB-Treiber.
 *
 * Verwendet ausschliesslich die von Microsoft signierte C:\Windows\INF\winusb.inf (Modell "WinUsb Device",
 * USB\MS_COMP_WINUSB). Keine eigene INF, kein eigenes Zertifikat. Die Interface-GUID, ueber die
 * edicusb.dll (WinUSB-Ersatz) das Geraet findet, wird in "Device Parameters\DeviceInterfaceGUIDs" eingetragen.
 *
 * Aufruf (Administrator):  vas5054a_winusb_bind.exe status | bind | unbind
 *   status  zeigt Instanz, Dienst, INF, Interface-GUID
 *   bind    weist winusb.inf zu, traegt die GUID ein, startet das Geraet neu
 *   unbind  entfernt die Geraeteinstanz (beim naechsten Einstecken waehlt Windows selbst einen Treiber)
 * Rueckgabe: 0 = OK, 1 = Fehler, 2 = kein Geraet gefunden, 3 = Neustart von Windows noetig
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>

#include <cfgmgr32.h>
#include <stdio.h>
#include <string.h>

#define HWID_MATCH  "VID_077E&PID_0220"
#define IFACE_GUID  "{f7695c56-cf80-4f7e-94fd-758af31bfb97}"   /* Projekt-GUID fuer den VAS5054A an WinUSB */

static void err(const char *what) { printf("FEHLER %s: %lu\n", what, GetLastError()); }

/* Ersten vorhandenen VAS5054A suchen */
static BOOL find_dev(HDEVINFO *phdi, SP_DEVINFO_DATA *pdd, char *inst, DWORD instSize)
{
    HDEVINFO hdi = SetupDiGetClassDevsA(NULL, "USB", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (hdi == INVALID_HANDLE_VALUE) { err("SetupDiGetClassDevs"); return FALSE; }
    SP_DEVINFO_DATA dd; dd.cbSize = sizeof(dd);
    DWORD i;
    for (i = 0; SetupDiEnumDeviceInfo(hdi, i, &dd); i++) {
        char id[MAX_DEVICE_ID_LEN];
        if (!SetupDiGetDeviceInstanceIdA(hdi, &dd, id, sizeof(id), NULL)) continue;
        if (!strstr(_strupr(id), HWID_MATCH)) continue;
        if (strchr(id + 4 + strlen(HWID_MATCH), '&') && strstr(id, "&MI_")) continue;   /* keine Teilfunktionen */
        *phdi = hdi; *pdd = dd;
        SetupDiGetDeviceInstanceIdA(hdi, &dd, inst, instSize, NULL);
        return TRUE;
    }
    SetupDiDestroyDeviceInfoList(hdi);
    return FALSE;
}

static void show(HDEVINFO hdi, SP_DEVINFO_DATA *dd, const char *inst)
{
    char svc[64] = "", inf[MAX_PATH] = "", gs[256] = "";
    SetupDiGetDeviceRegistryPropertyA(hdi, dd, SPDRP_SERVICE, NULL, (PBYTE)svc, sizeof(svc), NULL);
    HKEY k = SetupDiOpenDevRegKey(hdi, dd, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
    if (k != INVALID_HANDLE_VALUE) { DWORD sz = sizeof(inf); RegQueryValueExA(k, "InfPath", NULL, NULL, (LPBYTE)inf, &sz); RegCloseKey(k); }
    k = SetupDiOpenDevRegKey(hdi, dd, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
    if (k != INVALID_HANDLE_VALUE) { DWORD sz = sizeof(gs); RegQueryValueExA(k, "DeviceInterfaceGUIDs", NULL, NULL, (LPBYTE)gs, &sz); RegCloseKey(k); }
    printf("Geraet    %s\nDienst    %s\nINF       %s\nGUID      %s\n", inst, svc, inf, gs);
}

static int do_bind(HDEVINFO hdi, SP_DEVINFO_DATA *dd)
{
    /* Treiberliste nur aus winusb.inf, auch Treiber ohne passende Hardware-ID zulassen */
    SP_DEVINSTALL_PARAMS_A ip; ip.cbSize = sizeof(ip);
    if (!SetupDiGetDeviceInstallParamsA(hdi, dd, &ip)) { err("GetDeviceInstallParams"); return 1; }
    GetWindowsDirectoryA(ip.DriverPath, sizeof(ip.DriverPath));
    strcat(ip.DriverPath, "\\INF\\winusb.inf");
    ip.Flags |= DI_ENUMSINGLEINF;
    ip.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
    if (!SetupDiSetDeviceInstallParamsA(hdi, dd, &ip)) { err("SetDeviceInstallParams"); return 1; }
    if (!SetupDiBuildDriverInfoList(hdi, dd, SPDIT_CLASSDRIVER)) { err("BuildDriverInfoList"); return 1; }

    SP_DRVINFO_DATA_A di; di.cbSize = sizeof(di);
    DWORD i; BOOL found = FALSE;
    for (i = 0; SetupDiEnumDriverInfoA(hdi, dd, SPDIT_CLASSDRIVER, i, &di); i++) {
        char buf[2048]; SP_DRVINFO_DETAIL_DATA_A *det = (SP_DRVINFO_DETAIL_DATA_A *)buf;
        det->cbSize = sizeof(SP_DRVINFO_DETAIL_DATA_A);
        if (!SetupDiGetDriverInfoDetailA(hdi, dd, &di, det, sizeof(buf), NULL)) continue;
        printf("  Kandidat: %s [%s] %s\n", di.Description, det->HardwareID, det->InfFileName);
        if (_stricmp(det->HardwareID, "USB\\MS_COMP_WINUSB") == 0) { found = TRUE; break; }
    }
    if (!found) { printf("FEHLER: Modell USB\\MS_COMP_WINUSB in winusb.inf nicht gefunden\n"); return 1; }
    if (!SetupDiSetSelectedDriverA(hdi, dd, &di)) { err("SetSelectedDriver"); return 1; }

    /* Interface-GUID VOR der Treiberzuweisung eintragen: WinUSB liest sie beim Start des Geraets,
       und die Zuweisung startet das Geraet selbst neu (danach ist die alte Instanz-Referenz ungueltig). */
    HKEY k = SetupDiCreateDevRegKeyA(hdi, dd, DICS_FLAG_GLOBAL, 0, DIREG_DEV, NULL, NULL);
    if (k == INVALID_HANDLE_VALUE) { err("Device Parameters oeffnen"); return 1; }
    static const char ms[] = IFACE_GUID "\0";
    LONG rc = RegSetValueExA(k, "DeviceInterfaceGUIDs", 0, REG_MULTI_SZ, (const BYTE *)ms, sizeof(ms));
    RegCloseKey(k);
    if (rc != ERROR_SUCCESS) { SetLastError(rc); err("DeviceInterfaceGUIDs schreiben"); return 1; }

    /* ausgewaehlten Treiber installieren (Klasseninstaller, wie "Treiber manuell auswaehlen" im Geraete-Manager) */
    BOOL reboot = FALSE;
    if (!SetupDiCallClassInstaller(DIF_INSTALLDEVICE, hdi, dd)) { err("DIF_INSTALLDEVICE"); return 1; }
    { SP_DEVINSTALL_PARAMS_A ip1; ip1.cbSize = sizeof(ip1);
      if (SetupDiGetDeviceInstallParamsA(hdi, dd, &ip1) && (ip1.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART))) reboot = TRUE; }
    printf("winusb.inf zugewiesen%s\n", reboot ? " (Neustart noetig)" : "");
    return reboot ? 3 : 0;
}

/* Pruefen, ob WinUSB die Schnittstelle mit der Projekt-GUID registriert hat (bis zu 10 s warten) */
static BOOL iface_present(const char *inst)
{
    static const GUID g = { 0xf7695c56, 0xcf80, 0x4f7e, { 0x94, 0xfd, 0x75, 0x8a, 0xf3, 0x1b, 0xfb, 0x97 } };
    int t;
    for (t = 0; t < 20; t++) {
        HDEVINFO h = SetupDiGetClassDevsA(&g, inst, NULL, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
        if (h != INVALID_HANDLE_VALUE) {
            SP_DEVICE_INTERFACE_DATA d; d.cbSize = sizeof(d);
            BOOL ok = SetupDiEnumDeviceInterfaces(h, NULL, &g, 0, &d);
            SetupDiDestroyDeviceInfoList(h);
            if (ok) return TRUE;
        }
        Sleep(500);
    }
    return FALSE;
}

static int do_unbind(HDEVINFO hdi, SP_DEVINFO_DATA *dd)
{
    if (!SetupDiCallClassInstaller(DIF_REMOVE, hdi, dd)) { err("DIF_REMOVE"); return 1; }
    DEVINST root;
    if (CM_Locate_DevNodeA(&root, NULL, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS) CM_Reenumerate_DevNode(root, 0);
    printf("Geraeteinstanz entfernt\n");
    return 0;
}

int main(int argc, char **argv)
{
    const char *cmd = argc > 1 ? argv[1] : "status";
    HDEVINFO hdi; SP_DEVINFO_DATA dd; char inst[MAX_DEVICE_ID_LEN];
    if (!find_dev(&hdi, &dd, inst, sizeof(inst))) { printf("Kein VAS5054A (USB %s) angeschlossen\n", HWID_MATCH); return 2; }
    int rc = 0;
    if (!_stricmp(cmd, "bind"))        { rc = do_bind(hdi, &dd); }
    else if (!_stricmp(cmd, "unbind")) { rc = do_unbind(hdi, &dd); }
    else if (_stricmp(cmd, "status"))  { printf("Aufruf: %s status | bind | unbind\n", argv[0]); rc = 1; }
    SetupDiDestroyDeviceInfoList(hdi);
    if (!_stricmp(cmd, "bind") && rc == 0 && !iface_present(inst)) {
        printf("FEHLER: WinUSB-Schnittstelle %s nicht registriert\n", IFACE_GUID); rc = 1;
    }
    if (_stricmp(cmd, "unbind") && find_dev(&hdi, &dd, inst, sizeof(inst))) {   /* Status frisch einlesen */
        show(hdi, &dd, inst);
        SetupDiDestroyDeviceInfoList(hdi);
    }
    return rc;
}
