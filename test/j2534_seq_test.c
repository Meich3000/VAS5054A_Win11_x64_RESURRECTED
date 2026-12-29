/*
 * j2534_seq_test.c - schickt eine Folge von Einzelframes (nur SF, max. 7 Byte) per J2534 und
 * protokolliert alle empfangenen Frames mit Zeitstempel. Nur fuer lesende/harmlose Dienste.
 * Aufruf: j2534_seq_test.exe <dll> <wartezeit-ms> <id:hexbytes[@ms]> [<id:hexbytes[@ms]> ...]
 * Beispiel: j2534_seq_test.exe vas5054a_j2534.dll 600 700:3E80 710:3E00
 * Mehrteilige Antworten: FF wird mit FC 30 00 00 an die Anfrage-ID des Schritts beantwortet.
 *
 * Erlaubte Dienste (erstes Nutzbyte jedes Schritts), technisch durchgesetzt VOR LoadLibrary:
 *   0x22 ReadDataByIdentifier, 0x19 ReadDTCInformation, 0x3E TesterPresent,
 *   0x1A ReadEcuIdentification (KWP), 0x09 / 0x01 (OBD).
 * Alle Schritte werden vorab geprueft; ein einziger unzulaessiger Schritt bricht alles ab.
 *
 * Exitcodes: 0 = Folge gesendet,
 *            1 = Aufruf falsch, LoadLibrary/Exporte, Open oder Connect fehlgeschlagen,
 *            2 = Schritt ungueltig oder Dienst nicht erlaubt (abgelehnt, nichts geoeffnet).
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

/* Whitelist der nur lesenden Dienste (erstes Nutzbyte) */
static int sid_allowed(unsigned char sid)
{
    return sid == 0x22 || sid == 0x19 || sid == 0x3E || sid == 0x1A || sid == 0x09 || sid == 0x01;
}

/* Zerlegt "id:hexbytes[@ms]". Rueckgabe 0 = ungueltig. Dieselbe Funktion fuer Pruefung und Senden. */
static int parse_step(const char *arg, unsigned long *id, unsigned char *uds, int *n, DWORD *stepWait, DWORD wait)
{
    const char *c = strchr(arg, ':'); if (!c) return 0;
    const char *at = strchr(arg, '@');             /* id:bytes@ms = eigene Wartezeit fuer diesen Schritt */
    const char *p = c + 1;
    *id = strtoul(arg, NULL, 16);
    *stepWait = at ? strtoul(at + 1, NULL, 10) : wait;
    *n = 0;
    while (p[0] && p[1] && p[0] != '@' && *n < 7) { char hx[3] = { p[0], p[1], 0 }; uds[(*n)++] = (unsigned char)strtoul(hx, NULL, 16); p += 2; }
    return *n > 0;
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
    if (argc < 4) { printf("Aufruf: %s <dll> <wartezeit-ms> <id:hexbytes[@ms]> ...\n", argv[0]); return 1; }
    DWORD wait = strtoul(argv[2], NULL, 10);
    int a;
    for (a = 3; a < argc; a++) {                    /* alle Schritte pruefen, bevor irgendetwas geoeffnet wird */
        unsigned long id; unsigned char uds[8]; int n; DWORD sw;
        if (!parse_step(argv[a], &id, uds, &n, &sw, wait)) { printf("Schritt '%s' ungueltig (erwartet id:hexbytes[@ms]). Abbruch.\n", argv[a]); return 2; }
        if (!sid_allowed(uds[0])) {
            printf("Schritt '%s': Dienst 0x%02X nicht erlaubt - nur lesende Dienste 22, 19, 3E, 1A, 09, 01. Abbruch.\n", argv[a], uds[0]);
            return 2;
        }
    }

    HMODULE h = LoadLibraryA(argv[1]);
    if (!h) { printf("LoadLibrary Fehler %lu\n", GetLastError()); return 1; }
    POpen Open = (POpen)GetProcAddress(h, "PassThruOpen"); PClose Close = (PClose)GetProcAddress(h, "PassThruClose");
    PConnect Connect = (PConnect)GetProcAddress(h, "PassThruConnect"); PDisconnect Disc = (PDisconnect)GetProcAddress(h, "PassThruDisconnect");
    PFilter Filter = (PFilter)GetProcAddress(h, "PassThruStartMsgFilter");
    Write = (PRW)GetProcAddress(h, "PassThruWriteMsgs"); Read = (PRW)GetProcAddress(h, "PassThruReadMsgs");
    if (!Open || !Close || !Connect || !Disc || !Filter || !Write || !Read) { printf("Exporte fehlen\n"); return 1; }
    unsigned long dev, fid;
    if (Open(NULL, &dev)) { printf("Open fehlgeschlagen\n"); return 1; }
    if (Connect(dev, 5, 0x800, 500000, &ch)) { printf("Connect fehlgeschlagen\n"); Close(dev); return 1; }
    PT_MSG mask, pat; memset(&mask, 0, sizeof(mask)); memset(&pat, 0, sizeof(pat)); mask.P = pat.P = 5; mask.Ds = pat.Ds = 4;
    Filter(ch, 1, &mask, &pat, NULL, &fid);
    g_t0 = GetTickCount();
    for (a = 3; a < argc; a++) {
        unsigned long id; unsigned char uds[8]; int n; DWORD stepWait;
        parse_step(argv[a], &id, uds, &n, &stepWait, wait);   /* oben bereits geprueft */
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
