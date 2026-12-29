/*
 * j2534_seq_test.c - schickt eine Folge von Einzelframes (nur SF, max. 7 Byte) per J2534 und
 * protokolliert alle empfangenen Frames mit Zeitstempel. Nur fuer lesende/harmlose Dienste.
 * Aufruf: j2534_seq_test.exe <dll> <wartezeit-ms> <id:hexbytes> [<id:hexbytes> ...]
 * Beispiel: j2534_seq_test.exe vas5054a_j2534.dll 600 700:3E80 710:3E00
 * Mehrteilige Antworten: FF wird mit FC 30 00 00 an die Anfrage-ID des Schritts beantwortet.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { unsigned long P, R, T, Ts, Ds, Ex; unsigned char D[4128]; } PT_MSG;
typedef long (__stdcall *POpen)(void *, unsigned long *);
typedef long (__stdcall *PClose)(unsigned long);
typedef long (__stdcall *PConnect)(unsigned long, unsigned long, unsigned long, unsigned long, unsigned long *);
typedef long (__stdcall *PDisconnect)(unsigned long);
typedef long (__stdcall *PRW)(unsigned long, PT_MSG *, unsigned long *, unsigned long);
typedef long (__stdcall *PFilter)(unsigned long, unsigned long, PT_MSG *, PT_MSG *, PT_MSG *, unsigned long *);

static PRW Write, Read;
static unsigned long ch;
static DWORD g_t0;

static void send_frame(unsigned long id, const unsigned char *d, int n)
{
    PT_MSG m; unsigned long k = 1; int i;
    memset(&m, 0, sizeof(m)); m.P = 5; m.T = id > 0x7FF ? 0x100 : 0; m.Ds = 12;
    m.D[0] = (unsigned char)(id >> 24); m.D[1] = (unsigned char)(id >> 16); m.D[2] = (unsigned char)(id >> 8); m.D[3] = (unsigned char)id;
    for (i = 0; i < 8; i++) m.D[4 + i] = i < n ? d[i] : 0x55;
    Write(ch, &m, &k, 100);
}

int main(int argc, char **argv)
{
    if (argc < 4) { printf("Aufruf: %s <dll> <wartezeit-ms> <id:hexbytes> ...\n", argv[0]); return 1; }
    HMODULE h = LoadLibraryA(argv[1]);
    if (!h) { printf("LoadLibrary Fehler %lu\n", GetLastError()); return 1; }
    POpen Open = (POpen)GetProcAddress(h, "PassThruOpen"); PClose Close = (PClose)GetProcAddress(h, "PassThruClose");
    PConnect Connect = (PConnect)GetProcAddress(h, "PassThruConnect"); PDisconnect Disc = (PDisconnect)GetProcAddress(h, "PassThruDisconnect");
    PFilter Filter = (PFilter)GetProcAddress(h, "PassThruStartMsgFilter");
    Write = (PRW)GetProcAddress(h, "PassThruWriteMsgs"); Read = (PRW)GetProcAddress(h, "PassThruReadMsgs");
    DWORD wait = strtoul(argv[2], NULL, 10);
    unsigned long dev, fid;
    if (Open(NULL, &dev) || Connect(dev, 5, 0x800, 500000, &ch)) { printf("Open/Connect fehlgeschlagen\n"); return 2; }
    PT_MSG mask, pat; memset(&mask, 0, sizeof(mask)); memset(&pat, 0, sizeof(pat)); mask.P = pat.P = 5; mask.Ds = pat.Ds = 4;
    Filter(ch, 1, &mask, &pat, NULL, &fid);
    g_t0 = GetTickCount();
    int a;
    for (a = 3; a < argc; a++) {
        char *c = strchr(argv[a], ':'); if (!c) continue;
        unsigned long id = strtoul(argv[a], NULL, 16);
        unsigned char uds[8]; int n = 0; const char *p = c + 1;
        char *at = strchr(argv[a], '@');            /* id:bytes@ms = eigene Wartezeit fuer diesen Schritt */
        DWORD stepWait = at ? strtoul(at + 1, NULL, 10) : wait;
        while (p[0] && p[1] && p[0] != '@' && n < 7) { char hx[3] = { p[0], p[1], 0 }; uds[n++] = (unsigned char)strtoul(hx, NULL, 16); p += 2; }
        unsigned char sf[8]; sf[0] = (unsigned char)n; memcpy(sf + 1, uds, n);
        printf("%6lu ms  TX %03lX:", GetTickCount() - g_t0, id); { int i; for (i = 0; i < n; i++) printf(" %02X", uds[i]); } printf("\n");
        send_frame(id, sf, n + 1);
        DWORD ts = GetTickCount();
        while (GetTickCount() - ts < stepWait) {
            PT_MSG rx[8]; unsigned long k = 1, j;
            if (Read(ch, rx, &k, stepWait < 20 ? stepWait : 20) != 0) continue;
            for (j = 0; j < k; j++) {
                if (rx[j].R & 1) continue;   /* Echo */
                unsigned long rid = ((unsigned long)rx[j].D[0] << 24) | ((unsigned long)rx[j].D[1] << 16) | ((unsigned long)rx[j].D[2] << 8) | rx[j].D[3];
                unsigned char *d = rx[j].D + 4; int i;
                printf("%6lu ms  RX %03lX:", GetTickCount() - g_t0, rid);
                for (i = 0; i < (int)rx[j].Ds - 4; i++) printf(" %02X", d[i]);
                printf("\n");
                if ((d[0] >> 4) == 1) { unsigned char fc[3] = { 0x30, 0, 0 }; send_frame(id, fc, 3); }
            }
        }
    }
    Disc(ch); Close(dev);
    return 0;
}
