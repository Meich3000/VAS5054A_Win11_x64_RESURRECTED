/*
 * vas5054a_j2534.c - J2534-04.04-Schnittstelle (rohes CAN) fuer den VAS5054A auf Basis der
 * Softing D-PDU API 1.20.042 (ISO_15765_3_on_ISO_15765_2).
 *
 * Zweck: Die J2534-Anbindung der VW-Diagnose arbeitet mit rohem CAN und macht ISO-TP selbst.
 * Die D-PDU API 1.20.042 erlaubt fuer den VAS5054A nur ISO-TP. Diese DLL stellt rohes CAN bereit:
 * Sie setzt die ISO-TP-Frames zu UDS-Nachrichten zusammen, sendet sie ueber eine
 * D-PDU-ComLogicalLink je Steuergeraet und zerlegt die Antworten wieder in Frames.
 * Das Paar Anfrage-ID/Antwort-ID stammt aus ODX-Daten (vas5054a_j2534_pairs.ini).
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "pdu_min.h"

#define SHIM_VERSION "2.0.0"

/* ------------------------------------------------------------------ J2534 */
#define STATUS_NOERROR            0x00
#define ERR_NOT_SUPPORTED         0x01
#define ERR_INVALID_CHANNEL_ID    0x02
#define ERR_INVALID_PROTOCOL_ID   0x03
#define ERR_NULL_PARAMETER        0x04
#define ERR_FAILED                0x07
#define ERR_DEVICE_NOT_CONNECTED  0x08
#define ERR_INVALID_MSG           0x0A
#define ERR_EXCEEDED_LIMIT        0x0C
#define ERR_DEVICE_IN_USE         0x0E
#define ERR_INVALID_IOCTL_ID      0x0F
#define ERR_BUFFER_EMPTY          0x10
#define ERR_CHANNEL_IN_USE        0x14
#define ERR_INVALID_FILTER_ID     0x16
#define ERR_INVALID_DEVICE_ID     0x1A

#define PASS_FILTER     1
#define BLOCK_FILTER    2
#define CFG_LOOPBACK    0x03

#define PROTO_CAN       5
#define TX_MSG_TYPE     0x00000001
#define CAN_29BIT_ID    0x00000100

#define IOCTL_GET_CONFIG          0x01
#define IOCTL_SET_CONFIG          0x02
#define IOCTL_READ_VBATT          0x03
#define IOCTL_CLEAR_TX_BUFFER     0x07
#define IOCTL_CLEAR_RX_BUFFER     0x08
#define IOCTL_CLEAR_PERIODIC_MSGS 0x09
#define IOCTL_CLEAR_MSG_FILTERS   0x0A

typedef struct {
    unsigned long ProtocolID, RxStatus, TxFlags, Timestamp, DataSize, ExtraDataIndex;
    unsigned char Data[4128];
} PASSTHRU_MSG;
typedef struct { unsigned long Parameter, Value; } SCONFIG;
typedef struct { unsigned long NumOfParams; SCONFIG *ConfigPtr; } SCONFIG_LIST;

/* ------------------------------------------------------------------ Konfiguration */
#define MAX_PAIRS   1024
#define MAX_FUNCS   16
#define RXQ_SIZE    8192
#define MAX_REASM   32
#define MAX_SEG     32
#define MAX_LINKS   64

typedef struct { UNUM32 req, resp; } Pair;
static Pair   g_pairs[MAX_PAIRS];
static int    g_npairs;
static UNUM32 g_funcs[MAX_FUNCS];
static int    g_nfuncs;
static char   g_pduDll[MAX_PATH] = "C:\\Program Files (x86)\\Softing\\D-PDU API\\1.20.042\\vecom\\PDUAPI_SoftingAG_1.20.042.dll";
static char   g_moduleMatch[64] = "VAS5054";
static BYTE   g_filler = 0x55;
static char   g_logFile[MAX_PATH];
static int    g_logLevel;
static char   g_lastErr[80] = "";
static int    g_maxLinks = 16;
static int    g_preload[MAX_LINKS];
static int    g_npreload;
static int    g_funcViaPair = -1;   /* Paar, ueber dessen Link funktionale Anfragen gehen (Standard Gateway 0x710) */
static BYTE   g_lastSid[MAX_PAIRS];  /* SID der letzten physikalischen Anfrage je Paar */

/* J2534-Kanalzustand: Konfiguration (SET_CONFIG) und Nachrichtenfilter; bei jedem Connect zurueckgesetzt */
#define MAX_FILTERS 10
typedef struct { BOOL used; unsigned long type, len; BYTE mask[12], pat[12]; } MsgFilter;
static unsigned long g_cfg[0x40];
static MsgFilter     g_filters[MAX_FILTERS];

/* ------------------------------------------------------------------ D-PDU */
static HMODULE g_pduLib;
static T_PDUConstruct            pConstruct;
static T_PDUDestruct             pDestruct;
static T_PDUGetModuleIds         pGetModuleIds;
static T_PDUModuleConnect        pModuleConnect;
static T_PDUModuleDisconnect     pModuleDisconnect;
static T_PDUGetObjectId          pGetObjectId;
static T_PDUGetResourceIds       pGetResourceIds;
static T_PDUCreateComLogicalLink pCreateCLL;
static T_PDUDestroyComLogicalLink pDestroyCLL;
static T_PDUConnect              pConnect;
static T_PDUDisconnect           pDisconnect;
static T_PDUGetComParam          pGetComParam;
static T_PDUSetComParam          pSetComParam;
static T_PDUSetUniqueRespIdTable pSetURID;
static T_PDUStartComPrimitive    pStartCoP;
static T_PDUCancelComPrimitive   pCancelCoP;
static T_PDUGetEventItem         pGetEventItem;
static T_PDUDestroyItem          pDestroyItem;
static T_PDURegisterEventCallback pRegisterCb;
static T_PDUIoCtl                pIoCtl;
static T_PDUGetVersion           pGetVersion;

/* Eine ComLogicalLink je Steuergeraet: die VCI setzt nur fuer den ersten URID-Eintrag einen Empfangsfilter */
/* pi >= 0: physikalische Verbindung eines Paars. pi = -1: Sendeverbindung fuer funcId. */
typedef struct { BOOL used; int pi; UNUM32 funcId; UNUM32 hCLL, hRxCop; DWORD lastUse; } Link;
static Link g_links[MAX_LINKS];

static CRITICAL_SECTION g_cs;     /* Client-Seite: Queues, ISO-TP-Zustaende */
static CRITICAL_SECTION g_pcs;    /* D-PDU-Aufrufe und Link-Tabelle */
static CRITICAL_SECTION g_logcs;
static BOOL     g_open, g_chanOpen;
static unsigned long g_linksBaud;          /* Baudrate, mit der die offenen D-PDU-Verbindungen aufgebaut wurden */
static UNUM32   g_hMod = PDU_HANDLE_UNDEF;
static UNUM32   g_rscId = PDU_ID_UNDEF;
static UNUM32   g_baud = 500000;
static HANDLE   g_pduEvt, g_rxEvt, g_worker;
static volatile LONG g_stop;
static LARGE_INTEGER g_qpf, g_qp0;
static char     g_fwVersion[80] = "";

/* ------------------------------------------------------------------ Protokoll */
static void logf_(int lvl, const char *fmt, ...)
{
    if (g_logLevel < lvl || !g_logFile[0]) return;
    char line[1200]; SYSTEMTIME st; GetLocalTime(&st);
    int n = _snprintf(line, sizeof(line), "%02u:%02u:%02u.%03u [%5lu] ", st.wHour, st.wMinute, st.wSecond,
                      st.wMilliseconds, GetCurrentThreadId());
    va_list ap; va_start(ap, fmt); _vsnprintf(line + n, sizeof(line) - n - 3, fmt, ap); va_end(ap);
    line[sizeof(line) - 3] = 0; strcat(line, "\r\n");
    EnterCriticalSection(&g_logcs);
    HANDLE f = CreateFileA(g_logFile, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(f, line, (DWORD)strlen(line), &w, NULL); CloseHandle(f); }
    LeaveCriticalSection(&g_logcs);
}
#define LOG1(...) logf_(1, __VA_ARGS__)
#define LOG2(...) logf_(2, __VA_ARGS__)
#define LOG3(...) logf_(3, __VA_ARGS__)

static void hexs(char *out, const BYTE *b, int n)
{
    int i, m = n > 40 ? 40 : n;
    for (i = 0; i < m; i++) sprintf(out + 3 * i, "%02X ", b[i]);
    out[3 * m] = 0;
    if (n > m) strcat(out, "...");
}

static long fail(long code, const char *txt)
{
    strncpy(g_lastErr, txt, sizeof(g_lastErr) - 1);
    LOG1("Fehler 0x%02lX: %s", code, txt);
    return code;
}

