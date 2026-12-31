/*
 * edicusb_winusb.c - WinUSB-Ersatz fuer Softing edicusb.dll (EDIC / VAS5054A)
 *
 * Bildet die 19 Exporte der Original-edicusb.dll (EDIC 6.4.x, x86, cdecl) nach,
 * spricht das Geraet aber ueber WinUSB statt ueber den Kerneltreiber edicusb7x64.sys an.
 * Kein ConManSrv, keine Named Pipes. Schnittstelle zur Interoperabilitaet analysiert.
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Bau (32 Bit):  i686-w64-mingw32-clang -O2 -shared -o edicusb.dll edicusb_winusb.c
 *                edicusb_winusb.def -lwinusb -lsetupapi -ladvapi32
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <winusb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

/* ------------------------------------------------------------------ Konstanten */
#define EDIC_VID        0x077E
#define MAX_HANDLES     64            /* Original: 0x40 Verbindungen            */
#define MAX_CHANNELS    4             /* Original: Kanalindex < 4               */
#define MAX_PIPES       8
#define RING_SIZE       0x20000       /* Treiber: 128-KiB-Ring je Kanal         */
#define URB_SIZE        0x11000       /* Treiber: Lese-URB 0x11000 Byte         */
#define TX_BUF_SIZE     0x11110       /* DLL: Sendepuffer 0x11024..0x22134      */
#define HANDLE_BASE     0x90000000u   /* 0x80000000 | 0x10000000 (USB-Typ)      */
#define HANDLE_MASK     0x0FFFFFFFu

/* ControlCommandGen-Codes (Original-DLL @0x10004d10) */
#define CC_EDIC_SYNC     1
#define CC_ENTER_SYSMODE 2
#define CC_POWER_DOWN    3
#define CC_POWER_UP      4

/* Herstellertabelle (Original-DLL @0x10019080) */
typedef struct { WORD pid; const char *prefix; const char *desc; } PidInfo;
static const PidInfo g_pidTable[] = {
    { 0x0150, "EUSB_",  "SOFTING AG EDICusb Interface" },
    { 0x0160, "EBLUE_", "SOFTING AG EDICblue Interface" },
    { 0x0210, "ESWT5_", "SOFTING AG EDIC-SWT5 Interface" },
    { 0x0220, "E5054_", "SOFTING AG VAS5054 Interface" },
    { 0x0230, "EDVCI_", "SOFTING AG DAF-VCI" },
    { 0x0170, "EWLAN_", "SOFTING AG EDICwlan Interface" },
    { 0x0240, "E5055",  "SOFTING AG VAS5055 Interface" },
    { 0x0180, "E3WL_",  "SOFTING Automotive Electronics GmbH EDIC3wl Interface" },
};
#define PID_COUNT (sizeof(g_pidTable) / sizeof(g_pidTable[0]))

/* ------------------------------------------------------------------ Strukturen */
struct Device;

typedef struct Channel {
    struct Device *dev;
    int     idx;
    UCHAR   epOut, epIn;
    HANDLE  dataEvt, errEvt;          /* vom Aufrufer, wie IOCTL 0x222034      */

    /* Empfang */
    HANDLE  thread;
    HMODULE selfRef;                  /* DLL-Referenz des Lesethreads           */
    BOOL    stuck;                    /* Lesethread hat nicht rechtzeitig beendet */
    HANDLE  stopEvt;                  /* manuell                                */
    HANDLE  resumeEvt;                /* automatisch, Gegendruck aufheben       */
    volatile LONG stop;
    CRITICAL_SECTION rxcs;
    BYTE   *ring;
    LONG    rd, wrCommitted, wrTemp;
    USHORT  rxSeq;
    LONG    rxRemain;
    BOOL    rxInMsg;
    BOOL    paused;
    BYTE   *urb;

    /* Senden */
    CRITICAL_SECTION txcs;
    USHORT  txSeq;
    DWORD   txLen;
    BYTE   *tx;
} Channel;

static volatile LONG g_stuckThreads;      /* Lesethreads, die sich nicht beenden liessen */

typedef struct Device {
    WORD    pid;
    DWORD   serial;
    char    path[512];
    HANDLE  file;
    WINUSB_INTERFACE_HANDLE wu;
    UCHAR   pipes[MAX_PIPES];
    int     nPipes;
    USHORT  fw;
    CRITICAL_SECTION cs;
    Channel *ch[MAX_CHANNELS];
    DWORD   appSize;
    void   *appData;
    int     appId;
} Device;

typedef struct {
    char path[512];
    char instId[256];
    WORD pid;
    char serial[16];
} DevEntry;

/* ------------------------------------------------------------------ Globale */
static CRITICAL_SECTION g_cs;
static CRITICAL_SECTION g_logcs;
static Device *g_slots[MAX_HANDLES];
static char  g_logFile[MAX_PATH];
static int   g_logLevel;

/* ------------------------------------------------------------------ Protokoll */
static void logf_(int level, const char *fmt, ...)
{
    if (g_logLevel < level || !g_logFile[0]) return;
    char line[1024];
    SYSTEMTIME st; GetLocalTime(&st);
    int n = _snprintf(line, sizeof(line), "%02u:%02u:%02u.%03u [%5lu] ",
                      st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, GetCurrentThreadId());
    va_list ap; va_start(ap, fmt);
    _vsnprintf(line + n, sizeof(line) - n - 2, fmt, ap);
    va_end(ap);
    line[sizeof(line) - 3] = 0;
    strcat(line, "\r\n");
    EnterCriticalSection(&g_logcs);
    HANDLE f = CreateFileA(g_logFile, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD w; WriteFile(f, line, (DWORD)strlen(line), &w, NULL); CloseHandle(f);
    }
    LeaveCriticalSection(&g_logcs);
}
#define LOG1(...) logf_(1, __VA_ARGS__)
#define LOG2(...) logf_(2, __VA_ARGS__)

