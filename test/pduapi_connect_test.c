/*
 * pduapi_connect_test.c - D-PDU-API-Verbindungstest (ISO 22900-2), nur Modulebene.
 * Ablauf: PDUConstruct -> PDUGetModuleIds -> PDUModuleConnect -> PDUGetStatus ->
 *         PDUGetVersion -> PDUModuleDisconnect -> PDUDestruct.
 * Legt keinen ComLogicalLink an und sendet nichts an ein Fahrzeug.
 * Schreibfrei nur zusammen mit vecomfw.ini [VAS5054] DebugNoLoad=3 (verhindert das Flashen der VCI-Firmware).
 * Aufruf: pduapi_connect_test.exe [Pfad\PDUAPI_SoftingAG_1.20.042.dll]
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef unsigned long UNUM32;
#define PDU_ID_UNDEF 0xFFFFFFFEu

typedef struct {
    UNUM32 ModuleTypeId;
    UNUM32 hMod;
    char  *pVendorModuleName;
    char  *pVendorAdditionalInfo;
    UNUM32 ModuleStatus;
} PDU_MODULE_DATA;

typedef struct {
    UNUM32 ItemType;
    UNUM32 NumEntries;
    PDU_MODULE_DATA *pModuleData;
} PDU_MODULE_ITEM;

typedef struct {
    UNUM32 MVCI_Part1StandardVersion;
    UNUM32 MVCI_Part2StandardVersion;
    UNUM32 HwSerialNumber;
    char   HwName[64];
    UNUM32 HwVersion;
    UNUM32 HwDate;
    UNUM32 HwInterfaceVersion;
    char   FwName[64];
    UNUM32 FwVersion;
    UNUM32 FwDate;
    char   VendorName[64];
    char   PDUApiSwName[64];
    UNUM32 PDUApiSwVersion;
    UNUM32 PDUApiSwDate;
    BYTE   reserve[256];
} PDU_VERSION_DATA;

typedef UNUM32 (__stdcall *PConstruct)(char *, void *);
typedef UNUM32 (__stdcall *PDestruct)(void);
typedef UNUM32 (__stdcall *PGetModuleIds)(PDU_MODULE_ITEM **);
typedef UNUM32 (__stdcall *PModuleConnect)(UNUM32);
typedef UNUM32 (__stdcall *PModuleDisconnect)(UNUM32);
typedef UNUM32 (__stdcall *PGetVersion)(UNUM32, PDU_VERSION_DATA *);
typedef UNUM32 (__stdcall *PGetStatus)(UNUM32, UNUM32, UNUM32, UNUM32 *, UNUM32 *, UNUM32 *);
typedef UNUM32 (__stdcall *PDestroyItem)(void *);

static void stamp(const char *what, UNUM32 rc, DWORD t0)
{
    printf("[%6lu ms] %-22s rc=0x%08lX%s\n", GetTickCount() - t0, what, rc, rc ? "  <-- Fehler" : "");
}

int main(int argc, char **argv)
{
    const char *dll = argc > 1 ? argv[1]
        : "C:\\Program Files (x86)\\Softing\\D-PDU API\\1.20.042\\vecom\\PDUAPI_SoftingAG_1.20.042.dll";
    char dir[MAX_PATH];
    strncpy(dir, dll, sizeof(dir) - 1); dir[sizeof(dir) - 1] = 0;
    char *bs = strrchr(dir, '\\');
    if (bs) { *bs = 0; SetDllDirectoryA(dir); SetCurrentDirectoryA(dir); }

    HMODULE m = LoadLibraryA(dll);
    if (!m) { printf("LoadLibrary(%s) Fehler %lu\n", dll, GetLastError()); return 1; }
    PConstruct        Construct   = (PConstruct)GetProcAddress(m, "PDUConstruct");
    PDestruct         Destruct    = (PDestruct)GetProcAddress(m, "PDUDestruct");
    PGetModuleIds     GetModIds   = (PGetModuleIds)GetProcAddress(m, "PDUGetModuleIds");
    PModuleConnect    ModConnect  = (PModuleConnect)GetProcAddress(m, "PDUModuleConnect");
    PModuleDisconnect ModDisc     = (PModuleDisconnect)GetProcAddress(m, "PDUModuleDisconnect");
    PGetVersion       GetVersion  = (PGetVersion)GetProcAddress(m, "PDUGetVersion");
    PGetStatus        GetStatus   = (PGetStatus)GetProcAddress(m, "PDUGetStatus");
    PDestroyItem      DestroyItem = (PDestroyItem)GetProcAddress(m, "PDUDestroyItem");
    if (!Construct || !Destruct || !GetModIds || !ModConnect || !ModDisc || !GetVersion || !GetStatus || !DestroyItem) {
        printf("Exporte fehlen\n"); return 1;
    }

    DWORD t0 = GetTickCount();
    UNUM32 rc = Construct(NULL, NULL);
    stamp("PDUConstruct", rc, t0);
    if (rc) return 2;

    PDU_MODULE_ITEM *mods = NULL;
    rc = GetModIds(&mods);
    stamp("PDUGetModuleIds", rc, t0);
    UNUM32 hMod = PDU_ID_UNDEF, i;
    if (!rc && mods) {
        for (i = 0; i < mods->NumEntries; i++) {
            PDU_MODULE_DATA *d = &mods->pModuleData[i];
            printf("   Modul %lu: TypeId=%lu hMod=0x%lX Status=0x%lX Name='%s' Info='%s'\n", i,
                   d->ModuleTypeId, d->hMod, d->ModuleStatus,
                   d->pVendorModuleName ? d->pVendorModuleName : "",
                   d->pVendorAdditionalInfo ? d->pVendorAdditionalInfo : "");
            if (hMod == PDU_ID_UNDEF && d->pVendorModuleName && strstr(d->pVendorModuleName, "5054"))
                hMod = d->hMod;
        }
        if (hMod == PDU_ID_UNDEF && mods->NumEntries) hMod = mods->pModuleData[0].hMod;
        DestroyItem(mods);
    }
    if (hMod == PDU_ID_UNDEF) { printf("Kein Modul gefunden.\n"); Destruct(); return 3; }

    printf("PDUModuleConnect(0x%lX) ...\n", hMod);
    rc = ModConnect(hMod);
    stamp("PDUModuleConnect", rc, t0);

    UNUM32 st = 0, ts = 0, extra = 0;
    UNUM32 rc2 = GetStatus(hMod, PDU_ID_UNDEF, PDU_ID_UNDEF, &st, &ts, &extra);
    stamp("PDUGetStatus", rc2, t0);
    printf("   Modulstatus=0x%lX Extra=0x%lX\n", st, extra);

    if (!rc) {
        PDU_VERSION_DATA v;
        memset(&v, 0, sizeof(v));
        rc2 = GetVersion(hMod, &v);
        stamp("PDUGetVersion", rc2, t0);
        if (!rc2) {
            printf("   HW: '%s' Ver 0x%lX Datum 0x%lX Seriennr. %lu IF-Ver 0x%lX\n", v.HwName, v.HwVersion,
                   v.HwDate, v.HwSerialNumber, v.HwInterfaceVersion);
            printf("   FW: '%s' Ver 0x%lX Datum 0x%lX\n", v.FwName, v.FwVersion, v.FwDate);
            printf("   API: '%s' / '%s' Ver 0x%lX Datum 0x%lX\n", v.VendorName, v.PDUApiSwName,
                   v.PDUApiSwVersion, v.PDUApiSwDate);
        }
        rc2 = ModDisc(hMod);
        stamp("PDUModuleDisconnect", rc2, t0);
    }
    rc2 = Destruct();
    stamp("PDUDestruct", rc2, t0);
    return rc ? 4 : 0;
}