static int pair_by_req(UNUM32 id)  { int i; for (i = 0; i < g_npairs; i++) if (g_pairs[i].req == id) return i; return -1; }
static int pair_by_resp(UNUM32 id) { int i; for (i = 0; i < g_npairs; i++) if (g_pairs[i].resp == id) return i; return -1; }
static BOOL is_func(UNUM32 id)     { int i; for (i = 0; i < g_nfuncs; i++) if (g_funcs[i] == id) return TRUE; return FALSE; }
static UNUM32 can_fmt(UNUM32 id)   { return id > 0x7FF ? 0x07 : 0x05; }  /* Formatcode der D-PDU API: 5 = 11 Bit, 7 = 29 Bit */

/* ------------------------------------------------------------------ INI */
static void load_config(HMODULE self)
{
    char ini[MAX_PATH], *bs, val[64], preload[256], funcvia[32];
    GetModuleFileNameA(self, ini, sizeof(ini));
    bs = strrchr(ini, '\\');
    strcpy(bs ? bs + 1 : ini, "vas5054a_j2534_pairs.ini");
    GetPrivateProfileStringA("Settings", "PduApiDll", g_pduDll, g_pduDll, sizeof(g_pduDll), ini);
    GetPrivateProfileStringA("Settings", "ModuleMatch", g_moduleMatch, g_moduleMatch, sizeof(g_moduleMatch), ini);
    GetPrivateProfileStringA("Settings", "FillerByte", "0x55", val, sizeof(val), ini);
    g_filler = (BYTE)strtoul(val, NULL, 0);
    GetPrivateProfileStringA("Settings", "LogFile", "", g_logFile, sizeof(g_logFile), ini);
    g_logLevel = (int)GetPrivateProfileIntA("Settings", "LogLevel", 0, ini);
    g_maxLinks = (int)GetPrivateProfileIntA("Settings", "MaxActivePairs", 16, ini);
    if (g_maxLinks < 1) g_maxLinks = 1;
    if (g_maxLinks > MAX_LINKS) g_maxLinks = MAX_LINKS;
    GetPrivateProfileStringA("Settings", "Preload", "0x710", preload, sizeof(preload), ini);
    GetPrivateProfileStringA("Settings", "FunctionalVia", "0x710", funcvia, sizeof(funcvia), ini);
    DWORD n = GetEnvironmentVariableA("VAS5054A_J2534_LOG", val, sizeof(val));
    if (n > 0 && n < sizeof(val)) { GetEnvironmentVariableA("VAS5054A_J2534_LOG", g_logFile, sizeof(g_logFile)); g_logLevel = 3; }

    char *sec = (char *)malloc(64 * 1024), *p;
    g_npairs = 0;
    if (sec && GetPrivateProfileSectionA("Pairs", sec, 64 * 1024, ini)) {
        for (p = sec; *p && g_npairs < MAX_PAIRS; p += strlen(p) + 1) {
            char *eq = strchr(p, '=');
            if (!eq || *p == ';') continue;
            g_pairs[g_npairs].req = strtoul(p, NULL, 0);
            g_pairs[g_npairs].resp = strtoul(eq + 1, NULL, 0);
            g_npairs++;
        }
    }
    g_nfuncs = 0;
    if (sec && GetPrivateProfileSectionA("Functional", sec, 64 * 1024, ini)) {
        for (p = sec; *p && g_nfuncs < MAX_FUNCS; p += strlen(p) + 1) {
            char *eq = strchr(p, '=');
            if (eq && *p != ';') g_funcs[g_nfuncs++] = strtoul(eq + 1, NULL, 0);
        }
    }
    free(sec);
    g_npreload = 0;
    { char *t = preload, *tok;
      while ((tok = strtok(t, ", ")) != NULL && g_npreload < g_maxLinks) {
          int pi = pair_by_req(strtoul(tok, NULL, 0)); t = NULL;
          if (pi >= 0) g_preload[g_npreload++] = pi;
      } }
    g_funcViaPair = pair_by_req(strtoul(funcvia, NULL, 0));
    LOG1("vas5054a_j2534 %s geladen: %d Paare, %d funktionale IDs, %d vorgeladen, max %d Links, INI %s",
         SHIM_VERSION, g_npairs, g_nfuncs, g_npreload, g_maxLinks, ini);
}

/* ------------------------------------------------------------------ Empfangsqueue zum Client */
typedef struct { ULONG rxStatus, ts, len; BYTE data[12]; } QFrame;
static QFrame g_rxq[RXQ_SIZE];
static int g_rxHead, g_rxTail;   /* unter g_cs */

static ULONG now_us(void)
{
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (ULONG)(((c.QuadPart - g_qp0.QuadPart) * 1000000) / g_qpf.QuadPart);
}

/* J2534-Filter fuer empfangene Frames: durchgelassen, wenn kein Sperrfilter und mindestens ein
   Durchlassfilter passt (ohne Durchlassfilter wird nichts empfangen). Aufrufer haelt g_cs. */
static BOOL filter_pass(const BYTE *data, int len)
{
    int i; unsigned long k; BOOL pass = FALSE;
    for (i = 0; i < MAX_FILTERS; i++) {
        const MsgFilter *f = &g_filters[i];
        if (!f->used || (int)f->len > len) continue;
        BOOL match = TRUE;
        for (k = 0; k < f->len && match; k++) if ((data[k] & f->mask[k]) != (f->pat[k] & f->mask[k])) match = FALSE;
        if (match && f->type == BLOCK_FILTER) return FALSE;
        if (match && f->type == PASS_FILTER) pass = TRUE;
    }
    return pass;
}

static void q_push(UNUM32 id, const BYTE *d, int dlc, ULONG rxStatus)
{
    if (rxStatus & TX_MSG_TYPE) { if (!g_cfg[CFG_LOOPBACK]) return; }   /* Echo nur bei LOOPBACK=1 */
    else {
        BYTE hdr[12]; int n = 4 + (dlc > 8 ? 8 : dlc);
        hdr[0] = (BYTE)(id >> 24); hdr[1] = (BYTE)(id >> 16); hdr[2] = (BYTE)(id >> 8); hdr[3] = (BYTE)id;
        memcpy(hdr + 4, d, n - 4);
        if (!filter_pass(hdr, n)) { LOG3("  Frame %08lX vom Filter verworfen", id); return; }
    }
    int next = (g_rxHead + 1) % RXQ_SIZE;
    if (next == g_rxTail) { LOG1("RX-Queue voll, Frame verworfen"); return; }
    QFrame *f = &g_rxq[g_rxHead];
    f->rxStatus = rxStatus | (id > 0x7FF ? CAN_29BIT_ID : 0);
    f->ts = now_us();
    f->data[0] = (BYTE)(id >> 24); f->data[1] = (BYTE)(id >> 16); f->data[2] = (BYTE)(id >> 8); f->data[3] = (BYTE)id;
    memcpy(f->data + 4, d, dlc);
    f->len = 4 + dlc;
    g_rxHead = next;
    if (g_logLevel >= 3) { char h[160]; hexs(h, d, dlc); LOG3("  -> Client %s %08lX: %s", rxStatus & TX_MSG_TYPE ? "ECHO" : "RX  ", id, h); }
    SetEvent(g_rxEvt);
}

static void q_push_padded(UNUM32 id, const BYTE *d, int n)
{
    BYTE f[8]; int i;
    memcpy(f, d, n);
    for (i = n; i < 8; i++) f[i] = g_filler;
    q_push(id, f, 8, 0);
}

/* ------------------------------------------------------------------ ISO-TP: Layer -> ECU */
typedef struct { BOOL used; UNUM32 id; int total, have; BYTE sn; DWORD lastTick; BYTE buf[4096]; } Reasm;
#define REASM_TIMEOUT_MS 1000   /* ISO 15765-2 N_Cr */
static Reasm g_reasm[MAX_REASM];

/* ------------------------------------------------------------------ ISO-TP: ECU -> Layer */
typedef struct Seg {
    BOOL used; UNUM32 respId, reqId;
    BYTE *data; int len, pos; BYTE sn; int bsLeft; BOOL waitFC; DWORD fcDeadline;
} Seg;
static Seg g_seg[MAX_SEG];

typedef struct Pend { struct Pend *next; UNUM32 respId; int len; BYTE data[1]; } Pend;
static Pend *g_pendHead, *g_pendTail;

static Seg *seg_find_resp(UNUM32 r) { int i; for (i = 0; i < MAX_SEG; i++) if (g_seg[i].used && g_seg[i].respId == r) return &g_seg[i]; return NULL; }
static Seg *seg_find_req(UNUM32 t)  { int i; for (i = 0; i < MAX_SEG; i++) if (g_seg[i].used && g_seg[i].reqId == t && g_seg[i].waitFC) return &g_seg[i]; return NULL; }

static void seg_emit_cf(Seg *s)
{
    while (s->pos < s->len) {
        BYTE f[8]; int n = s->len - s->pos; if (n > 7) n = 7;
        f[0] = (BYTE)(0x20 | (s->sn & 0x0F));
        memcpy(f + 1, s->data + s->pos, n);
        q_push_padded(s->respId, f, 1 + n);
        s->pos += n; s->sn++;
        if (s->bsLeft > 0 && --s->bsLeft == 0 && s->pos < s->len) {
            s->waitFC = TRUE; s->fcDeadline = GetTickCount() + 1000; return;
        }
    }
    free(s->data); memset(s, 0, sizeof(*s));
}