static void loghex(const char *tag, int chan, const BYTE *b, DWORD n)
{
    if (g_logLevel < 3 || !g_logFile[0]) return;
    char s[3 * 48 + 1];
    DWORD m = n < 48 ? n : 48, i;
    for (i = 0; i < m; i++) sprintf(s + 3 * i, "%02X ", b[i]);
    s[3 * m] = 0;
    logf_(3, "%s ch%d len=%lu: %s%s", tag, chan, n, s, n > m ? "..." : "");
}

static void load_config(void)
{
    char v[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("EDICUSB_WINUSB_LOG", v, sizeof(v));
    if (n > 0 && n < sizeof(v)) {
        strcpy(g_logFile, v);
        g_logLevel = 2;
        n = GetEnvironmentVariableA("EDICUSB_WINUSB_LOGLEVEL", v, sizeof(v));
        if (n > 0 && n < sizeof(v)) g_logLevel = atoi(v);
        return;
    }
    /* DriverDataDir\edicdriver.ini, Abschnitt [EDICusbWinUSB] */
    HKEY k; char dir[MAX_PATH] = { 0 }; DWORD sz = sizeof(dir), type = 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Softing\\EdicDriver\\Installer", 0,
                      KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExA(k, "DriverDataDir", NULL, &type, (LPBYTE)dir, &sz) != ERROR_SUCCESS)
            dir[0] = 0;
        RegCloseKey(k);
    }
    if (!dir[0]) return;
    char ini[MAX_PATH];
    _snprintf(ini, sizeof(ini), "%s%sedicdriver.ini", dir,
              dir[strlen(dir) - 1] == '\\' ? "" : "\\");
    ini[sizeof(ini) - 1] = 0;
    GetPrivateProfileStringA("EDICusbWinUSB", "LogFile", "", g_logFile, sizeof(g_logFile), ini);
    g_logLevel = (int)GetPrivateProfileIntA("EDICusbWinUSB", "LogLevel", g_logFile[0] ? 1 : 0, ini);
}

/* ------------------------------------------------------------------ WinUSB-Helfer */
static BOOL wu_finish(Device *d, BOOL ok, OVERLAPPED *ov, DWORD *got, DWORD timeoutMs, UCHAR abortPipe)
{
    if (!ok && GetLastError() != ERROR_IO_PENDING) return FALSE;
    if (WaitForSingleObject(ov->hEvent, timeoutMs) != WAIT_OBJECT_0) {
        if (abortPipe) WinUsb_AbortPipe(d->wu, abortPipe);
        WinUsb_GetOverlappedResult(d->wu, ov, got, TRUE);
        SetLastError(ERROR_TIMEOUT);
        return FALSE;
    }
    return WinUsb_GetOverlappedResult(d->wu, ov, got, FALSE);
}

static BOOL wu_control(Device *d, UCHAR reqType, UCHAR req, USHORT val, USHORT idx,
                       BYTE *buf, USHORT len, DWORD *got)
{
    WINUSB_SETUP_PACKET sp;
    sp.RequestType = reqType; sp.Request = req; sp.Value = val; sp.Index = idx; sp.Length = len;
    OVERLAPPED ov = { 0 };
    ov.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    DWORD dummy = 0;
    BOOL ok = WinUsb_ControlTransfer(d->wu, sp, buf, len, NULL, &ov);
    ok = wu_finish(d, ok, &ov, got ? got : &dummy, 2000, 0);
    DWORD e = GetLastError();
    CloseHandle(ov.hEvent);
    SetLastError(e);
    return ok;
}

static BOOL wu_write(Device *d, UCHAR ep, const BYTE *buf, DWORD len)
{
    OVERLAPPED ov = { 0 };
    ov.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    DWORD got = 0;
    BOOL ok = WinUsb_WritePipe(d->wu, ep, (PUCHAR)buf, len, NULL, &ov);
    ok = wu_finish(d, ok, &ov, &got, 10000, ep);
    DWORD e = GetLastError();
    CloseHandle(ov.hEvent);
    if (ok && got != len) { ok = FALSE; e = ERROR_WRITE_FAULT; }
    SetLastError(e);
    return ok;
}

/* Vendor-IN-Request wie Treiber @0x1594c (bRequest 2 = FW-Version) und @0x158dc (bRequest 0) */
static BOOL vendor_in(Device *d, UCHAR req, USHORT *out)
{
    BYTE b[2] = { 0, 0 }; DWORD got = 0;
    BOOL ok = wu_control(d, 0xC0, req, 0, 0, b, 2, &got);
    if (out) *out = (USHORT)(b[0] | (b[1] << 8));
    LOG1("vendor_in bRequest=%u ok=%d got=%lu data=%02X %02X err=%lu", req, ok, got, b[0], b[1],
         ok ? 0 : GetLastError());
    return ok;
}

/* ------------------------------------------------------------------ Ring */
static LONG ring_used(const Channel *c, LONG upto)
{
    LONG u = upto - c->rd;
    return u < 0 ? u + RING_SIZE : u;
}

static LONG ring_free(const Channel *c)
{
    return RING_SIZE - ring_used(c, c->wrTemp);
}

