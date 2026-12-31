/*
 * vas5054a_winusb_bind.c - bindet den VAS5054A (USB 077E:0220) an den Windows-eigenen WinUSB-Treiber.
 *
 * Verwendet ausschliesslich die von Microsoft signierte C:\Windows\INF\winusb.inf (Modell "WinUsb Device",
 * USB\MS_COMP_WINUSB). Keine eigene INF, kein eigenes Zertifikat. Die Interface-GUID, ueber die
 * edicusb.dll (WinUSB-Ersatz) das Geraet findet, wird in "Device Parameters\DeviceInterfaceGUIDs" eingetragen.
 *
 * Als VAS5054A gilt eine USB-Instanz, deren Instanz-ID (und, soweit lesbar, Hardware-ID) VID_077E&PID_0220
 * enthaelt und die keine Teilfunktion (&MI_) ist.
 *
 * Aufruf (bind/unbind als Administrator):
 *   vas5054a_winusb_bind.exe status
 *       listet alle bekannten VAS5054A-Instanzen, auch nicht angeschlossene (Phantom-Geraete),
 *       je mit Zustand (angeschlossen / nicht angeschlossen), Dienst, INF und Interface-GUID.
 *       Ohne Argument wird status ausgefuehrt.
 *   vas5054a_winusb_bind.exe bind
 *       bindet ALLE aktuell angeschlossenen VAS5054A an winusb.inf (GUID eintragen, Treiber zuweisen,
 *       Schnittstelle pruefen). Fuer jede gebundene Instanz erscheint auf stdout genau eine Zeile
 *           BOUND <InstanzId>
 *       und zwar direkt nach der Treiberzuweisung, auch wenn die Schnittstelle danach fehlt (Rueckgabe dann 1).
 *       Eine bereits richtig gebundene Instanz wird nicht neu gebunden, nur gemeldet.
 *       (InstanzId wie von SetupDiGetDeviceInstanceIdA geliefert, z. B. USB\VID_077E&PID_0220\<Seriennr.>).
 *       BOUND wird auch ausgegeben, wenn die Zuweisung erst nach einem Windows-Neustart wirksam wird.
 *       Scheitert ein Geraet, werden die uebrigen trotzdem gebunden.
 *   vas5054a_winusb_bind.exe unbind <InstanzId>
 *       entfernt genau diese Geraeteinstanz, auch wenn das Geraet gerade nicht angesteckt ist. Die Instanz
 *       wird nur angefasst, wenn sie ein VAS5054A ist und aktuell den Dienst WinUSB hat. Beim naechsten
 *       Einstecken waehlt Windows selbst einen Treiber. Ohne InstanzId: Fehler 1.
 *   Alle uebrigen Ausgaben sind menschenlesbar; keine andere Zeile beginnt mit "BOUND ".
 *
 * Rueckgabe:
 *   0 = OK
 *   1 = Fehler (bei bind: mindestens ein Geraet gescheitert; falscher Aufruf)
 *   2 = kein Geraet angeschlossen (status, bind) bzw. Instanz nicht gefunden (unbind)
 *   3 = Neustart von Windows noetig (alles andere OK)
 *   4 = Instanz ist kein VAS5054A oder hat nicht den Dienst WinUSB, nicht veraendert (unbind)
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
#define MAX_DEVS    32                                          /* hoechstens so viele Instanzen je bind */

static void err(const char *what) { printf("FEHLER %s: %lu\n", what, GetLastError()); }

/* Kennung (Instanz- oder Hardware-ID) gehoert zu einem VAS5054A: enthaelt HWID_MATCH, keine Teilfunktion */
static BOOL id_match(const char *id)
{
    char u[MAX_DEVICE_ID_LEN];
    strncpy(u, id, sizeof(u) - 1); u[sizeof(u) - 1] = 0;
    _strupr(u);
    return strstr(u, HWID_MATCH) && !strstr(u, "&MI_");
}

/* Ist die Instanz ein VAS5054A? Instanz-ID muss passen. Hardware-IDs muessen passen, wenn sie lesbar sind;
   bei strict = TRUE muessen sie lesbar sein und passen (fuer unbind). */
