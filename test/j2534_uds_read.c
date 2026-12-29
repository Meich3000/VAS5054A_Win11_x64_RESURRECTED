/*
 * j2534_uds_read.c - liest per J2534 (rohes CAN, eigenes ISO-TP wie der VW-Layer) einen UDS-DID.
 * Nur lesende Dienste. Aufruf: j2534_uds_read.exe <dll> <req-id hex> <resp-id hex> <uds-hex ...>
 * Beispiel: j2534_uds_read.exe vas5054a_j2534.dll 710 77A 22 F1 87
 *
 * Erlaubte Dienste (erstes UDS-Byte), technisch durchgesetzt VOR LoadLibrary:
 *   0x22 ReadDataByIdentifier, 0x19 ReadDTCInformation, 0x3E TesterPresent,
 *   0x1A ReadEcuIdentification (KWP), 0x09 / 0x01 (OBD).
 * Anfrage max. 7 Byte (Single Frame), jedes Byte 00..FF.
 * J2534_REPEAT=n: n-mal Connect/Anfrage/Disconnect (wie der VW-Layer bei Steuergeraete-Proben).
 *
 * Exitcodes: 0 = ALLE Durchlaeufe mit vollstaendiger Antwort,
 *            1 = Aufruf falsch, LoadLibrary/Exporte, Open oder Connect fehlgeschlagen,
 *            2 = Dienst nicht erlaubt (abgelehnt, nichts geoeffnet),
 *            3 = mindestens ein Durchlauf ohne vollstaendige Antwort.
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

/* Whitelist der nur lesenden Dienste (erstes Nutzbyte) */
static int sid_allowed(unsigned char sid)
{
    return sid == 0x22 || sid == 0x19 || sid == 0x3E || sid == 0x1A || sid == 0x09 || sid == 0x01;
}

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
    if (argc < 5) { printf("Aufruf: %s <dll> <req> <resp> <uds-bytes...>\n", argv[0]); return 1; }
    if (argc - 4 > 7) { printf("Anfrage zu lang: max. 7 Byte (Single Frame)\n"); return 1; }
    unsigned char uds[64]; int n = 0, i;
    for (i = 4; i < argc; i++) {
        char *e; unsigned long b = strtoul(argv[i], &e, 16);
        if (e == argv[i] || *e || b > 0xFF) { printf("Ungueltiges Byte '%s'\n", argv[i]); return 1; }
        uds[n++] = (unsigned char)b;
    }
    if (!sid_allowed(uds[0])) {
        printf("Dienst 0x%02X nicht erlaubt - nur lesende Dienste 22, 19, 3E, 1A, 09, 01. Abbruch.\n", uds[0]);
        return 2;
    }

    HMODULE h = LoadLibraryA(argv[1]);
    if (!h) { printf("LoadLibrary Fehler %lu\n", GetLastError()); return 1; }
    POpen Open = (POpen)GetProcAddress(h, "PassThruOpen"); PClose Close = (PClose)GetProcAddress(h, "PassThruClose");
    PConnect Connect = (PConnect)GetProcAddress(h, "PassThruConnect"); PDisconnect Disc = (PDisconnect)GetProcAddress(h, "PassThruDisconnect");
    PFilter Filter = (PFilter)GetProcAddress(h, "PassThruStartMsgFilter");
    Write = (PRW)GetProcAddress(h, "PassThruWriteMsgs"); Read = (PRW)GetProcAddress(h, "PassThruReadMsgs");
    if (!Open || !Close || !Connect || !Disc || !Filter || !Write || !Read) { printf("Exporte fehlen\n"); return 1; }
    unsigned long req = strtoul(argv[2], NULL, 16), resp = strtoul(argv[3], NULL, 16), dev, fid;
    if (Open(NULL, &dev)) { printf("Open fehlgeschlagen\n"); return 1; }
    int rep = getenv("J2534_REPEAT") ? atoi(getenv("J2534_REPEAT")) : 1, r, good = 0, connfail = 0;
    if (rep < 1) rep = 1;
    for (r = 0; r < rep; r++) {
    DWORD tc = GetTickCount();
    if (Connect(dev, 5, 0x800, 500000, &ch)) { printf("Connect fehlgeschlagen (Durchlauf %d)\n", r + 1); connfail = 1; break; }
    printf("Connect %lu ms\n", GetTickCount() - tc);
    PT_MSG mask, pat; memset(&mask, 0, sizeof(mask)); memset(&pat, 0, sizeof(pat)); mask.P = pat.P = 5; mask.Ds = pat.Ds = 4;
    Filter(ch, 1, &mask, &pat, NULL, &fid);
    unsigned char sf[8]; sf[0] = (unsigned char)n; memcpy(sf + 1, uds, n);
    DWORD ts = GetTickCount();
    send_frame(req, sf, n + 1);
    unsigned char buf[4096]; int total = -1, have = 0, done = 0;
    while (!done && GetTickCount() - ts < 3000) {
        PT_MSG rx[8]; unsigned long k = 8, j;
        if (Read(ch, rx, &k, 200) != 0) continue;
        for (j = 0; j < k; j++) {
            unsigned long id = ((unsigned long)rx[j].D[0] << 24) | ((unsigned long)rx[j].D[1] << 16) | ((unsigned long)rx[j].D[2] << 8) | rx[j].D[3];
            unsigned char *d = rx[j].D + 4;
            if (rx[j].R & 1 || id != resp) continue;
            int pci = d[0] >> 4;
            if (pci == 0) { total = d[0] & 0xF; memcpy(buf, d + 1, total); have = total; done = 1; }
            else if (pci == 1) {
                total = ((d[0] & 0xF) << 8) | d[1]; memcpy(buf, d + 2, 6); have = 6;
                unsigned char fc[3] = { 0x30, 0x00, 0x00 }; send_frame(req, fc, 3);
            } else if (pci == 2 && total > 0) {
                int c = total - have; if (c > 7) c = 7; memcpy(buf + have, d + 1, c); have += c;
                if (have >= total) done = 1;
            }
            if (done && total >= 3 && buf[0] == 0x7F && buf[2] == 0x78) { done = 0; total = -1; have = 0; printf("  (0x78 Antwort ausstehend)\n"); }
        }
    }
    printf("%03lX -> %03lX nach %lu ms: ", req, resp, GetTickCount() - ts);
    if (!done) printf("KEINE vollstaendige Antwort (%d/%d)\n", have, total);
    else {
        for (i = 0; i < total; i++) printf("%02X ", buf[i]);
        printf(" | \"");
        for (i = 3; i < total; i++) putchar(buf[i] >= 0x20 && buf[i] < 0x7F ? buf[i] : '.');
        printf("\"\n");
        good++;
    }
    Disc(ch);
    }
    Close(dev);
    if (rep > 1) printf("Durchlaeufe %d, davon vollstaendig %d\n", rep, good);
    if (connfail) return 1;
    return good == rep ? 0 : 3;
}