static void ring_put(Channel *c, const BYTE *b, LONG n, BOOL commit)
{
    LONG w = c->wrTemp, first = RING_SIZE - w;
    if (n > first) {
        memcpy(c->ring + w, b, first);
        memcpy(c->ring, b + first, n - first);
        w = n - first;
    } else {
        memcpy(c->ring + w, b, n);
        w += n;
        if (w == RING_SIZE) w = 0;
    }
    c->wrTemp = w;
    if (commit) c->wrCommitted = w;
}

static void ring_reset(Channel *c)
{
    EnterCriticalSection(&c->rxcs);
    c->rd = c->wrCommitted = c->wrTemp = 0;
    c->rxSeq = 0; c->rxRemain = 0; c->rxInMsg = FALSE; c->paused = FALSE;
    LeaveCriticalSection(&c->rxcs);
}

/* Entrahmung wie Treiber @0x11394: [seq16][2 B][len16] + Nutzdaten, Fortsetzung ohne Kopf */
static BOOL rx_process(Channel *c, const BYTE *b, DWORD n)
{
    BOOL done = FALSE;
    if (n > RING_SIZE) return FALSE;
    EnterCriticalSection(&c->rxcs);
    if (!c->rxInMsg) {
        if (n == 0) {                          /* Treiber: Fehler; hier toleriert */
            LeaveCriticalSection(&c->rxcs);
            LOG2("rx ch%d: Leerpaket ausserhalb einer Nachricht ignoriert", c->idx);
            return TRUE;
        }
        if (n < 6) goto bad;
        USHORT seq = (USHORT)(b[0] | (b[1] << 8));
        if (seq != c->rxSeq) {
            LOG1("rx ch%d: Sequenz %u erwartet, %u erhalten", c->idx, c->rxSeq, seq);
            goto bad;
        }
        c->rxRemain = b[4] | (b[5] << 8);
        b += 6; n -= 6;
    }
    if ((LONG)n >= ring_free(c)) {             /* nie ungelesene Daten ueberschreiben */
        LOG1("rx ch%d: Ring voll (%lu Byte, frei %ld)", c->idx, n, ring_free(c));
        goto bad;
    }
    if ((LONG)n < c->rxRemain) {
        ring_put(c, b, (LONG)n, FALSE);
        c->rxRemain -= (LONG)n;
        c->rxInMsg = TRUE;
    } else if ((LONG)n == c->rxRemain) {
        ring_put(c, b, (LONG)n, TRUE);
        c->rxRemain = 0;
        c->rxInMsg = FALSE;
        c->rxSeq++;
        done = TRUE;
    } else {
        LOG1("rx ch%d: Ueberlaenge %lu > Rest %ld", c->idx, n, c->rxRemain);
        goto bad;
    }
    LeaveCriticalSection(&c->rxcs);
    if (done) SetEvent(c->dataEvt);
    return TRUE;
bad:
    LeaveCriticalSection(&c->rxcs);
    return FALSE;
}

static DWORD WINAPI rx_thread(LPVOID p)
{
    Channel *c = (Channel *)p;
    Device *d = c->dev;
    HMODULE self = c->selfRef;
    DWORD code = 0;
    OVERLAPPED ov = { 0 };
    ov.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    LOG2("rx ch%d: Thread gestartet, EP 0x%02X", c->idx, c->epIn);
    for (;;) {
        if (c->stop) break;
        EnterCriticalSection(&c->rxcs);
        /* Gegendruck wie Treiber - aber nur, wenn der Verbraucher Platz schaffen kann: Solange eine
           Nachricht noch unvollstaendig ist und nichts Fertiges im Ring liegt, wuerde eine Pause nie
           aufgeloest. Der Rest einer Nachricht (max. 65535 Byte) passt dann immer in den freien Ring. */
        if (ring_free(c) <= URB_SIZE && ring_used(c, c->wrCommitted) > 0) {
            c->paused = TRUE;
            LeaveCriticalSection(&c->rxcs);
            HANDLE w[2] = { c->stopEvt, c->resumeEvt };
            WaitForMultipleObjects(2, w, FALSE, INFINITE);
            continue;
        }
        LeaveCriticalSection(&c->rxcs);

        ResetEvent(ov.hEvent);
        DWORD got = 0;
        BOOL ok = WinUsb_ReadPipe(d->wu, c->epIn, c->urb, URB_SIZE, NULL, &ov);
        if (!ok && GetLastError() != ERROR_IO_PENDING) {
            LOG1("rx ch%d: ReadPipe Fehler %lu", c->idx, GetLastError());
            goto fail;
        }
        HANDLE w[2] = { ov.hEvent, c->stopEvt };
        if (WaitForMultipleObjects(2, w, FALSE, INFINITE) != WAIT_OBJECT_0) {
            WinUsb_AbortPipe(d->wu, c->epIn);
            WinUsb_GetOverlappedResult(d->wu, &ov, &got, TRUE);
            break;
        }
        if (!WinUsb_GetOverlappedResult(d->wu, &ov, &got, FALSE)) {
            if (c->stop) break;
            LOG1("rx ch%d: Lesen fehlgeschlagen %lu", c->idx, GetLastError());
            goto fail;
        }
        loghex("RX", c->idx, c->urb, got);
        if (!rx_process(c, c->urb, got)) goto fail;
    }
    CloseHandle(ov.hEvent);
    LOG2("rx ch%d: Thread beendet", c->idx);
    goto out;
fail:
    CloseHandle(ov.hEvent);
    if (c->errEvt) SetEvent(c->errEvt);              /* wie Treiber: Error-Event, Lesung stoppt */
    LOG1("rx ch%d: Error-Event gesetzt, Empfang gestoppt", c->idx);
    code = 1;
out:
    FreeLibraryAndExitThread(self, code);           /* Referenz aus chan_start_io freigeben */
    return code;
}

