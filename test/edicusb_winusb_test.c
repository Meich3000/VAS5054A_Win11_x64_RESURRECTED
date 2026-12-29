/*
 * edicusb_winusb_test.c - Smoketest fuer die WinUSB-Ersatz-edicusb.dll
 * Sendet keine Nutzdaten an das Geraet: nur Auflisten, Oeffnen (FW-Version), Kanaele
 * starten, EDIC_SYNC, Kanaele stoppen, Schliessen. Protokoll ueber EDICUSB_WINUSB_LOG.
 * Aufruf: edicusb_winusb_test.exe [Pfad\edicusb.dll]
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

typedef int   (__cdecl *PInit)(void);
typedef int   (__cdecl *PGetUsbEDICs)(BYTE *, int *);
typedef DWORD (__cdecl *POpen)(DWORD, DWORD);
typedef int   (__cdecl *PClose)(DWORD);
typedef int   (__cdecl *PStart)(DWORD, const BYTE *);
typedef int   (__cdecl *PStop)(DWORD);
typedef int   (__cdecl *PCtl)(DWORD, const BYTE *);
typedef int   (__cdecl *PRead)(DWORD, int, BYTE *, DWORD);

int main(int argc, char **argv)
{
    const char *dll = argc > 1 ? argv[1] : "edicusb.dll";
    HMODULE m = LoadLibraryA(dll);
    if (!m) { printf("LoadLibrary(%s) Fehler %lu\n", dll, GetLastError()); return 1; }
    PInit        Init        = (PInit)GetProcAddress(m, "Init");
    PGetUsbEDICs GetUsbEDICs = (PGetUsbEDICs)GetProcAddress(m, "GetUsbEDICs");
    POpen        OpenEDIChw  = (POpen)GetProcAddress(m, "OpenEDIChw");
    PClose       CloseEDIC   = (PClose)GetProcAddress(m, "CloseEDIC");
    PStart       StartCommGen = (PStart)GetProcAddress(m, "StartCommGen");
    PStop        StopComm    = (PStop)GetProcAddress(m, "StopCommunication");
    PCtl         Ctl         = (PCtl)GetProcAddress(m, "ControlCommandGen");
    PRead        ReadData    = (PRead)GetProcAddress(m, "ReadData");
    if (!Init || !GetUsbEDICs || !OpenEDIChw || !CloseEDIC || !StartCommGen || !StopComm || !Ctl || !ReadData) {
        printf("Exporte fehlen\n"); return 1;
    }
    printf("Init = %d\n", Init());

    BYTE list[4 * 0x42]; int n = 0, i;
    printf("GetUsbEDICs = %d, Anzahl %d\n", GetUsbEDICs(list, &n), n);
    for (i = 0; i < n; i++) {
        BYTE *e = list + i * 0x42;
        printf("  [%d] Name '%s'  Seriennr. '%s'  '%s'  PID 0x%04X\n", i, (char *)e, (char *)e + 0x10,
               (char *)e + 0x20, *(WORD *)(e + 0x40));
    }
    if (n == 0) { printf("Kein Geraet mit WinUSB-Bindung gefunden.\n"); return 2; }

    DWORD h = OpenEDIChw(0x0220, 0xFFFFFFFF);
    printf("OpenEDIChw = 0x%08lX\n", h);
    if (!h) return 3;

    HANDLE ev[4];
    BYTE p[4 + 16];
    *(USHORT *)p = 1; *(USHORT *)(p + 2) = 2;
    for (i = 0; i < 2; i++) {
        ev[2 * i]     = CreateEventA(NULL, FALSE, FALSE, NULL);  /* Data, automatisch */
        ev[2 * i + 1] = CreateEventA(NULL, TRUE, FALSE, NULL);   /* Error, manuell    */
        ((DWORD *)(p + 4))[2 * i]     = (DWORD)(ULONG_PTR)ev[2 * i];
        ((DWORD *)(p + 4))[2 * i + 1] = (DWORD)(ULONG_PTR)ev[2 * i + 1];
    }
    printf("StartCommGen(2 Kanaele) = %d\n", StartCommGen(h, p));

    Sleep(500);
    for (i = 0; i < 2; i++) {
        BYTE b[256];
        printf("  Kanal %d: Data-Event %s, Error-Event %s, ReadData = %d\n", i,
               WaitForSingleObject(ev[2 * i], 0) == WAIT_OBJECT_0 ? "gesetzt" : "-",
               WaitForSingleObject(ev[2 * i + 1], 0) == WAIT_OBJECT_0 ? "GESETZT" : "-",
               ReadData(h, i, b, sizeof(b)));
    }

    int ch0 = 0;
    BYTE cc[8] = { 1 };
    *(int **)(cc + 4) = &ch0;
    printf("ControlCommandGen(EDIC_SYNC, Kanal 0) = %d\n", Ctl(h, cc));
    Sleep(200);
    printf("  Kanal 0 Error-Event nach SYNC: %s\n",
           WaitForSingleObject(ev[1], 0) == WAIT_OBJECT_0 ? "GESETZT" : "-");

    printf("StopCommunication = %d\n", StopComm(h));
    printf("CloseEDIC = %d\n", CloseEDIC(h));
    FreeLibrary(m);
    return 0;
}