static void deliver_to_layer(UNUM32 respId, const BYTE *p, int len);

static void pend_flush(UNUM32 respId)
{
    /* so lange ausgeben, bis wieder eine mehrteilige Antwort dieser ID auf Flow Control wartet */
    while (!seg_find_resp(respId)) {
        Pend *prev = NULL, *q = g_pendHead;
        while (q && q->respId != respId) { prev = q; q = q->next; }
        if (!q) return;
        if (prev) prev->next = q->next; else g_pendHead = q->next;
        if (g_pendTail == q) g_pendTail = prev;
        deliver_to_layer(q->respId, q->data, q->len);
        free(q);
    }
}

static void deliver_to_layer(UNUM32 respId, const BYTE *p, int len)
{
    int pi = pair_by_resp(respId);
    if (len <= 0) return;
    if (seg_find_resp(respId)) {      /* auch kurze Antworten erst nach der laufenden mehrteiligen */
        Pend *q = (Pend *)malloc(sizeof(Pend) + len);
        if (!q) return;
        q->next = NULL; q->respId = respId; q->len = len; memcpy(q->data, p, len);
        if (g_pendTail) g_pendTail->next = q; else g_pendHead = q;
        g_pendTail = q;
        return;
    }
    if (len <= 7) {
        BYTE f[8]; f[0] = (BYTE)len; memcpy(f + 1, p, len);
        q_push_padded(respId, f, 1 + len);
        return;
    }
    int i; Seg *s = NULL;
    for (i = 0; i < MAX_SEG; i++) if (!g_seg[i].used) { s = &g_seg[i]; break; }
    if (!s || len > 4095) { LOG1("Zerlegung nicht moeglich (len %d)", len); return; }
    s->used = TRUE; s->respId = respId; s->reqId = pi >= 0 ? g_pairs[pi].req : 0;
    s->data = (BYTE *)malloc(len); memcpy(s->data, p, len); s->len = len;
    BYTE f[8]; f[0] = (BYTE)(0x10 | ((len >> 8) & 0x0F)); f[1] = (BYTE)len; memcpy(f + 2, p, 6);
    q_push(respId, f, 8, 0);
    s->pos = 6; s->sn = 1; s->waitFC = TRUE; s->fcDeadline = GetTickCount() + 1000;
}

/* ------------------------------------------------------------------ D-PDU-Hilfen (Aufrufer haelt g_pcs) */
static UNUM32 obj_id(UNUM32 type, const char *name)
{
    UNUM32 id = PDU_ID_UNDEF;
    UNUM32 rc = pGetObjectId(type, (CHAR8 *)name, &id);
    if (rc) { LOG1("PDUGetObjectId(0x%lX,%s) rc=0x%lX", type, name, rc); return PDU_ID_UNDEF; }
    return id;
}

static BOOL cp_set(UNUM32 hCLL, const char *name, UNUM32 value)
{
    UNUM32 id = obj_id(PDU_OBJT_COMPARAM, name);
    if (id == PDU_ID_UNDEF) return FALSE;
    PDU_PARAM_ITEM *it = NULL;
    UNUM32 rc = pGetComParam(g_hMod, hCLL, id, &it);
    if (rc || !it || !it->pComParamData) { LOG1("PDUGetComParam(%s) rc=0x%lX", name, rc); return FALSE; }
    switch (it->ComParamDataType) {
    case 0x101: case 0x102: *(BYTE *)it->pComParamData = (BYTE)value; break;
    case 0x103: case 0x104: *(WORD *)it->pComParamData = (WORD)value; break;
    case 0x105: case 0x106: *(UNUM32 *)it->pComParamData = value; break;
    default: LOG1("ComParam %s: Datentyp 0x%lX nicht unterstuetzt", name, it->ComParamDataType); pDestroyItem(it); return FALSE;
    }
    rc = pSetComParam(g_hMod, hCLL, it);
    pDestroyItem(it);
    LOG2("  [CLL %lu] %s = %lu (0x%lX) rc=0x%lX", hCLL, name, value, value, rc);
    return rc == 0;
}

/* URID-Tabelle mit genau einem Paar; UniqueRespIdentifier = Index in g_pairs */
/* URID-Tabelle mit einem Eintrag. pi >= 0: Paar aus der Tabelle. pi < 0: Sendeverbindung fuer die
   funktionale ID funcId (Anfrage- und Antwort-ID = funcId, empfaengt also nichts). */
static BOOL set_urid_single(UNUM32 hCLL, int pi, UNUM32 funcId)
{
    static const char *names[6] = { "CP_CanPhysReqFormat", "CP_CanPhysReqId", "CP_CanPhysReqExtAddr",
                                     "CP_CanRespUSDTFormat", "CP_CanRespUSDTId", "CP_CanRespUSDTExtAddr" };
    Pair fp = { funcId, funcId };
    const Pair *pr = pi >= 0 ? &g_pairs[pi] : &fp;
    UNUM32 v[6] = { can_fmt(pr->req), pr->req, 0, can_fmt(pr->resp), pr->resp, 0 };
    PDU_PARAM_ITEM it[6]; int k;
    for (k = 0; k < 6; k++) {
        it[k].ItemType = PDU_IT_PARAM;
        if ((it[k].ComParamId = obj_id(PDU_OBJT_COMPARAM, names[k])) == PDU_ID_UNDEF) return FALSE;
        it[k].ComParamDataType = PDU_PT_UNUM32;
        it[k].ComParamClass = PDU_PC_UNIQUE_ID;
        it[k].pComParamData = &v[k];
    }
    PDU_ECU_UNIQUE_RESP_DATA e = { pi >= 0 ? (UNUM32)pi : 0xFFFFFF00u, 6, it };
    PDU_UNIQUE_RESP_ID_TABLE_ITEM t = { PDU_IT_UNIQUE_RESP_ID_TABLE, 1, &e };
    UNUM32 rc = pSetURID(g_hMod, hCLL, &t);
    LOG2("  [CLL %lu] URID 0x%lX/0x%lX rc=0x%lX", hCLL, pr->req, pr->resp, rc);
    return rc == 0;
}

static UNUM32 start_rx_cop(UNUM32 hCLL)
{
    PDU_EXP_RESP_DATA er; memset(&er, 0, sizeof(er)); er.AcceptanceId = 1;
    PDU_COP_CTRL_DATA c; memset(&c, 0, sizeof(c));
    c.NumSendCycles = 0; c.NumReceiveCycles = -1; c.NumPossibleExpectedResponses = 1; c.pExpectedResponseArray = &er;
    UNUM32 h = PDU_HANDLE_UNDEF;
    UNUM32 rc = pStartCoP(g_hMod, hCLL, PDU_COPT_SENDRECV, 0, NULL, &c, (void *)1, &h);
    LOG2("  [CLL %lu] Empfaenger rc=0x%lX hCoP=0x%lX", hCLL, rc, h);
    return rc ? PDU_HANDLE_UNDEF : h;
}

static void __stdcall pdu_cb(UNUM32 evt, UNUM32 hMod, UNUM32 hCLL, void *t1, void *t2)
{
    (void)evt; (void)hMod; (void)hCLL; (void)t1; (void)t2;
    SetEvent(g_pduEvt);
}

static void link_close(Link *l)
{
    if (!l->used) return;
    if (l->hRxCop != PDU_HANDLE_UNDEF) pCancelCoP(g_hMod, l->hCLL, l->hRxCop);
    pDisconnect(g_hMod, l->hCLL);
    pDestroyCLL(g_hMod, l->hCLL);
    if (l->pi >= 0) LOG1("Link 0x%lX/0x%lX geschlossen", g_pairs[l->pi].req, g_pairs[l->pi].resp);
    else LOG1("Sendeverbindung funktional 0x%lX geschlossen", l->funcId);
    memset(l, 0, sizeof(*l));
}

/* Link oeffnen: ComLogicalLink, ComParams, URID (1 Eintrag), Connect, Empfaenger.
   pi >= 0: physikalisch fuer ein Paar. pi < 0: Sendeverbindung fuer die funktionale ID funcId.
   Die Softing-API wertet CP_RequestAddrMode=2 nicht aus (PCAN-Mitschnitt 2026-12-19: Anfrage ging
   physikalisch auf 0x710). Daher steht die funktionale ID als Anfrage-ID im URID-Eintrag; Antwort-ID
   = funcId, die Verbindung empfaengt also nichts. Die Antworten nehmen die physikalischen Links an
   und senden das Flow Control korrekt auf ihrer physikalischen Anfrage-ID. */