/* ------------------------------------------------------------------ Kanaele */
/* Gegenstueck zu IOCTL 0x222038 (Treiber @0x14380 / @0x10f2c):
   OUT abbrechen, SET_FEATURE(ENDPOINT_HALT) auf IN, 100 ms, IN-Lesung abbrechen */
static void chan_stop_io(Channel *c)
{
    Device *d = c->dev;
    if (!c->thread) return;
    /* Stop-Merker vor dem HALT setzen (Treiber @0x10f2c: Flag +0x34), sonst wertet der
       Lesethread den durch HALT abgebrochenen Transfer (Fehler 31) als Geraetefehler */
    InterlockedExchange(&c->stop, 1);
    WinUsb_AbortPipe(d->wu, c->epOut);
    if (!wu_control(d, 0x02, 0x03, 0x0000, c->epIn, NULL, 0, NULL))
        LOG1("ch%d: SET_FEATURE(HALT) auf 0x%02X nicht moeglich (%lu)", c->idx, c->epIn, GetLastError());
    Sleep(100);
    SetEvent(c->stopEvt);
    WinUsb_AbortPipe(d->wu, c->epIn);
    if (WaitForSingleObject(c->thread, 5000) != WAIT_OBJECT_0) {
        /* Thread laeuft noch: Puffer nicht freigeben (sonst Zugriff auf freigegebenen Speicher) */
        LOG1("ch%d: Lesethread nach 5 s nicht beendet, Puffer bleiben bestehen", c->idx);
        c->stuck = TRUE;
        InterlockedIncrement(&g_stuckThreads);
    }
    CloseHandle(c->thread);
    c->thread = NULL;
}

static BOOL reset_pipes(Channel *c)
{
    Device *d = c->dev;
    int i;
    for (i = 0; i < 4; i++) {                        /* Treiber @0x141a0: bis zu 4 Versuche */
        if (i > 0) Sleep(200);                       /* Treiber: Port-Reset + 200 ms */
        if (WinUsb_ResetPipe(d->wu, c->epOut) && WinUsb_ResetPipe(d->wu, c->epIn)) return TRUE;
        LOG1("ch%d: ResetPipe Versuch %d Fehler %lu", c->idx, i + 1, GetLastError());
    }
    return FALSE;
}

/* Gegenstueck zu IOCTL 0x222034 (Treiber @0x141a0) plus DLL @0x10003dd0 */
static BOOL chan_start_io(Channel *c)
{
    chan_stop_io(c);
    if (c->stuck) return FALSE;                      /* alter Lesethread lebt noch: kein zweiter auf demselben Puffer */
    EnterCriticalSection(&c->txcs);
    c->txSeq = 0xFFFF;
    c->txLen = 0;
    LeaveCriticalSection(&c->txcs);
    if (c->errEvt) ResetEvent(c->errEvt);
    if (!reset_pipes(c)) return FALSE;
    ring_reset(c);
    InterlockedExchange(&c->stop, 0);
    ResetEvent(c->stopEvt);
    ResetEvent(c->resumeEvt);
    /* Der Lesethread haelt eine eigene DLL-Referenz und gibt sie mit FreeLibraryAndExitThread frei:
       Die DLL wird so nie unter einem laufenden Thread entladen. */
    c->selfRef = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)(void *)rx_thread, &c->selfRef)) return FALSE;
    c->thread = CreateThread(NULL, 0, rx_thread, c, 0, NULL);
    if (!c->thread) { FreeLibrary(c->selfRef); c->selfRef = NULL; }
    return c->thread != NULL;
}

static void chan_free(Channel *c)
{
    if (!c) return;
    chan_stop_io(c);
    if (c->stuck) return;                            /* Thread lebt noch: Kanal bewusst nicht freigeben */
    if (c->stopEvt) CloseHandle(c->stopEvt);
    if (c->resumeEvt) CloseHandle(c->resumeEvt);
    DeleteCriticalSection(&c->rxcs);
    DeleteCriticalSection(&c->txcs);
    free(c->ring); free(c->urb); free(c->tx);
    free(c);
}

static Channel *chan_create(Device *d, int idx, HANDLE dataEvt, HANDLE errEvt)
{
    if (idx + 2 >= d->nPipes) {
        LOG1("ch%d: keine Pipes (nur %d vorhanden)", idx, d->nPipes);
        return NULL;
    }
    UCHAR out = d->pipes[idx], in = d->pipes[idx + 2];   /* Treiber: OUT = Pipe i, IN = Pipe i+2 */
    if ((out & 0x80) || !(in & 0x80)) {
        LOG1("ch%d: unerwartete Pipe-Richtung OUT=0x%02X IN=0x%02X", idx, out, in);
        return NULL;
    }
    Channel *c = (Channel *)calloc(1, sizeof(Channel));
    if (!c) return NULL;
    c->dev = d; c->idx = idx; c->epOut = out; c->epIn = in;
    c->dataEvt = dataEvt; c->errEvt = errEvt;
    c->ring = (BYTE *)malloc(RING_SIZE);
    c->urb = (BYTE *)malloc(URB_SIZE);
    c->tx = (BYTE *)malloc(TX_BUF_SIZE);
    c->stopEvt = CreateEventA(NULL, TRUE, FALSE, NULL);
    c->resumeEvt = CreateEventA(NULL, FALSE, FALSE, NULL);
    InitializeCriticalSection(&c->rxcs);
    InitializeCriticalSection(&c->txcs);
    if (!c->ring || !c->urb || !c->tx || !c->stopEvt || !c->resumeEvt) { chan_free(c); return NULL; }
    if (!chan_start_io(c)) {
        LOG1("ch%d: Start fehlgeschlagen", idx);
        chan_free(c);
        return NULL;
    }
    LOG1("ch%d: gestartet OUT=0x%02X IN=0x%02X", idx, out, in);
    return c;
}