static BOOL is_vas(HDEVINFO hdi, SP_DEVINFO_DATA *dd, const char *inst, BOOL strict)
{
    if (strncmp(inst, "USB\\", 4) != 0 || !id_match(inst)) return FALSE;
    char hw[2048]; memset(hw, 0, sizeof(hw));
    if (!SetupDiGetDeviceRegistryPropertyA(hdi, dd, SPDRP_HARDWAREID, NULL, (PBYTE)hw, sizeof(hw) - 2, NULL))
        return !strict;
    const char *p;
    for (p = hw; *p; p += strlen(p) + 1) if (id_match(p)) return TRUE;
    return FALSE;
}

/* Geraet aktuell angesteckt? Fuer Phantom-Geraete liefert CM_Get_DevNode_Status CR_NO_SUCH_DEVINST. */
static BOOL is_present(SP_DEVINFO_DATA *dd)
{
    ULONG st, prob;
    return CM_Get_DevNode_Status(&st, &prob, dd->DevInst, 0) == CR_SUCCESS;
}

/* Instanz per Instanz-ID (Vergleich ohne Gross-/Kleinschreibung, wie Windows) in einer frischen
   Geraeteliste suchen. flags = DIGCF_PRESENT: nur angesteckte, 0: auch nicht angesteckte.
   Rueckgabe 0 = gefunden (*phdi muss der Aufrufer freigeben), 1 = Fehler, 2 = nicht gefunden. */
static int open_inst(const char *inst, DWORD flags, HDEVINFO *phdi, SP_DEVINFO_DATA *pdd)
{
    HDEVINFO hdi = SetupDiGetClassDevsA(NULL, "USB", NULL, DIGCF_ALLCLASSES | flags);
    if (hdi == INVALID_HANDLE_VALUE) { err("SetupDiGetClassDevs"); return 1; }
    SP_DEVINFO_DATA dd; dd.cbSize = sizeof(dd);
    DWORD i;
    for (i = 0; SetupDiEnumDeviceInfo(hdi, i, &dd); i++) {
        char id[MAX_DEVICE_ID_LEN];
        if (!SetupDiGetDeviceInstanceIdA(hdi, &dd, id, sizeof(id), NULL)) continue;
        if (_stricmp(id, inst) == 0) { *phdi = hdi; *pdd = dd; return 0; }
    }
    SetupDiDestroyDeviceInfoList(hdi);
    return 2;
}