static Link *link_open(int pi, UNUM32 funcId)
{
    int i, lru = -1; Link *l = NULL; DWORD oldest = 0;
    int used = 0;
    for (i = 0; i < MAX_LINKS; i++) if (g_links[i].used && g_links[i].pi >= 0) used++;   /* Limit gilt fuer physikalische Links */
    if (pi < 0) used = 0;                                                                  /* Sendeverbindungen verdraengen nichts */
    for (i = 0; i < MAX_LINKS; i++) if (!g_links[i].used) { l = &g_links[i]; break; }
    if (used >= g_maxLinks || !l) {
        for (i = 0; i < MAX_LINKS; i++)
            if (g_links[i].used && g_links[i].pi >= 0 && g_links[i].pi != g_funcViaPair && (lru < 0 || g_links[i].lastUse < oldest)) { lru = i; oldest = g_links[i].lastUse; }
        if (lru < 0) return NULL;
        link_close(&g_links[lru]);
        l = &g_links[lru];
        used--;
    }
    BYTE cflag[4] = { 0, 0, 0, 0 };
    PDU_FLAG_DATA fl = { 4, cflag };
    UNUM32 h = PDU_HANDLE_UNDEF;
    UNUM32 rc = pCreateCLL(g_hMod, NULL, g_rscId, NULL, &h, &fl);
    if (rc) { LOG1("PDUCreateComLogicalLink rc=0x%lX", rc); return NULL; }
    pRegisterCb(g_hMod, h, pdu_cb);
    cp_set(h, "CP_Baudrate", g_baud);           /* nur der erste Link darf Bus-Parameter setzen */
    cp_set(h, "CP_RequestAddrMode", 1);
    cp_set(h, "CP_CanFillerByteHandling", 1);
    cp_set(h, "CP_CanFillerByte", g_filler);
    cp_set(h, "CP_BlockSize", 0);
    cp_set(h, "CP_StMin", 0);
    /* Vorgabe der Softing-API ist je 10 ms: Pause zwischen Flow Control und naechstem Folgerahmen (Cs) bzw. vor dem
       eigenen Flow Control (Br). Die VW-ODX-Daten setzen beide auf 0. STmin des Steuergeraets gilt weiterhin. */
    cp_set(h, "CP_Cs", 0);
    cp_set(h, "CP_Br", 0);
    cp_set(h, "CP_TesterPresentHandling", 0);
    cp_set(h, "CP_StartMsgIndEnable", 1);       /* Beginn einer mehrteiligen Antwort melden (fuer 0x78 an den Layer) */
    cp_set(h, "CP_TransmitIndEnable", 0);
    cp_set(h, "CP_RepeatReqCountApp", 0);
    if (!set_urid_single(h, pi, funcId) || (rc = pConnect(g_hMod, h)) != 0) {
        LOG1("Link 0x%lX: URID/Connect fehlgeschlagen rc=0x%lX", pi >= 0 ? g_pairs[pi].req : funcId, rc);
        pDestroyCLL(g_hMod, h); return NULL;
    }
    { PDU_COP_CTRL_DATA c; memset(&c, 0, sizeof(c)); UNUM32 hc; pStartCoP(g_hMod, h, PDU_COPT_UPDATEPARAM, 0, NULL, &c, NULL, &hc); }
    l->used = TRUE; l->pi = pi; l->funcId = pi >= 0 ? 0 : funcId; l->hCLL = h; l->lastUse = GetTickCount();
    l->hRxCop = pi >= 0 ? start_rx_cop(h) : PDU_HANDLE_UNDEF;
    if (pi >= 0 && l->hRxCop == PDU_HANDLE_UNDEF) {      /* ohne Empfaenger ist der Link nicht betriebsbereit */
        LOG1("Link 0x%lX: Empfaenger nicht gestartet, Link verworfen", g_pairs[pi].req);
        pDisconnect(g_hMod, h); pDestroyCLL(g_hMod, h); memset(l, 0, sizeof(*l));
        return NULL;
    }
    if (pi >= 0) LOG1("Link 0x%lX/0x%lX offen (CLL %lu, %d Links)", g_pairs[pi].req, g_pairs[pi].resp, h, used + 1);
    else LOG1("Sendeverbindung funktional 0x%lX offen (CLL %lu, %d Links)", funcId, h, used + 1);
    return l;
}

static Link *link_get(int pi)
{
    int i;
    for (i = 0; i < MAX_LINKS; i++) if (g_links[i].used && g_links[i].pi == pi) { g_links[i].lastUse = GetTickCount(); return &g_links[i]; }
    return link_open(pi, 0);
}

static Link *func_link_get(UNUM32 funcId)
{
    int i;
    for (i = 0; i < MAX_LINKS; i++) if (g_links[i].used && g_links[i].pi < 0 && g_links[i].funcId == funcId) return &g_links[i];
    return link_open(-1, funcId);
}

/* Nachricht an das Steuergeraet. Physikalisch ueber den Link des Paars, funktional ueber die
   Sendeverbindung der funktionalen ID (Antworten kommen auf den offenen physikalischen Links an).
   Die SID wird fuer ein eventuelles 7F xx 78 bei mehrteiliger Antwort gemerkt, ausser bei TesterPresent (0x3E):
   das laeuft neben der eigentlichen Anfrage und wird nie mehrteilig beantwortet. */
static BOOL backend_send(UNUM32 id, const BYTE *p, int len)
{
    PDU_COP_CTRL_DATA c; memset(&c, 0, sizeof(c));
    c.NumSendCycles = 1; c.NumReceiveCycles = 0;
    BOOL func = is_func(id), keepSid = len <= 0 || p[0] == 0x3E;
    UNUM32 hc = PDU_HANDLE_UNDEF, rc = 1;
    Link *l = NULL;
    EnterCriticalSection(&g_pcs);
    if (func) {
        int i;
        if (g_funcViaPair >= 0) link_get(g_funcViaPair);   /* Gateway-Antworten muessen empfangbar sein */
        l = func_link_get(id);
        for (i = 0; i < MAX_LINKS && !keepSid; i++) if (g_links[i].used && g_links[i].pi >= 0) g_lastSid[g_links[i].pi] = p[0];
    } else {
        int pi = pair_by_req(id);
        if (pi >= 0) { l = link_get(pi); if (!keepSid) g_lastSid[pi] = p[0]; }
    }
    if (l) rc = pStartCoP(g_hMod, l->hCLL, PDU_COPT_SENDRECV, (UNUM32)len, (UNUM8 *)p, &c, (void *)2, &hc);
    LeaveCriticalSection(&g_pcs);
    if (g_logLevel >= 2) { char hx[160]; hexs(hx, p, len); LOG2("ECU <- %08lX%s len %d: %s rc=0x%lX", id, func ? " (funktional)" : "", len, hx, rc); }
    return rc == 0;
}

/* ------------------------------------------------------------------ D-PDU-Ereignisse */
static void handle_result(PDU_EVENT_ITEM *ev)
{
    PDU_RESULT_DATA *r = (PDU_RESULT_DATA *)ev->pData;
    if (!r) return;
    UNUM32 urid = r->UniqueRespIdentifier;
    if (urid >= (UNUM32)g_npairs) { LOG3("Ergebnis ohne URID (0x%lX, %lu Byte) ignoriert", urid, r->NumDataBytes); return; }
    if (r->NumDataBytes && !r->pDataBytes) return;
    UNUM32 respId = g_pairs[urid].resp;
    BYTE rxf0 = (r->RxFlag.NumFlagBytes && r->RxFlag.pFlagData) ? r->RxFlag.pFlagData[0] : 0;
    BYTE rxf3 = (r->RxFlag.NumFlagBytes > 3 && r->RxFlag.pFlagData) ? r->RxFlag.pFlagData[3] : 0;
    if (r->NumDataBytes == 0) {
        /* Start-of-Message-Indication: mehrteilige Antwort laeuft. Dem Layer "Antwort ausstehend"
           (7F <SID> 78) geben, damit er P2* statt P2 wartet. SID = letzte Anfrage an dieses Paar. */
        LOG2("ECU -> %08lX Start-Indikation (RxFlag %02X..%02X)", respId, rxf0, rxf3);
        if (g_lastSid[urid] && g_chanOpen) {
            BYTE nrc[3] = { 0x7F, g_lastSid[urid], 0x78 };
            EnterCriticalSection(&g_cs); deliver_to_layer(respId, nrc, 3); LeaveCriticalSection(&g_cs);
        }
        return;
    }
    if (g_logLevel >= 2) { char hx[160]; hexs(hx, r->pDataBytes, (int)r->NumDataBytes); LOG2("ECU -> %08lX len %lu (RxFlag %02X..%02X): %s", respId, r->NumDataBytes, rxf0, rxf3, hx); }
    if (!g_chanOpen) return;
    EnterCriticalSection(&g_cs);
    deliver_to_layer(respId, r->pDataBytes, (int)r->NumDataBytes);
    LeaveCriticalSection(&g_cs);
}

