"""Zeitauswertung eines Flash-Mitschnitts von pcan_sniff.py (UDS 0x36 TransferData ueber ISO-TP).
Aufruf: python -I flash_timing.py <mitschnitt.txt> [req-id hex] [resp-id hex]     (Standard 710 77A)

Je Block: First Frame -> Flow Control -> Folgerahmen -> Antwort 76 xx. Ausgegeben werden Median, 5- und
95-Prozent-Wert, die Flow-Control-Werte (BS, STmin) und Luecken in den Folgenummern (verlorene Rahmen).
"""
import collections
import statistics as st
import sys

REQ = sys.argv[2].upper() if len(sys.argv) > 2 else '710'
RESP = sys.argv[3].upper() if len(sys.argv) > 3 else '77A'


def q(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, int(len(v) * p))]


def zeile(name, v):
    if v:
        print('%-44s n=%6d  Median %8.3f  5%% %8.3f  95%% %8.3f  max %9.3f  Summe %7.1f s'
              % (name, len(v), st.median(v) * 1e3, q(v, .05) * 1e3, q(v, .95) * 1e3, max(v) * 1e3, sum(v)))


fc = collections.Counter(); laengen = collections.Counter(); hist = collections.Counter()
ff_fc, fc_cf, cf_cf, cf_antw, antw_ff, block, pend = [], [], [], [], [], [], 0
b = None; t_antw = None; luecken = 0; t_erst = t_letzt = None; nutz = 0
for l in open(sys.argv[1], encoding='ascii'):
    p = l.split()
    if l[0] == '#' or len(p) < 3:
        continue
    t, i, d = float(p[0]), p[1], bytes.fromhex(''.join(p[2:]))
    typ = d[0] >> 4
    if i == REQ and typ == 1:
        n = (d[0] & 15) << 8 | d[1]
        b = None
        if d[2] == 0x36:
            b = {'t': t, 'n': n, 'rest': n - 6, 'sn': 1, 'fc': None, 'cf': None}
            laengen[n] += 1
            if t_antw is not None: antw_ff.append(t - t_antw)
            t_antw = None
            t_erst = t_erst or t
    elif b and i == RESP and typ == 3:
        fc[d[:3].hex(' ').upper()] += 1
        ff_fc.append(t - (b['cf'] or b['t'])); b['fc'] = t
    elif b and i == REQ and typ == 2:
        if d[0] & 15 != b['sn'] & 15: luecken += 1; b['sn'] = d[0] & 15
        b['sn'] += 1; b['rest'] -= 7
        if b['fc']: fc_cf.append(t - b['fc']); b['fc'] = None
        elif b['cf']: cf_cf.append(t - b['cf']); hist[round((t - b['cf']) * 1e4) / 10] += 1
        b['cf'] = t
    elif b and i == RESP and typ == 0 and d[1] == 0x7F and d[2] == 0x36:
        pend += 1
    elif b and i == RESP and typ == 0 and d[1] == 0x76 and b['cf']:
        cf_antw.append(t - b['cf']); block.append(t - b['t']); nutz += b['n'] - 2
        t_antw = t_letzt = t; b = None

print('Bloecke %d, Nutzdaten %d Byte, Blocklaengen %s' % (len(block), nutz, dict(laengen.most_common(4))))
print('Flow Control (PCI BS STmin): %s' % dict(fc.most_common(5)))
print('Lueckenhafte Folgenummern: %d, 7F 36: %d' % (luecken, pend))
if t_erst and t_letzt: print('erster bis letzter Block: %.1f s' % (t_letzt - t_erst))
print('Zeiten in ms:')
zeile('First Frame -> Flow Control', ff_fc)
zeile('Flow Control -> erster Folgerahmen', fc_cf)
zeile('Folgerahmen -> Folgerahmen', cf_cf)
zeile('letzter Folgerahmen -> Antwort', cf_antw)
zeile('Antwort -> naechster First Frame', antw_ff)
zeile('Block gesamt (First Frame -> Antwort)', block)
print('Abstand der Folgerahmen (ms: Anzahl): %s' % dict(hist.most_common(10)))