/* Instanz-IDs aller angesteckten VAS5054A sammeln. Rueckgabe Anzahl, -1 bei Fehler. */
static int collect_present(char ids[][MAX_DEVICE_ID_LEN], int max)
{
    HDEVINFO hdi = SetupDiGetClassDevsA(NULL, "USB", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (hdi == INVALID_HANDLE_VALUE) { err("SetupDiGetClassDevs"); return -1; }
    SP_DEVINFO_DATA dd; dd.cbSize = sizeof(dd);
    DWORD i; int n = 0;
    for (i = 0; SetupDiEnumDeviceInfo(hdi, i, &dd); i++) {
        char id[MAX_DEVICE_ID_LEN];
        if (!SetupDiGetDeviceInstanceIdA(hdi, &dd, id, sizeof(id), NULL)) continue;
        if (!is_vas(hdi, &dd, id, FALSE)) continue;
        if (n >= max) { printf("WARNUNG: mehr als %d VAS5054A angeschlossen, Rest uebergangen\n", max); break; }
        strcpy(ids[n++], id);
    }
    SetupDiDestroyDeviceInfoList(hdi);
    return n;
}

static void show(HDEVINFO hdi, SP_DEVINFO_DATA *dd, const char *inst)
{
    char svc[64] = "", inf[MAX_PATH] = "", gs[256] = "";
    SetupDiGetDeviceRegistryPropertyA(hdi, dd, SPDRP_SERVICE, NULL, (PBYTE)svc, sizeof(svc), NULL);
    HKEY k = SetupDiOpenDevRegKey(hdi, dd, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
    if (k != INVALID_HANDLE_VALUE) { DWORD sz = sizeof(inf); RegQueryValueExA(k, "InfPath", NULL, NULL, (LPBYTE)inf, &sz); RegCloseKey(k); }
    k = SetupDiOpenDevRegKey(hdi, dd, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
    if (k != INVALID_HANDLE_VALUE) { DWORD sz = sizeof(gs); RegQueryValueExA(k, "DeviceInterfaceGUIDs", NULL, NULL, (LPBYTE)gs, &sz); RegCloseKey(k); }
    inf[sizeof(inf) - 1] = 0; gs[sizeof(gs) - 1] = 0;
    printf("Geraet    %s\nZustand   %s\nDienst    %s\nINF       %s\nGUID      %s\n",
           inst, is_present(dd) ? "angeschlossen" : "nicht angeschlossen", svc, inf, gs);
}

/* Status einer Instanz frisch einlesen und ausgeben */
static void show_inst(const char *inst)
{
    HDEVINFO hdi; SP_DEVINFO_DATA dd;
    if (open_inst(inst, 0, &hdi, &dd) != 0) return;
    show(hdi, &dd, inst);
    SetupDiDestroyDeviceInfoList(hdi);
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

/* Pruefen, ob WinUSB die Schnittstelle mit der Projekt-GUID registriert hat (tries Versuche im Abstand 500 ms).
   Die Schnittstelle gibt es nur, wenn der Dienst WinUSB laeuft und die Projekt-GUID eingetragen ist. */
static BOOL iface_present(const char *inst, int tries)
{
    static const GUID g = { 0xf7695c56, 0xcf80, 0x4f7e, { 0x94, 0xfd, 0x75, 0x8a, 0xf3, 0x1b, 0xfb, 0x97 } };
    int t;
    for (t = 0; t < tries; t++) {
        if (t) Sleep(500);
        HDEVINFO h = SetupDiGetClassDevsA(&g, inst, NULL, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
        if (h != INVALID_HANDLE_VALUE) {
            SP_DEVICE_INTERFACE_DATA d; d.cbSize = sizeof(d);
            BOOL ok = SetupDiEnumDeviceInterfaces(h, NULL, &g, 0, &d);
            SetupDiDestroyDeviceInfoList(h);
            if (ok) return TRUE;
        }
    }
    return FALSE;
}

static int do_unbind(HDEVINFO hdi, SP_DEVINFO_DATA *dd)
{
    if (!SetupDiCallClassInstaller(DIF_REMOVE, hdi, dd)) { err("DIF_REMOVE"); return 1; }
    BOOL reboot = FALSE;
    { SP_DEVINSTALL_PARAMS_A ip; ip.cbSize = sizeof(ip);
      if (SetupDiGetDeviceInstallParamsA(hdi, dd, &ip) && (ip.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART))) reboot = TRUE; }
    DEVINST root;
    if (CM_Locate_DevNodeA(&root, NULL, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS) CM_Reenumerate_DevNode(root, 0);
    printf("Geraeteinstanz entfernt%s\n", reboot ? " (Neustart noetig)" : "");
    return reboot ? 3 : 0;
}

/* status: alle bekannten VAS5054A-Instanzen, auch nicht angeschlossene */
static int cmd_status(void)
{
    HDEVINFO hdi = SetupDiGetClassDevsA(NULL, "USB", NULL, DIGCF_ALLCLASSES);
    if (hdi == INVALID_HANDLE_VALUE) { err("SetupDiGetClassDevs"); return 1; }
    SP_DEVINFO_DATA dd; dd.cbSize = sizeof(dd);
    DWORD i; int total = 0, present = 0;
    for (i = 0; SetupDiEnumDeviceInfo(hdi, i, &dd); i++) {
        char id[MAX_DEVICE_ID_LEN];
        if (!SetupDiGetDeviceInstanceIdA(hdi, &dd, id, sizeof(id), NULL)) continue;
        if (!is_vas(hdi, &dd, id, FALSE)) continue;
        if (total) printf("\n");
        show(hdi, &dd, id);
        total++;
        if (is_present(&dd)) present++;
    }
    SetupDiDestroyDeviceInfoList(hdi);
    if (!total) printf("Kein VAS5054A (USB %s) bekannt\n", HWID_MATCH);
    else printf("\n%d Instanz(en), davon %d angeschlossen\n", total, present);
    return present ? 0 : 2;
}

/* bind: alle angeschlossenen VAS5054A; jede Instanz in eigener, frisch eingelesener Geraeteliste,
   weil die Treiberzuweisung das Geraet neu startet */
static int cmd_bind(void)
{
    static char ids[MAX_DEVS][MAX_DEVICE_ID_LEN];
    int n = collect_present(ids, MAX_DEVS);
    if (n < 0) return 1;
    if (n == 0) { printf("Kein VAS5054A (USB %s) angeschlossen\n", HWID_MATCH); return 2; }
    BOOL fail = FALSE, reboot = FALSE;
    int i;
    for (i = 0; i < n; i++) {
        printf("[%d/%d] %s\n", i + 1, n, ids[i]);
        if (iface_present(ids[i], 1)) {
            printf("bereits an WinUSB gebunden\nBOUND %s\n", ids[i]); fflush(stdout);
            continue;
        }
        HDEVINFO hdi; SP_DEVINFO_DATA dd;
        int r = open_inst(ids[i], DIGCF_PRESENT, &hdi, &dd);
        if (r != 0) {
            if (r == 2) printf("FEHLER: Geraet %s nicht mehr angeschlossen\n", ids[i]);
            fail = TRUE; continue;
        }
        r = do_bind(hdi, &dd);
        SetupDiDestroyDeviceInfoList(hdi);
        if (r == 0 || r == 3) { printf("BOUND %s\n", ids[i]); fflush(stdout); }
        if (r == 0 && !iface_present(ids[i], 20)) { printf("FEHLER: WinUSB-Schnittstelle %s nicht registriert\n", IFACE_GUID); r = 1; }
        if (r == 3) reboot = TRUE;
        if (r != 0 && r != 3) fail = TRUE;
        show_inst(ids[i]);
        if (i + 1 < n) printf("\n");
    }
    return fail ? 1 : reboot ? 3 : 0;
}

/* unbind: genau eine Instanz, auch nicht angesteckt; nur VAS5054A mit Dienst WinUSB */
static int cmd_unbind(const char *inst)
{
    HDEVINFO hdi; SP_DEVINFO_DATA dd;
    int r = open_inst(inst, 0, &hdi, &dd);
    if (r == 2) { printf("Instanz %s nicht gefunden\n", inst); return 2; }
    if (r != 0) return 1;
    char id[MAX_DEVICE_ID_LEN] = "", svc[64] = "";
    SetupDiGetDeviceInstanceIdA(hdi, &dd, id, sizeof(id), NULL);
    show(hdi, &dd, id);
    if (!is_vas(hdi, &dd, id, TRUE)) {
        printf("Instanz %s ist kein VAS5054A (USB %s), nicht veraendert\n", id, HWID_MATCH);
        SetupDiDestroyDeviceInfoList(hdi); return 4;
    }
    if (!SetupDiGetDeviceRegistryPropertyA(hdi, &dd, SPDRP_SERVICE, NULL, (PBYTE)svc, sizeof(svc), NULL)
        || _stricmp(svc, "WinUSB") != 0) {
        printf("Instanz %s hat nicht den Dienst WinUSB (Dienst: %s), nicht veraendert\n", id, svc[0] ? svc : "-");
        SetupDiDestroyDeviceInfoList(hdi); return 4;
    }
    r = do_unbind(hdi, &dd);
    SetupDiDestroyDeviceInfoList(hdi);
    return r;
}

int main(int argc, char **argv)
{
    const char *cmd = argc > 1 ? argv[1] : "status";
    if (!_stricmp(cmd, "status") && argc <= 2) return cmd_status();
    if (!_stricmp(cmd, "bind") && argc <= 2)   return cmd_bind();
    if (!_stricmp(cmd, "unbind")) {
        if (argc == 3 && argv[2][0]) return cmd_unbind(argv[2]);
        printf("FEHLER: unbind braucht genau eine Instanz-ID, z. B.\n  %s unbind \"USB\\VID_077E&PID_0220\\<Seriennr.>\"\n"
               "  (Instanz-IDs zeigt: %s status)\n", argv[0], argv[0]);
        return 1;
    }
    printf("Aufruf: %s status | bind | unbind <InstanzId>\n", argv[0]);
    return 1;
}