static DWORD WINAPI worker(LPVOID self)
{
    while (!g_stop) {
        WaitForSingleObject(g_pduEvt, 20);
        if (g_stop) break;
        EnterCriticalSection(&g_cs);
        { int i; DWORD t = GetTickCount();
          for (i = 0; i < MAX_SEG; i++) if (g_seg[i].used && g_seg[i].waitFC && (LONG)(t - g_seg[i].fcDeadline) > 0) {
              UNUM32 r = g_seg[i].respId;
              LOG1("Kein FC vom Layer fuer %08lX, Zerlegung verworfen", r);
              free(g_seg[i].data); memset(&g_seg[i], 0, sizeof(Seg)); pend_flush(r);
          }
          for (i = 0; i < MAX_REASM; i++) if (g_reasm[i].used && t - g_reasm[i].lastTick > REASM_TIMEOUT_MS) {
              LOG1("Kein CF vom Layer auf %08lX innerhalb %d ms, Nachricht verworfen", g_reasm[i].id, REASM_TIMEOUT_MS);
              g_reasm[i].used = FALSE;
          } }
        LeaveCriticalSection(&g_cs);
        int li;
        for (li = 0; li < MAX_LINKS; li++) {
            for (;;) {
                PDU_EVENT_ITEM *ev = NULL; UNUM32 rc, hCLL; BOOL dead = FALSE;
                EnterCriticalSection(&g_pcs);
                if (!g_links[li].used) { LeaveCriticalSection(&g_pcs); break; }
                hCLL = g_links[li].hCLL;
                rc = pGetEventItem(g_hMod, hCLL, &ev);
                LeaveCriticalSection(&g_pcs);
                if (rc || !ev) break;
                switch (ev->ItemType) {
                case PDU_IT_RESULT: handle_result(ev); break;
                case PDU_IT_STATUS: {
                    UNUM32 st = ev->pData ? *(UNUM32 *)ev->pData : 0;
                    LOG3("  [CLL %lu] Status hCoP=0x%lX: 0x%lX", hCLL, ev->hCop, st);
                    EnterCriticalSection(&g_pcs);
                    if (g_links[li].used && ev->hCop == g_links[li].hRxCop && (st == PDU_COPST_FINISHED || st == PDU_COPST_CANCELLED) && !g_stop) {
                        g_links[li].hRxCop = start_rx_cop(hCLL);
                        if (g_links[li].hRxCop == PDU_HANDLE_UNDEF) dead = TRUE;
                    }
                    LeaveCriticalSection(&g_pcs);
                    break; }
                case PDU_IT_ERROR: {
                    PDU_ERROR_DATA *e = (PDU_ERROR_DATA *)ev->pData;
                    /* 0x100A7 (Filter-Hinweis nach Connect) ist bekannt und folgenlos; alles andere sichtbar machen */
                    if (e && e->ExtraErrorInfoId == 0x100A7) LOG2("  [CLL %lu] D-PDU-Hinweis 0x%lX extra 0x100A7", hCLL, e->ErrorCodeId);
                    else LOG1("[CLL %lu] D-PDU-Fehler hCoP=0x%lX: 0x%lX extra 0x%lX", hCLL, ev->hCop, e ? e->ErrorCodeId : 0, e ? e->ExtraErrorInfoId : 0);
                    break; }
                default: break;
                }
                pDestroyItem(ev);
                if (dead) {      /* ohne Empfaenger taub: schliessen, der naechste Sendeauftrag oeffnet den Link neu */
                    EnterCriticalSection(&g_pcs);
                    if (g_links[li].used && g_links[li].hCLL == hCLL) {
                        LOG1("[CLL %lu] Empfaenger nicht neu gestartet, Link wird geschlossen", hCLL);
                        link_close(&g_links[li]);
                    }
                    LeaveCriticalSection(&g_pcs);
                }
            }
        }
    }
    FreeLibraryAndExitThread((HMODULE)self, 0);   /* gibt die in PassThruConnect gezogene DLL-Referenz frei */
    return 0;
}

/* ------------------------------------------------------------------ Laden der D-PDU API */
#define LOADFN(var, type, name) if (!(var = (type)GetProcAddress(g_pduLib, name))) { LOG1("Export %s fehlt", name); FreeLibrary(g_pduLib); g_pduLib = NULL; return FALSE; }
static BOOL pdu_load(void)
{
    if (g_pduLib) return TRUE;
    char dir[MAX_PATH], old[MAX_PATH]; strcpy(dir, g_pduDll);
    DWORD n = GetDllDirectoryA(sizeof(old), old);      /* Einstellung der Diagnosesoftware danach wiederherstellen */
    char *bs = strrchr(dir, '\\'); if (bs) { *bs = 0; SetDllDirectoryA(dir); }
    g_pduLib = LoadLibraryA(g_pduDll);
    DWORD e = GetLastError();
    if (bs) SetDllDirectoryA(n > 0 && n < sizeof(old) ? old : NULL);
    if (!g_pduLib) { LOG1("LoadLibrary(%s) Fehler %lu", g_pduDll, e); return FALSE; }
    LOADFN(pConstruct, T_PDUConstruct, "PDUConstruct");
    LOADFN(pDestruct, T_PDUDestruct, "PDUDestruct");
    LOADFN(pGetModuleIds, T_PDUGetModuleIds, "PDUGetModuleIds");
    LOADFN(pModuleConnect, T_PDUModuleConnect, "PDUModuleConnect");
    LOADFN(pModuleDisconnect, T_PDUModuleDisconnect, "PDUModuleDisconnect");
    LOADFN(pGetObjectId, T_PDUGetObjectId, "PDUGetObjectId");
    LOADFN(pGetResourceIds, T_PDUGetResourceIds, "PDUGetResourceIds");
    LOADFN(pCreateCLL, T_PDUCreateComLogicalLink, "PDUCreateComLogicalLink");
    LOADFN(pDestroyCLL, T_PDUDestroyComLogicalLink, "PDUDestroyComLogicalLink");
    LOADFN(pConnect, T_PDUConnect, "PDUConnect");
    LOADFN(pDisconnect, T_PDUDisconnect, "PDUDisconnect");
    LOADFN(pGetComParam, T_PDUGetComParam, "PDUGetComParam");
    LOADFN(pSetComParam, T_PDUSetComParam, "PDUSetComParam");
    LOADFN(pSetURID, T_PDUSetUniqueRespIdTable, "PDUSetUniqueRespIdTable");
    LOADFN(pStartCoP, T_PDUStartComPrimitive, "PDUStartComPrimitive");
    LOADFN(pCancelCoP, T_PDUCancelComPrimitive, "PDUCancelComPrimitive");
    LOADFN(pGetEventItem, T_PDUGetEventItem, "PDUGetEventItem");
    LOADFN(pDestroyItem, T_PDUDestroyItem, "PDUDestroyItem");
    LOADFN(pRegisterCb, T_PDURegisterEventCallback, "PDURegisterEventCallback");
    LOADFN(pIoCtl, T_PDUIoCtl, "PDUIoCtl");
    LOADFN(pGetVersion, T_PDUGetVersion, "PDUGetVersion");
    return TRUE;
}

/* ------------------------------------------------------------------ Exporte */
#define API __stdcall

long API PassThruOpen(void *pName, unsigned long *pDeviceID)
{
    (void)pName;
    if (!pDeviceID) return fail(ERR_NULL_PARAMETER, "DeviceID NULL");
    if (g_open) return fail(ERR_DEVICE_IN_USE, "bereits geoeffnet");
    if (!pdu_load()) return fail(ERR_DEVICE_NOT_CONNECTED, "D-PDU API nicht ladbar");
    UNUM32 rc = pConstruct(NULL, NULL);
    LOG1("PDUConstruct rc=0x%lX", rc);
    if (rc) return fail(ERR_DEVICE_NOT_CONNECTED, "PDUConstruct fehlgeschlagen");
    PDU_MODULE_ITEM *mods = NULL; UNUM32 i;
    rc = pGetModuleIds(&mods);
    g_hMod = PDU_HANDLE_UNDEF;
    if (!rc && mods) {
        for (i = 0; i < mods->NumEntries; i++) {
            const char *n = mods->pModuleData[i].pVendorModuleName;
            LOG2("  Modul hMod=%lu '%s'", mods->pModuleData[i].hMod, n ? n : "");
            if (n && strstr(n, g_moduleMatch) && strstr(n, "Softing")) { g_hMod = mods->pModuleData[i].hMod; break; }
        }
        pDestroyItem(mods);
    }
    if (g_hMod == PDU_HANDLE_UNDEF) { pDestruct(); return fail(ERR_DEVICE_NOT_CONNECTED, "kein VAS5054A in der D-PDU API"); }
    rc = pModuleConnect(g_hMod);
    LOG1("PDUModuleConnect(%lu) rc=0x%lX", g_hMod, rc);
    if (rc) { pDestruct(); return fail(ERR_DEVICE_NOT_CONNECTED, "PDUModuleConnect fehlgeschlagen"); }
    PDU_VERSION_DATA v; memset(&v, 0, sizeof(v));
    if (!pGetVersion(g_hMod, &v))
        _snprintf(g_fwVersion, sizeof(g_fwVersion) - 1, "%s %u.%u.%u", v.FwName, (unsigned)(v.FwVersion >> 24),
                  (unsigned)((v.FwVersion >> 16) & 0xFF), (unsigned)((v.FwVersion >> 8) & 0xFF));
    g_open = TRUE;
    *pDeviceID = 1;
    return STATUS_NOERROR;
}