/* ------------------------------------------------------------------ Geraetesuche */
static const PidInfo *pid_info(WORD pid)
{
    size_t i;
    for (i = 0; i < PID_COUNT; i++) if (g_pidTable[i].pid == pid) return &g_pidTable[i];
    return NULL;
}

static BOOL parse_guid(const char *s, GUID *g)
{
    char t[40]; int i, j = 0;
    while (*s && *s != '{') s++;
    if (*s != '{') return FALSE;
    for (s++, i = 0; *s && *s != '}' && j < 32; s++) if (*s != '-') t[j++] = *s;
    t[j] = 0;
    if (j != 32) return FALSE;
    char h[9];
    memcpy(h, t, 8); h[8] = 0; g->Data1 = strtoul(h, NULL, 16);
    memcpy(h, t + 8, 4); h[4] = 0; g->Data2 = (USHORT)strtoul(h, NULL, 16);
    memcpy(h, t + 12, 4); h[4] = 0; g->Data3 = (USHORT)strtoul(h, NULL, 16);
    for (i = 0; i < 8; i++) { memcpy(h, t + 16 + 2 * i, 2); h[2] = 0; g->Data4[i] = (BYTE)strtoul(h, NULL, 16); }
    return TRUE;
}

static BOOL interface_path(const GUID *g, const char *instId, char *path, size_t pathSize)
{
    BOOL found = FALSE;
    HDEVINFO hdi = SetupDiGetClassDevsA(g, instId, NULL, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
    if (hdi == INVALID_HANDLE_VALUE) return FALSE;
    SP_DEVICE_INTERFACE_DATA ifd; ifd.cbSize = sizeof(ifd);
    if (SetupDiEnumDeviceInterfaces(hdi, NULL, g, 0, &ifd)) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailA(hdi, &ifd, NULL, 0, &need, NULL);
        PSP_DEVICE_INTERFACE_DETAIL_DATA_A det = (PSP_DEVICE_INTERFACE_DETAIL_DATA_A)malloc(need);
        if (det) {
            det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
            if (SetupDiGetDeviceInterfaceDetailA(hdi, &ifd, det, need, NULL, NULL) &&
                strlen(det->DevicePath) < pathSize) {
                strcpy(path, det->DevicePath);
                found = TRUE;
            }
            free(det);
        }
    }
    SetupDiDestroyDeviceInfoList(hdi);
    return found;
}

