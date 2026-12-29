/*
 * j2534_smoke_test.c - J2534-04.04-Smoketest gegen eine PassThru-DLL (32 Bit, stdcall).
 * Ablauf: PassThruOpen(NULL) -> ReadVersion -> READ_VBATT -> Connect(CAN, 500k) ->
 *         SET_CONFIG [DATA_RATE, LOOPBACK] -> Disconnect -> Close.
 * Sendet KEINE CAN-Botschaft.
 * Aufruf: j2534_smoke_test.exe [Pfad\PassThru.dll]
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

typedef long (__stdcall *POpen)(void *, unsigned long *);
typedef long (__stdcall *PClose)(unsigned long);
typedef long (__stdcall *PConnect)(unsigned long, unsigned long, unsigned long, unsigned long, unsigned long *);
typedef long (__stdcall *PDisconnect)(unsigned long);
typedef long (__stdcall *PIoctl)(unsigned long, unsigned long, void *, void *);
typedef long (__stdcall *PReadVersion)(unsigned long, char *, char *, char *);
typedef long (__stdcall *PGetLastError)(char *);

typedef struct { unsigned long Parameter, Value; } SCONFIG;
typedef struct { unsigned long NumOfParams; SCONFIG *ConfigPtr; } SCONFIG_LIST;

static PGetLastError GetLastErr;

static void show(const char *what, long rc, DWORD t0)
{
    char err[100] = "";
    if (rc && GetLastErr) GetLastErr(err);
    printf("[%6lu ms] %-26s rc=0x%02lX %s\n", GetTickCount() - t0, what, rc, err);
}

int main(int argc, char **argv)
{
    const char *dll = argc > 1 ? argv[1] : "C:\\Program Files (x86)\\VAS5054A_J2534\\vas5054a_j2534.dll";
    HMODULE m = LoadLibraryA(dll);
    if (!m) { printf("LoadLibrary(%s) Fehler %lu\n", dll, GetLastError()); return 1; }
    POpen Open = (POpen)GetProcAddress(m, "PassThruOpen");
    PClose Close = (PClose)GetProcAddress(m, "PassThruClose");
    PConnect Connect = (PConnect)GetProcAddress(m, "PassThruConnect");
    PDisconnect Disconnect = (PDisconnect)GetProcAddress(m, "PassThruDisconnect");
    PIoctl Ioctl = (PIoctl)GetProcAddress(m, "PassThruIoctl");
    PReadVersion ReadVersion = (PReadVersion)GetProcAddress(m, "PassThruReadVersion");
    GetLastErr = (PGetLastError)GetProcAddress(m, "PassThruGetLastError");
    if (!Open || !Close || !Connect || !Disconnect || !Ioctl || !ReadVersion) { printf("Exporte fehlen\n"); return 1; }

    DWORD t0 = GetTickCount();
    unsigned long dev = 0, ch = 0, mv = 0;
    long rc = Open(NULL, &dev);
    show("PassThruOpen(NULL)", rc, t0);
    if (rc) return 2;
    printf("   DeviceID=%lu\n", dev);

    char fw[80] = "", dllv[80] = "", api[80] = "";
    rc = ReadVersion(dev, fw, dllv, api);
    show("PassThruReadVersion", rc, t0);
    if (!rc) printf("   FW='%s' DLL='%s' API='%s'\n", fw, dllv, api);

    rc = Ioctl(dev, 0x03 /* READ_VBATT */, NULL, &mv);
    show("Ioctl READ_VBATT", rc, t0);
    if (!rc) printf("   VBATT=%lu mV\n", mv);

    static const struct { unsigned long proto, flags; const char *name; } var[] = {
        { 5, 0x800, "Connect CAN 0x800" }, { 5, 0x000, "Connect CAN 0x000" },
        { 5, 0x100, "Connect CAN 0x100" }, { 6, 0x000, "Connect ISO15765 0x000" },
        { 6, 0x800, "Connect ISO15765 0x800" },
    };
    int v;
    rc = -1;
    for (v = 0; v < 5; v++) {
        long r = Connect(dev, var[v].proto, var[v].flags, 500000, &ch);
        show(var[v].name, r, t0);
        if (!r) {
            if (rc) rc = 0;
            if (v > 0) { Disconnect(ch); continue; }
            break;
        }
    }
    if (!rc && v == 0) {
        printf("   ChannelID=%lu\n", ch);
        SCONFIG c[2] = { { 0x01 /* DATA_RATE */, 500000 }, { 0x03 /* LOOPBACK */, 1 } };
        SCONFIG_LIST l = { 2, c };
        show("Ioctl SET_CONFIG", Ioctl(ch, 0x02 /* SET_CONFIG */, &l, NULL), t0);
        if (argc > 2) {   /* Sende-/Echotest: UDS 22 F1 87 als Single Frame an 0x710 (Gateway, nur lesend) */
            typedef long (__stdcall *PWrite)(unsigned long, void *, unsigned long *, unsigned long);
            typedef long (__stdcall *PRead)(unsigned long, void *, unsigned long *, unsigned long);
            PWrite Write = (PWrite)GetProcAddress(m, "PassThruWriteMsgs");
            PRead Read = (PRead)GetProcAddress(m, "PassThruReadMsgs");
            static struct { unsigned long P, R, T, Ts, Ds, Ex; unsigned char D[4128]; } msg, rx[8];
            unsigned char fr[12] = { 0, 0, 0x07, 0x10, 0x03, 0x22, 0xF1, 0x87, 0x55, 0x55, 0x55, 0x55 };
            unsigned long n = 1, i;
            memset(&msg, 0, sizeof(msg)); msg.P = 5; msg.Ds = 12; memcpy(msg.D, fr, 12);
            show("WriteMsgs 710: 03 22 F1 87", Write(ch, &msg, &n, 100), t0);
            n = 8;
            show("ReadMsgs (2000 ms)", Read(ch, rx, &n, 2000), t0);
            for (i = 0; i < n; i++) {
                int k; printf("   RX[%lu] RxStatus=0x%lX ID=%02X%02X%02X%02X:", i, rx[i].R, rx[i].D[0], rx[i].D[1], rx[i].D[2], rx[i].D[3]);
                for (k = 4; k < (int)rx[i].Ds; k++) printf(" %02X", rx[i].D[k]);
                printf("\n");
            }
        }
        show("PassThruDisconnect", Disconnect(ch), t0);
    }
    show("PassThruClose", Close(dev), t0);
    return 0;
}