static void channel_close(void);
static void links_close_all(void);

long API PassThruClose(unsigned long DeviceID)
{
    if (DeviceID != 1 || !g_open) return fail(ERR_INVALID_DEVICE_ID, "DeviceID ungueltig");
    channel_close();
    links_close_all();
    pModuleDisconnect(g_hMod);
    pDestruct();
    g_open = FALSE; g_hMod = PDU_HANDLE_UNDEF;
    LOG1("PassThruClose");
    return STATUS_NOERROR;
}

long API PassThruConnect(unsigned long DeviceID, unsigned long ProtocolID, unsigned long Flags,
                         unsigned long BaudRate, unsigned long *pChannelID)
{
    LOG1("PassThruConnect(proto %lu, flags 0x%lX, baud %lu)", ProtocolID, Flags, BaudRate);
    if (DeviceID != 1 || !g_open) return fail(ERR_INVALID_DEVICE_ID, "DeviceID ungueltig");
    if (!pChannelID) return fail(ERR_NULL_PARAMETER, "ChannelID NULL");
    if (ProtocolID != PROTO_CAN) return fail(ERR_INVALID_PROTOCOL_ID, "nur CAN (5) unterstuetzt");
    if (g_chanOpen) return fail(ERR_CHANNEL_IN_USE, "Kanal belegt");
    if (g_linksBaud && g_linksBaud != BaudRate) links_close_all();
    g_baud = BaudRate;

    EnterCriticalSection(&g_pcs);
    UNUM32 bus = obj_id(PDU_OBJT_BUSTYPE, "ISO_11898_2_DWCAN");
    UNUM32 prot = obj_id(PDU_OBJT_PROTOCOL, "ISO_15765_3_on_ISO_15765_2");
    UNUM32 hi = obj_id(PDU_OBJT_PINTYPE, "HI"), lo = obj_id(PDU_OBJT_PINTYPE, "LOW");
    g_rscId = PDU_ID_UNDEF;
    if (bus != PDU_ID_UNDEF && prot != PDU_ID_UNDEF && hi != PDU_ID_UNDEF && lo != PDU_ID_UNDEF) {
        PDU_PIN_DATA pins[2] = { { 6, hi }, { 14, lo } };
        PDU_RSC_DATA rsc = { bus, prot, 2, pins };
        PDU_RSC_ID_ITEM *ri = NULL;
        if (!pGetResourceIds(g_hMod, &rsc, &ri) && ri && ri->NumModules && ri->pResourceIdDataArray[0].NumIds)
            g_rscId = ri->pResourceIdDataArray[0].pResourceIdArray[0];
        if (ri) pDestroyItem(ri);
    }
    if (g_rscId == PDU_ID_UNDEF) { LeaveCriticalSection(&g_pcs); return fail(ERR_FAILED, "keine Ressource ISO15765 auf Pin 6/14"); }

    EnterCriticalSection(&g_cs);
    g_rxHead = g_rxTail = 0;
    memset(g_reasm, 0, sizeof(g_reasm));
    memset(g_cfg, 0, sizeof(g_cfg));             /* J2534-Standard: LOOPBACK aus, keine Filter */
    memset(g_filters, 0, sizeof(g_filters));
    LeaveCriticalSection(&g_cs);
    g_stop = 0;
    g_chanOpen = TRUE;
    int i, opened = 0;
    for (i = 0; i < g_npreload; i++) if (link_get(g_preload[i])) opened++;
    g_linksBaud = BaudRate;
    LeaveCriticalSection(&g_pcs);
    if (g_npreload && !opened) { channel_close(); links_close_all(); return fail(ERR_FAILED, "kein Link konnte geoeffnet werden"); }
    if (!g_worker) {
        /* Der Worker haelt eine eigene Referenz auf die DLL und gibt sie beim Beenden frei
           (FreeLibraryAndExitThread). So wird die DLL nie entladen, solange er laeuft. */
        HMODULE self = NULL;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)(void *)worker, &self) ||
            !(g_worker = CreateThread(NULL, 0, worker, self, 0, NULL))) {
            if (self) FreeLibrary(self);
            channel_close(); links_close_all();
            return fail(ERR_FAILED, "Empfangsthread konnte nicht gestartet werden");
        }
    }
    *pChannelID = 1;
    return STATUS_NOERROR;
}

/* Alle D-PDU-Verbindungen schliessen (PassThruClose oder Baudratenwechsel) */
static void links_close_all(void)
{
    int i;
    g_stop = 1; SetEvent(g_pduEvt);
    if (g_worker) {
        if (WaitForSingleObject(g_worker, 5000) != WAIT_OBJECT_0) LOG1("Empfangsthread nach 5 s nicht beendet");
        CloseHandle(g_worker); g_worker = NULL;
    }
    EnterCriticalSection(&g_pcs);
    for (i = 0; i < MAX_LINKS; i++) link_close(&g_links[i]);
    LeaveCriticalSection(&g_pcs);
    g_linksBaud = 0;
}

/* Kanal schliessen. Die D-PDU-Verbindungen bleiben offen: der VW-Layer trennt und verbindet
   bei jeder Steuergeraete-Probe neu, der Neuaufbau kostete je ~0,35 s. */
static void channel_close(void)
{
    int i;
    if (!g_chanOpen) return;
    g_chanOpen = FALSE;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < MAX_SEG; i++) if (g_seg[i].used) free(g_seg[i].data);
    memset(g_seg, 0, sizeof(g_seg));
    while (g_pendHead) { Pend *n = g_pendHead->next; free(g_pendHead); g_pendHead = n; }
    g_pendTail = NULL;
    LeaveCriticalSection(&g_cs);
    LOG1("Kanal geschlossen");
}

long API PassThruDisconnect(unsigned long ChannelID)
{
    if (ChannelID != 1 || !g_chanOpen) return fail(ERR_INVALID_CHANNEL_ID, "ChannelID ungueltig");
    channel_close();
    return STATUS_NOERROR;
}

long API PassThruReadMsgs(unsigned long ChannelID, PASSTHRU_MSG *pMsg, unsigned long *pNumMsgs, unsigned long Timeout)
{
    if (ChannelID != 1 || !g_chanOpen) return fail(ERR_INVALID_CHANNEL_ID, "ChannelID ungueltig");
    if (!pMsg || !pNumMsgs) return fail(ERR_NULL_PARAMETER, "NULL");
    unsigned long want = *pNumMsgs, got = 0;
    DWORD end = GetTickCount() + Timeout;
    for (;;) {
        EnterCriticalSection(&g_cs);
        while (got < want && g_rxTail != g_rxHead) {
            QFrame *f = &g_rxq[g_rxTail];
            PASSTHRU_MSG *m = &pMsg[got++];
            m->ProtocolID = PROTO_CAN; m->RxStatus = f->rxStatus; m->TxFlags = 0;
            m->Timestamp = f->ts; m->DataSize = f->len; m->ExtraDataIndex = f->len;
            memcpy(m->Data, f->data, f->len);
            g_rxTail = (g_rxTail + 1) % RXQ_SIZE;
        }
        if (g_rxTail == g_rxHead) ResetEvent(g_rxEvt);
        LeaveCriticalSection(&g_cs);
        if (got >= want || Timeout == 0) break;
        LONG left = (LONG)(end - GetTickCount());
        if (left <= 0) break;
        WaitForSingleObject(g_rxEvt, (DWORD)left);
    }
    *pNumMsgs = got;
    return got ? STATUS_NOERROR : ERR_BUFFER_EMPTY;
}

/* ID ohne Paar: je ID einmal ab LogLevel 1 melden (Tabelle voll: weitere nur ab LogLevel 2) */
static void log_no_pair(UNUM32 id)
{
    static UNUM32 seen[64]; static int nseen;
    int i;
    for (i = 0; i < nseen; i++) if (seen[i] == id) { LOG2("Frame auf %08lX ohne Paar, nicht weitergegeben", id); return; }
    if (nseen < 64) { seen[nseen++] = id; LOG1("CAN-ID %08lX steht nicht in vas5054a_j2534_pairs.ini: Frames werden NICHT gesendet", id); }
    else LOG2("Frame auf %08lX ohne Paar, nicht weitergegeben", id);
}

/* Ein Frame vom Layer verarbeiten (Aufrufer haelt g_cs).
   Rueckgabe 1: vollstaendige Nachricht in out/outLen an die ECU senden; 0: lokal verarbeitet
   (FF, FC, CF ohne Abschluss, ID ohne Paar); -1: ungueltige ISO-TP-Folge, Nachricht verworfen. */