/* Alle anwesenden Softing-Geraete (VID 077E) mit WinUSB-Bindung */
static int enum_devices(DevEntry *out, int max)
{
    int cnt = 0;
    HDEVINFO hdi = SetupDiGetClassDevsA(NULL, "USB", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (hdi == INVALID_HANDLE_VALUE) return 0;
    SP_DEVINFO_DATA dd; dd.cbSize = sizeof(dd);
    DWORD i;
    for (i = 0; cnt < max && SetupDiEnumDeviceInfo(hdi, i, &dd); i++) {
        char id[256], up[256], svc[64] = { 0 };
        if (!SetupDiGetDeviceInstanceIdA(hdi, &dd, id, sizeof(id), NULL)) continue;
        strcpy(up, id); CharUpperA(up);
        const char *v = strstr(up, "VID_077E&PID_");
        if (!v) continue;
        WORD pid = (WORD)strtoul(v + 13, NULL, 16);
        if (!pid_info(pid)) continue;
        if (!SetupDiGetDeviceRegistryPropertyA(hdi, &dd, SPDRP_SERVICE, NULL, (PBYTE)svc,
                                               sizeof(svc) - 1, NULL) || _stricmp(svc, "WinUSB") != 0) {
            LOG2("enum: %s Dienst '%s' (nicht WinUSB) uebersprungen", id, svc);
            continue;
        }
        HKEY k = SetupDiOpenDevRegKey(hdi, &dd, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (k == INVALID_HANDLE_VALUE) continue;
        char gs[512] = { 0 }; DWORD sz = sizeof(gs) - 2, type = 0;
        if (RegQueryValueExA(k, "DeviceInterfaceGUIDs", NULL, &type, (LPBYTE)gs, &sz) != ERROR_SUCCESS) {
            sz = sizeof(gs) - 2;
            if (RegQueryValueExA(k, "DeviceInterfaceGUID", NULL, &type, (LPBYTE)gs, &sz) != ERROR_SUCCESS)
                gs[0] = 0;
        }
        RegCloseKey(k);
        GUID g;
        if (!gs[0] || !parse_guid(gs, &g)) { LOG1("enum: %s ohne DeviceInterfaceGUID", id); continue; }
        DevEntry *e = &out[cnt];
        memset(e, 0, sizeof(*e));
        if (!interface_path(&g, id, e->path, sizeof(e->path))) { LOG1("enum: %s kein Interface-Pfad", id); continue; }
        strcpy(e->instId, id);
        e->pid = pid;
        const char *bs = strrchr(id, '\\');
        strncpy(e->serial, bs ? bs + 1 : "", sizeof(e->serial) - 1);
        LOG2("enum: %s -> %s", id, e->path);
        cnt++;
    }
    SetupDiDestroyDeviceInfoList(hdi);
    return cnt;
}

/* ------------------------------------------------------------------ Geraet oeffnen/schliessen */
static void dev_close(Device *d)
{
    int i;
    if (!d) return;
    for (i = 0; i < MAX_CHANNELS; i++) { chan_free(d->ch[i]); d->ch[i] = NULL; }
    if (g_stuckThreads) { LOG1("Geraet bleibt geoeffnet: ein Lesethread laeuft noch"); return; }   /* kein WinUsb_Free unter laufendem Thread */
    if (d->wu) WinUsb_Free(d->wu);
    if (d->file && d->file != INVALID_HANDLE_VALUE) CloseHandle(d->file);
    free(d->appData);
    DeleteCriticalSection(&d->cs);
    free(d);
}

static Device *dev_open(const DevEntry *e)
{
    Device *d = (Device *)calloc(1, sizeof(Device));
    if (!d) return NULL;
    InitializeCriticalSection(&d->cs);
    d->pid = e->pid;
    d->serial = strtoul(e->serial, NULL, 10);
    strcpy(d->path, e->path);
    d->file = CreateFileA(e->path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, NULL);
    if (d->file == INVALID_HANDLE_VALUE) { LOG1("open: CreateFile Fehler %lu", GetLastError()); dev_close(d); return NULL; }
    if (!WinUsb_Initialize(d->file, &d->wu)) { LOG1("open: WinUsb_Initialize Fehler %lu", GetLastError()); d->wu = NULL; dev_close(d); return NULL; }

    USB_INTERFACE_DESCRIPTOR ifd;
    if (!WinUsb_QueryInterfaceSettings(d->wu, 0, &ifd)) { LOG1("open: QueryInterfaceSettings %lu", GetLastError()); dev_close(d); return NULL; }
    UCHAR i;
    for (i = 0; i < ifd.bNumEndpoints && d->nPipes < MAX_PIPES; i++) {
        WINUSB_PIPE_INFORMATION pi;
        if (!WinUsb_QueryPipe(d->wu, 0, i, &pi)) continue;
        d->pipes[d->nPipes++] = pi.PipeId;
        ULONG zero = 0;
        UCHAR f = FALSE;
        WinUsb_SetPipePolicy(d->wu, pi.PipeId, PIPE_TRANSFER_TIMEOUT, sizeof(zero), &zero);
        if (!(pi.PipeId & 0x80))
            WinUsb_SetPipePolicy(d->wu, pi.PipeId, SHORT_PACKET_TERMINATE, sizeof(f), &f);
        LOG2("open: Pipe %u = EP 0x%02X Typ %d MaxPacket %u", i, pi.PipeId, pi.PipeType, pi.MaximumPacketSize);
    }
    UCHAR off = FALSE;
    WinUsb_SetPowerPolicy(d->wu, AUTO_SUSPEND, sizeof(off), &off);
    vendor_in(d, 0x02, &d->fw);                       /* FW-Version wie Treiber beim Start */
    LOG1("open: %s PID 0x%04X Seriennr. %lu FW 0x%04X, %d Pipes", e->instId, d->pid, d->serial, d->fw, d->nPipes);
    return d;
}

static Device *dev_from_handle(DWORD h)
{
    if ((h & 0xF0000000u) != HANDLE_BASE) return NULL;
    DWORD idx = h & HANDLE_MASK;
    if (idx >= MAX_HANDLES) return NULL;
    return g_slots[idx];
}

static Channel *chan_from(DWORD h, int chan)
{
    Device *d = dev_from_handle(h);
    if (!d || chan < 0 || chan >= MAX_CHANNELS) return NULL;
    return d->ch[chan];
}

/* ------------------------------------------------------------------ Exporte */
#define EXPORT __cdecl

int EXPORT Init(void) { return 1; }

int EXPORT OpenEDIC(void) { return 0; }

/* OpenEDIChw(PID, Seriennummer): PID 0 = beliebig, Seriennummer 0xFFFFFFFF = beliebig */
DWORD EXPORT OpenEDIChw(DWORD pid, DWORD serial)
{
    pid &= 0xFFFF;
    LOG1("-> OpenEDIChw(0x%lx, %lu)", pid, serial);
    DWORD ret = 0;
    int i, n;
    DevEntry list[16];
    EnterCriticalSection(&g_cs);
    for (i = 0; i < MAX_HANDLES; i++) {               /* schon offen -> gleicher Handle */
        Device *d = g_slots[i];
        if (d && (pid == 0 || d->pid == pid) && (serial == 0xFFFFFFFFu || d->serial == serial)) {
            ret = HANDLE_BASE | (DWORD)i;
            goto out;
        }
    }
    n = enum_devices(list, 16);
    for (i = 0; i < n; i++) {
        if (pid && list[i].pid != pid) continue;
        if (serial != 0xFFFFFFFFu && strtoul(list[i].serial, NULL, 10) != serial) continue;
        int s;
        for (s = 0; s < MAX_HANDLES && g_slots[s]; s++) ;
        if (s == MAX_HANDLES) break;
        Device *d = dev_open(&list[i]);
        if (!d) continue;
        g_slots[s] = d;
        ret = HANDLE_BASE | (DWORD)s;
        break;
    }
out:
    LeaveCriticalSection(&g_cs);
    LOG1("<- OpenEDIChw ret=0x%lx", ret);
    return ret;
}

int EXPORT CloseEDIC(DWORD h)
{
    LOG1("-> CloseEDIC(0x%lx)", h);
    EnterCriticalSection(&g_cs);
    Device *d = dev_from_handle(h);
    if (d) g_slots[h & HANDLE_MASK] = NULL;
    LeaveCriticalSection(&g_cs);
    dev_close(d);
    return 1;
}

/* Aufbau wie DLL @0x10004fc0: WORD Version, WORD Anzahl, dann je Kanal {Data-Event, Error-Event} */
int EXPORT StartCommGen(DWORD h, const BYTE *p)
{
    Device *d = dev_from_handle(h);
    if (!d || !p) return 0;
    int n = *(const USHORT *)(p + 2), i;
    const DWORD *ev = (const DWORD *)(p + 4);
    LOG1("-> StartCommGen(0x%lx, n=%d)", h, n);
    if (n > MAX_CHANNELS) return 0;
    EnterCriticalSection(&d->cs);
    for (i = 0; i < n; i++) if (d->ch[i]) { LeaveCriticalSection(&d->cs); return 0; }
    for (i = 0; i < n; i++) {
        d->ch[i] = chan_create(d, i, (HANDLE)(ULONG_PTR)ev[2 * i], (HANDLE)(ULONG_PTR)ev[2 * i + 1]);
        if (!d->ch[i]) {
            for (; i >= 0; i--) { chan_free(d->ch[i]); d->ch[i] = NULL; }
            LeaveCriticalSection(&d->cs);
            LOG1("<- StartCommGen ret=0");
            return 0;
        }
    }
    LeaveCriticalSection(&d->cs);
    LOG1("<- StartCommGen ret=1");
    return 1;
}

/* Altes Format (Original @0x100042d0): WORD Anzahl, WORD, DWORD Data[4], DWORD Error[4] */
int EXPORT StartCommunication(DWORD h, const BYTE *p)
{
    BYTE gen[4 + 8 * MAX_CHANNELS];
    if (!p) return 0;
    USHORT n = *(const USHORT *)p, i;
    if (n > MAX_CHANNELS) n = MAX_CHANNELS;
    *(USHORT *)gen = 1;
    *(USHORT *)(gen + 2) = n;
    for (i = 0; i < n; i++) {
        ((DWORD *)(gen + 4))[2 * i] = ((const DWORD *)(p + 4))[i];
        ((DWORD *)(gen + 4))[2 * i + 1] = ((const DWORD *)(p + 20))[i];
    }
    return StartCommGen(h, gen);
}

int EXPORT StopCommunication(DWORD h)
{
    Device *d = dev_from_handle(h);
    int i;
    LOG1("-> StopCommunication(0x%lx)", h);
    if (!d) return 0;
    EnterCriticalSection(&d->cs);
    for (i = 0; i < MAX_CHANNELS; i++) { chan_free(d->ch[i]); d->ch[i] = NULL; }
    LeaveCriticalSection(&d->cs);
    return 1;
}

/* Nicht blockierend: liefert bis zu size Byte aus dem Ring, 0 = nichts da, -1 = Fehler */
int EXPORT ReadData(DWORD h, int chan, BYTE *buf, DWORD size)
{
    Channel *c = chan_from(h, chan);
    if (!c || !buf) return -1;
    EnterCriticalSection(&c->rxcs);
    LONG avail = ring_used(c, c->wrCommitted);
    LONG n = (LONG)size < avail ? (LONG)size : avail;
    LONG first = RING_SIZE - c->rd;
    if (n > first) {
        memcpy(buf, c->ring + c->rd, first);
        memcpy(buf + first, c->ring, n - first);
        c->rd = n - first;
    } else if (n > 0) {
        memcpy(buf, c->ring + c->rd, n);
        c->rd += n;
        if (c->rd == RING_SIZE) c->rd = 0;
    }
    BOOL more = avail > n;
    BOOL resume = c->paused && (ring_free(c) > URB_SIZE || ring_used(c, c->wrCommitted) == 0);
    if (resume) c->paused = FALSE;
    LeaveCriticalSection(&c->rxcs);
    if (more) SetEvent(c->dataEvt);                 /* wie Treiber @0x106dc */
    if (resume) SetEvent(c->resumeEvt);
    if (n > 0) loghex("READ", chan, buf, (DWORD)n);
    return (int)n;
}

/* flags: Bit0 = Kopf voranstellen, Bit1..3 = Sendezeitpunkt (Original @0x10003ec0) */
int EXPORT WriteData(DWORD h, int chan, DWORD len, const BYTE *buf, DWORD size, DWORD flags)
{
    Channel *c = chan_from(h, chan);
    int ok = 1;
    if (!c || (size && !buf)) return 0;
    EnterCriticalSection(&c->txcs);
    if (c->txLen + 6 + size > TX_BUF_SIZE) { LeaveCriticalSection(&c->txcs); LOG1("tx ch%d: Puffer voll", chan); return 0; }
    if (flags & 1) {
        c->txSeq++;
        BYTE *t = c->tx + c->txLen;
        t[0] = (BYTE)c->txSeq; t[1] = (BYTE)(c->txSeq >> 8);
        t[2] = (BYTE)(chan & 1); t[3] = 0;
        t[4] = (BYTE)len; t[5] = (BYTE)(len >> 8);
        c->txLen += 6;
    }
    if (size) memcpy(c->tx + c->txLen, buf, size);
    c->txLen += size;
    if (((flags & 2) && !(flags & 4)) || ((flags & 4) && (flags & 8))) {
        loghex("TX", chan, c->tx, c->txLen);
        if (!wu_write(c->dev, c->epOut, c->tx, c->txLen)) {
            LOG1("tx ch%d: WritePipe Fehler %lu", chan, GetLastError());
            ok = 0;
        }
        c->txLen = 0;
    }
    LeaveCriticalSection(&c->txcs);
    return ok;
}

/* Aufbau wie DLL @0x10004d10: BYTE Kommando, ab +4 Zeiger auf int Kanal (nur SYNC) */
int EXPORT ControlCommandGen(DWORD h, const BYTE *p)
{
    Device *d = dev_from_handle(h);
    int i;
    if (!d || !p) return 0;
    LOG1("-> ControlCommand(0x%lx, %u)", h, p[0]);
    switch (p[0]) {
    case CC_EDIC_SYNC: {
        const int *pc = *(const int * const *)(p + 4);
        int chan = pc ? *pc : -1;
        Channel *c = (chan >= 0 && chan < MAX_CHANNELS) ? d->ch[chan] : NULL;
        if (!c) return 0;
        /* IOCTL 0x222008: IN anhalten, beide Pipes zuruecksetzen, Ring/Sequenz 0, Lesung neu */
        EnterCriticalSection(&d->cs);
        BOOL ok = chan_start_io(c);
        LeaveCriticalSection(&d->cs);
        LOG1("   EDIC_SYNC ch%d ok=%d", chan, ok);
        return ok ? 1 : 0;
    }
    case CC_ENTER_SYSMODE:
        EnterCriticalSection(&d->cs);
        for (i = 0; i < MAX_CHANNELS; i++) if (d->ch[i]) chan_stop_io(d->ch[i]);
        vendor_in(d, 0x00, NULL);                   /* IOCTL 0x222030 */
        for (i = 0; i < MAX_CHANNELS; i++) if (d->ch[i]) chan_start_io(d->ch[i]);
        LeaveCriticalSection(&d->cs);
        return 1;
    case CC_POWER_DOWN:                              /* Treiber: Power-IRP D4, unter WinUSB entfallen */
    case CC_POWER_UP:
    default:
        return 1;
    }
}

int EXPORT ControlCommand(DWORD h, const BYTE *p) { return ControlCommandGen(h, p); }

/* Original: CConManBase-Stubs, liefern 1 */
int EXPORT GetStatus(void) { return 1; }
int EXPORT WakeupDevice(void) { return 1; }
int EXPORT SuspendDevice(void) { return 1; }

int EXPORT GetAppData(DWORD h, DWORD *size, void *buf, int id)
{
    Device *d = dev_from_handle(h);
    if (!d || !size) return 0;
    int ret = 0;
    EnterCriticalSection(&d->cs);
    if (d->appData && d->appId == id && d->appSize <= *size) {
        *size = d->appSize;
        if (buf) memcpy(buf, d->appData, d->appSize);
        ret = 1;
    }
    LeaveCriticalSection(&d->cs);
    return ret;
}

int EXPORT SetAppData(DWORD h, DWORD size, const void *data)
{
    Device *d = dev_from_handle(h);
    if (!d) return 0;
    int ret = 0;
    EnterCriticalSection(&d->cs);
    free(d->appData); d->appData = NULL; d->appSize = 0; d->appId = 0;
    if (size == 0) ret = 1;
    else if (data && (d->appData = malloc(size)) != NULL) {
        memcpy(d->appData, data, size); d->appSize = size; ret = 1;
    }
    LeaveCriticalSection(&d->cs);
    return ret;
}

int EXPORT ClearAppData(DWORD h)
{
    return SetAppData(h, 0, NULL);
}

int EXPORT GetNumEDICusb(int *count)
{
    DevEntry list[16];
    if (!count) return 0;
    *count = enum_devices(list, 16);
    return 1;
}

/* Eintraege zu 0x42 Byte: Name[16], Seriennummer[16], Beschreibung[32], PID (WORD), max. 4 */
int EXPORT GetUsbEDICs(BYTE *buf, int *count)
{
    DevEntry list[4];
    int i, n;
    if (!buf || !count) return 0;
    n = enum_devices(list, 4);
    for (i = 0; i < n; i++) {
        BYTE *e = buf + i * 0x42;
        const PidInfo *pi = pid_info(list[i].pid);
        memset(e, 0, 0x42);
        strncpy((char *)e + 0x10, list[i].serial, 0x0F);
        _snprintf((char *)e, 0x0F, "%s%s", pi->prefix, list[i].serial);
        strncpy((char *)e + 0x20, pi->desc, 0x1F);
        *(WORD *)(e + 0x40) = list[i].pid;
    }
    *count = n;
    LOG1("GetUsbEDICs: %d Geraet(e)", n);
    return 1;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)inst;
    if (reason == DLL_PROCESS_ATTACH) {
        InitializeCriticalSection(&g_cs);
        InitializeCriticalSection(&g_logcs);
        load_config();
        LOG1("edicusb_winusb geladen (Prozess %lu)", GetCurrentProcessId());
    }
    /* DLL_PROCESS_DETACH: keine Aufraeumarbeit. Unter der Loader-Sperre darf nicht auf Threads
       gewartet werden; laufende Lesethreads halten ohnehin eine eigene DLL-Referenz. Offene Geraete
       schliesst der Aufrufer mit CloseDevice, beim Prozessende raeumt Windows auf. */
    (void)reserved;
    return TRUE;
}