static int on_layer_frame(UNUM32 id, const BYTE *d, int dlc, BYTE **out, int *outLen)
{
    BYTE pci = (BYTE)(d[0] >> 4);
    int pi = pair_by_req(id);
    BOOL func = is_func(id);
    if (pi < 0 && !func) { log_no_pair(id); return 0; }
    if (pci == 0) {
        int L = d[0] & 0x0F;
        if (L == 0 || L > dlc - 1) { LOG1("Single Frame auf %08lX mit Laenge %d ungueltig", id, L); return -1; }
        *out = (BYTE *)malloc(L); memcpy(*out, d + 1, L); *outLen = L; return 1;
    }
    if (pci == 1 && func) { LOG1("First Frame auf funktionaler ID %08lX nicht zulaessig (ISO 15765-2)", id); return -1; }
    if (pci == 1) {
        int total = ((d[0] & 0x0F) << 8) | d[1], i;
        Reasm *r = NULL;
        if (total < 8 || dlc < 8) { LOG1("First Frame auf %08lX ungueltig (Laenge %d, DLC %d)", id, total, dlc); return -1; }
        for (i = 0; i < MAX_REASM; i++) if (g_reasm[i].used && g_reasm[i].id == id) { r = &g_reasm[i]; break; }
        if (!r) for (i = 0; i < MAX_REASM; i++) if (!g_reasm[i].used) { r = &g_reasm[i]; break; }
        if (!r || total > (int)sizeof(r->buf)) { LOG1("First Frame auf %08lX nicht annehmbar (Laenge %d)", id, total); return -1; }
        r->used = TRUE; r->id = id; r->total = total; r->have = 6; r->sn = 1; r->lastTick = GetTickCount();
        memcpy(r->buf, d + 2, 6);
        BYTE fc[3] = { 0x30, 0x00, 0x00 };
        q_push_padded(g_pairs[pi].resp, fc, 3);
        return 0;
    }
    if (pci == 2) {
        int i; Reasm *r = NULL;
        for (i = 0; i < MAX_REASM; i++) if (g_reasm[i].used && g_reasm[i].id == id) { r = &g_reasm[i]; break; }
        if (!r) { LOG1("CF auf %08lX ohne First Frame verworfen", id); return -1; }
        if ((d[0] & 0x0F) != (r->sn & 0x0F)) {         /* ISO 15765-2: falsche Folgenummer = Empfangsfehler */
            LOG1("CF-Sequenz %u statt %u auf %08lX, Nachricht verworfen", d[0] & 0x0F, r->sn & 0x0F, id);
            r->used = FALSE; return -1;
        }
        int n = r->total - r->have; if (n > dlc - 1) n = dlc - 1;
        memcpy(r->buf + r->have, d + 1, n); r->have += n; r->sn++; r->lastTick = GetTickCount();
        if (r->have >= r->total) {
            *out = (BYTE *)malloc(r->total); memcpy(*out, r->buf, r->total); *outLen = r->total;
            r->used = FALSE; return 1;
        }
        return 0;
    }
    if (pci == 3) {
        Seg *s = seg_find_req(id);
        if (!s && func) {                 /* FC auf funktionaler ID: aelteste wartende Zerlegung */
            int i; DWORD best = 0;
            for (i = 0; i < MAX_SEG; i++) if (g_seg[i].used && g_seg[i].waitFC && (!s || g_seg[i].fcDeadline < best)) { s = &g_seg[i]; best = s->fcDeadline; }
        }
        if (!s) return 0;
        BYTE fs = (BYTE)(d[0] & 0x0F);
        if (fs == 0) {
            UNUM32 r = s->respId;
            s->waitFC = FALSE; s->bsLeft = d[1];
            seg_emit_cf(s);
            if (!seg_find_resp(r)) pend_flush(r);
        } else if (fs == 1) {
            s->fcDeadline = GetTickCount() + 1000;
        } else {
            UNUM32 r = s->respId;
            free(s->data); memset(s, 0, sizeof(*s)); pend_flush(r);
        }
    }
    return 0;
}

long API PassThruWriteMsgs(unsigned long ChannelID, PASSTHRU_MSG *pMsg, unsigned long *pNumMsgs, unsigned long Timeout)
{
    /* Schreiben ist synchron: jedes Frame ist bei der Rueckkehr verarbeitet bzw. an die VCI uebergeben,
       daher wird Timeout nicht benoetigt. *pNumMsgs = Zahl der angenommenen Frames. */
    (void)Timeout;
    if (ChannelID != 1 || !g_chanOpen) return fail(ERR_INVALID_CHANNEL_ID, "ChannelID ungueltig");
    if (!pMsg || !pNumMsgs) return fail(ERR_NULL_PARAMETER, "NULL");
    unsigned long i, n = *pNumMsgs;
    for (i = 0; i < n; i++) {
        PASSTHRU_MSG *m = &pMsg[i];
        if (m->DataSize < 4 || m->DataSize > 12) { *pNumMsgs = i; return fail(ERR_INVALID_MSG, "CAN-Frame-Laenge"); }
        UNUM32 id = ((UNUM32)m->Data[0] << 24) | ((UNUM32)m->Data[1] << 16) | ((UNUM32)m->Data[2] << 8) | m->Data[3];
        int dlc = (int)m->DataSize - 4;
        BYTE *out = NULL; int outLen = 0, rc;
        EnterCriticalSection(&g_cs);
        /* Echo vor den lokalen Folgen (z. B. FC an den Layer), damit die Reihenfolge stimmt. Fuer
           ungueltige oder an die VCI gehende Frames wird es wieder entfernt und erst nach dem Senden gesetzt. */
        int head = g_rxHead;
        q_push(id, m->Data + 4, dlc, TX_MSG_TYPE);
        BOOL echoed = g_rxHead != head;
        rc = dlc > 0 ? on_layer_frame(id, m->Data + 4, dlc, &out, &outLen) : 0;
        if (rc != 0 && echoed) g_rxHead = head;
        LeaveCriticalSection(&g_cs);
        if (rc < 0) { *pNumMsgs = i; return fail(ERR_INVALID_MSG, "ungueltige ISO-TP-Folge, Nachricht verworfen"); }
        if (rc == 1) {
            BOOL ok = out && backend_send(id, out, outLen);
            free(out);
            if (!ok) { *pNumMsgs = i; return fail(ERR_FAILED, "Sendeauftrag von der VCI abgelehnt"); }
            EnterCriticalSection(&g_cs); q_push(id, m->Data + 4, dlc, TX_MSG_TYPE); LeaveCriticalSection(&g_cs);
        }
    }
    return STATUS_NOERROR;
}

long API PassThruStartPeriodicMsg(unsigned long ChannelID, PASSTHRU_MSG *pMsg, unsigned long *pMsgID, unsigned long TimeInterval)
{ (void)ChannelID; (void)pMsg; (void)pMsgID; (void)TimeInterval; return fail(ERR_NOT_SUPPORTED, "periodische Botschaften nicht unterstuetzt"); }

long API PassThruStopPeriodicMsg(unsigned long ChannelID, unsigned long MsgID)
{ (void)ChannelID; (void)MsgID; return fail(ERR_NOT_SUPPORTED, "periodische Botschaften nicht unterstuetzt"); }

long API PassThruStartMsgFilter(unsigned long ChannelID, unsigned long FilterType, PASSTHRU_MSG *pMask,
                                PASSTHRU_MSG *pPattern, PASSTHRU_MSG *pFlowControl, unsigned long *pFilterID)
{
    (void)pFlowControl;
    if (ChannelID != 1 || !g_chanOpen) return fail(ERR_INVALID_CHANNEL_ID, "ChannelID ungueltig");
    if (!pFilterID || !pMask || !pPattern) return fail(ERR_NULL_PARAMETER, "FilterID/Maske/Muster NULL");
    if (FilterType != PASS_FILTER && FilterType != BLOCK_FILTER) return fail(ERR_NOT_SUPPORTED, "nur Pass- und Block-Filter (CAN)");
    if (pMask->DataSize != pPattern->DataSize || pMask->DataSize > 12) return fail(ERR_INVALID_MSG, "Filterlaenge ungueltig");
    int i; unsigned long id = 0;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < MAX_FILTERS; i++) if (!g_filters[i].used) {
        MsgFilter *f = &g_filters[i];
        f->used = TRUE; f->type = FilterType; f->len = pMask->DataSize;
        memcpy(f->mask, pMask->Data, f->len); memcpy(f->pat, pPattern->Data, f->len);
        id = (unsigned long)i + 1; break;
    }
    LeaveCriticalSection(&g_cs);
    if (!id) return fail(ERR_EXCEEDED_LIMIT, "zu viele Filter");
    if (g_logLevel >= 2) { char hm[40], hp[40]; hexs(hm, pMask->Data, (int)pMask->DataSize); hexs(hp, pPattern->Data, (int)pPattern->DataSize);
        LOG2("StartMsgFilter %lu Typ %lu Maske %s Muster %s", id, FilterType, hm, hp); }
    *pFilterID = id;
    return STATUS_NOERROR;
}

long API PassThruStopMsgFilter(unsigned long ChannelID, unsigned long FilterID)
{
    if (ChannelID != 1 || !g_chanOpen) return fail(ERR_INVALID_CHANNEL_ID, "ChannelID ungueltig");
    if (FilterID < 1 || FilterID > MAX_FILTERS || !g_filters[FilterID - 1].used) return fail(ERR_INVALID_FILTER_ID, "FilterID ungueltig");
    EnterCriticalSection(&g_cs); g_filters[FilterID - 1].used = FALSE; LeaveCriticalSection(&g_cs);
    return STATUS_NOERROR;
}

long API PassThruSetProgrammingVoltage(unsigned long DeviceID, unsigned long PinNumber, unsigned long Voltage)
{ (void)DeviceID; (void)PinNumber; (void)Voltage; return fail(ERR_NOT_SUPPORTED, "Programmierspannung nicht unterstuetzt"); }

long API PassThruReadVersion(unsigned long DeviceID, char *pFirmwareVersion, char *pDllVersion, char *pApiVersion)
{
    (void)DeviceID;
    if (pFirmwareVersion) { strncpy(pFirmwareVersion, g_fwVersion[0] ? g_fwVersion : "unbekannt", 79); pFirmwareVersion[79] = 0; }
    if (pDllVersion) strcpy(pDllVersion, "vas5054a_j2534 " SHIM_VERSION " (Softing D-PDU API 1.20.042)");
    if (pApiVersion) strcpy(pApiVersion, "04.04");
    return STATUS_NOERROR;
}

long API PassThruGetLastError(char *pErrorDescription)
{
    if (!pErrorDescription) return ERR_NULL_PARAMETER;
    strncpy(pErrorDescription, g_lastErr, 79); pErrorDescription[79] = 0;
    return STATUS_NOERROR;
}

long API PassThruIoctl(unsigned long HandleID, unsigned long IoctlID, void *pInput, void *pOutput)
{
    (void)HandleID;
    switch (IoctlID) {
    case IOCTL_GET_CONFIG: case IOCTL_SET_CONFIG: {
        SCONFIG_LIST *l = (SCONFIG_LIST *)pInput; unsigned long i;
        if (!l) return fail(ERR_NULL_PARAMETER, "SCONFIG_LIST NULL");
        for (i = 0; i < l->NumOfParams; i++) {
            SCONFIG *c = &l->ConfigPtr[i];
            unsigned long k = c->Parameter < 0x40 ? c->Parameter : 0;
            if (IoctlID == IOCTL_SET_CONFIG) {
                LOG2("SET_CONFIG 0x%lX = %lu", c->Parameter, c->Value);
                if (c->Parameter == 1 && c->Value != g_baud) LOG1("DATA_RATE %lu weicht vom Connect-Wert %lu ab (ignoriert)", c->Value, g_baud);
                if (k) g_cfg[k] = c->Value;
            } else {
                c->Value = c->Parameter == 1 ? g_baud : (k ? g_cfg[k] : 0);
            }
        }
        return STATUS_NOERROR; }
    case IOCTL_READ_VBATT: {
        if (!g_open) return fail(ERR_DEVICE_NOT_CONNECTED, "Geraet nicht geoeffnet");
        if (!pOutput) return fail(ERR_NULL_PARAMETER, "VBATT NULL");
        PDU_DATA_ITEM *o = NULL; UNUM32 rc;
        EnterCriticalSection(&g_pcs);
        UNUM32 id = obj_id(PDU_OBJT_IO_CTRL, "PDU_IOCTL_READ_VBATT");
        rc = id == PDU_ID_UNDEF ? 1 : pIoCtl(g_hMod, PDU_HANDLE_UNDEF, id, NULL, &o);
        LeaveCriticalSection(&g_pcs);
        if (rc || !o || !o->pData) { if (o) pDestroyItem(o); return fail(ERR_FAILED, "READ_VBATT fehlgeschlagen"); }
        *(unsigned long *)pOutput = *(UNUM32 *)o->pData;
        LOG2("READ_VBATT = %lu mV", *(unsigned long *)pOutput);
        pDestroyItem(o);
        return STATUS_NOERROR; }
    case 0x800E: {   /* READ_J1962PIN_VOLTAGE (VW-Layer layer.c Z. 29407: Zuendung = Pin-Spannung > 8000 mV) */
        if (!g_open) return fail(ERR_DEVICE_NOT_CONNECTED, "Geraet nicht geoeffnet");
        if (!pOutput) return fail(ERR_NULL_PARAMETER, "Ausgabe NULL");
        UNUM32 pin = pInput ? *(UNUM32 *)pInput : 1, mv = 0, st = 0, rc;
        PDU_DATA_ITEM *o = NULL;
        EnterCriticalSection(&g_pcs);
        UNUM32 vid = obj_id(PDU_OBJT_IO_CTRL, "PDU_IOCTL_READ_VBATT");
        rc = vid == PDU_ID_UNDEF ? 1 : pIoCtl(g_hMod, PDU_HANDLE_UNDEF, vid, NULL, &o);
        BOOL vOk = !rc && o && o->pData;
        if (vOk) mv = *(UNUM32 *)o->pData;
        if (o) { pDestroyItem(o); o = NULL; }
        if (!vOk) { LeaveCriticalSection(&g_pcs); return fail(ERR_FAILED, "VBATT nicht lesbar"); }   /* Fehler != gemessene 0 mV */
        if (pin != 16) {      /* Zuendung ueber die echte Ignition-Sense-Messung der VCI */
            UNUM32 iid = obj_id(PDU_OBJT_IO_CTRL, "PDU_IOCTL_READ_IGNITION_SENSE_STATE");
            PDU_DATA_ITEM in = { PDU_IT_IO_UNUM32, &pin };
            rc = iid == PDU_ID_UNDEF ? 1 : pIoCtl(g_hMod, PDU_HANDLE_UNDEF, iid, &in, &o);
            BOOL iOk = !rc && o && o->pData;
            if (iOk) st = *(UNUM32 *)o->pData;
            if (o) pDestroyItem(o);
            LOG2("READ_J1962PIN_VOLTAGE Pin %lu: Ignition-Sense rc=0x%lX Zustand %lu, VBATT %lu mV", pin, rc, st, mv);
            if (!iOk) { LeaveCriticalSection(&g_pcs); return fail(ERR_FAILED, "Ignition-Sense nicht lesbar"); }
            mv = st ? mv : 0;   /* abgeleiteter Wert: VBATT bei Zuendung ein, sonst 0 */
        }
        LeaveCriticalSection(&g_pcs);
        *(unsigned long *)pOutput = mv;
        return STATUS_NOERROR; }
    case IOCTL_CLEAR_TX_BUFFER:      /* offene Zusammensetzungen (Layer -> ECU) verwerfen */
        EnterCriticalSection(&g_cs); memset(g_reasm, 0, sizeof(g_reasm)); LeaveCriticalSection(&g_cs);
        return STATUS_NOERROR;
    case IOCTL_CLEAR_PERIODIC_MSGS:
        return STATUS_NOERROR;
    case IOCTL_CLEAR_MSG_FILTERS:
        EnterCriticalSection(&g_cs); memset(g_filters, 0, sizeof(g_filters)); LeaveCriticalSection(&g_cs);
        return STATUS_NOERROR;
    case IOCTL_CLEAR_RX_BUFFER: {    /* Empfangspuffer und laufende Zerlegungen (ECU -> Layer) verwerfen */
        int i;
        EnterCriticalSection(&g_cs);
        g_rxHead = g_rxTail = 0; ResetEvent(g_rxEvt);
        for (i = 0; i < MAX_SEG; i++) if (g_seg[i].used) free(g_seg[i].data);
        memset(g_seg, 0, sizeof(g_seg));
        while (g_pendHead) { Pend *p = g_pendHead->next; free(g_pendHead); g_pendHead = p; }
        g_pendTail = NULL;
        LeaveCriticalSection(&g_cs);
        return STATUS_NOERROR; }
    default:
        LOG2("Ioctl 0x%lX nicht unterstuetzt", IoctlID);
        return fail(ERR_INVALID_IOCTL_ID, "Ioctl nicht unterstuetzt");
    }
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        InitializeCriticalSection(&g_cs); InitializeCriticalSection(&g_pcs); InitializeCriticalSection(&g_logcs);
        g_pduEvt = CreateEventA(NULL, FALSE, FALSE, NULL);
        g_rxEvt = CreateEventA(NULL, TRUE, FALSE, NULL);
        QueryPerformanceFrequency(&g_qpf); QueryPerformanceCounter(&g_qp0);
        load_config((HMODULE)inst);
    }
    /* DLL_PROCESS_DETACH: bewusst keine Aufraeumarbeit. Unter der Loader-Sperre darf weder auf Threads
       gewartet noch die D-PDU API beendet werden. Solange der Empfangsthread laeuft, haelt er selbst eine
       Referenz auf die DLL; ohne PassThruClose bleibt die DLL daher geladen, statt unter laufenden
       Threads entladen zu werden. */
    return TRUE;
}
