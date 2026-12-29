"""Liest aus VW-PDX-Dateien (ZIP mit ODX) die CAN-Diagnose-ComParams je Logical Link / Variante.
Nur lesen. Erfasst CP_CanPhysReqId, CP_CanRespUSDTId, CP_CanFuncReqId und die zugehoerigen
Format-ComParams (CP_CanPhysReqFormat, CP_CanRespUSDTFormat, CP_CanFuncReqFormat).
Aufruf: python -I pdx_can_ids.py <pdx> [<pdx> ...] [--ini <ausgabe.ini>] [--formats]"""
import sys, zipfile, re, collections

CPS = ('CP_CanPhysReqId', 'CP_CanRespUSDTId', 'CP_CanFuncReqId',
       'CP_CanPhysReqFormat', 'CP_CanRespUSDTFormat', 'CP_CanFuncReqFormat')
BLOCK = re.compile(r'<(LOGICAL-LINK|BASE-VARIANT|ECU-VARIANT|PROTOCOL|FUNCTIONAL-GROUP|COMPARAM-SUBSET|COMPARAM-SPEC|ECU-SHARED-DATA)\b.*?</\1>', re.S)


def values(b):
    v = {}
    # Wert nur innerhalb des eigenen COMPARAM-REF-Elements (kein Ueberlaufen in Nachbarelemente)
    for m in re.finditer(r'<COMPARAM-REF\b[^>]*ID-REF="([^"]+)"[^>]*>(.*?)</COMPARAM-REF>', b, re.S):
        ref, body = m.group(1), m.group(2)
        for cp in CPS:
            if ref.endswith(cp) and cp not in v:
                mv = re.search(r'<(?:SIMPLE-)?VALUE>\s*([0-9xXa-fA-F]+)\s*</(?:SIMPLE-)?VALUE>', body)
                if mv:
                    v[cp] = int(mv.group(1), 0)
    return v


def scan(pdx):
    pairs = collections.OrderedDict()
    funcs = collections.Counter()
    formats = collections.Counter()
    with zipfile.ZipFile(pdx) as z:
        for n in z.namelist():
            if not n.lower().endswith(('.odx', '.odx-d', '.odx-c', '.odx-cs')):
                continue
            t = z.read(n).decode('utf-8', 'replace')
            if 'CP_Can' not in t:
                continue
            for blk in BLOCK.finditer(t):
                b = blk.group(0)
                sn = re.search(r'<SHORT-NAME>([^<]+)</SHORT-NAME>', b)
                v = values(b)
                if 'CP_CanFuncReqId' in v:
                    funcs[(v['CP_CanFuncReqId'], v.get('CP_CanFuncReqFormat'))] += 1
                for f in ('CP_CanPhysReqFormat', 'CP_CanRespUSDTFormat', 'CP_CanFuncReqFormat'):
                    if f in v:
                        formats[(f, v[f], 'id29' if v.get(f.replace('Format', 'Id'), 0) > 0x7FF else 'id11')] += 1
                if 'CP_CanPhysReqId' in v and 'CP_CanRespUSDTId' in v:
                    key = (v['CP_CanPhysReqId'], v['CP_CanRespUSDTId'])
                    pairs.setdefault(key, set()).add('%s:%s' % (blk.group(1), sn.group(1) if sn else '?'))
    return pairs, funcs, formats


def main():
    args = sys.argv[1:]
    ini = None
    show_formats = '--formats' in args
    if show_formats:
        args.remove('--formats')
    if '--ini' in args:
        i = args.index('--ini'); ini = args[i + 1]; del args[i:i + 2]
    allp = collections.OrderedDict(); allf = collections.Counter(); allfmt = collections.Counter()
    for p in args:
        r, f, fm = scan(p)
        print('%s: %d Paare' % (p, len(r)))
        for k, v in r.items():
            allp.setdefault(k, set()).update(v)
        allf.update(f); allfmt.update(fm)
    conflicts = collections.defaultdict(set)
    for (req, resp) in allp:
        conflicts[req].add(resp)
    for (req, resp), src in sorted(allp.items()):
        print('  0x%X -> 0x%X  %s%s' % (req, resp, ', '.join(sorted(src))[:100],
                                       '  KONFLIKT' if len(conflicts[req]) > 1 else ''))
    print('Funktionale IDs:', ', '.join('0x%X (Format %s) x%d' % (k[0], k[1], c) for k, c in allf.most_common()))
    if show_formats:
        for (f, val, kind), c in sorted(allfmt.items()):
            print('  %-22s %-5s = %s  x%d' % (f, kind, val, c))
    if ini:
        with open(ini, 'w', encoding='ascii') as fh:
            fh.write('; erzeugt von pdx_can_ids.py aus: %s\n' % ', '.join(a.replace('/', '\\').split('\\')[-1] for a in args))
            fh.write('; Quelle: ODX-ComParams CP_CanPhysReqId / CP_CanRespUSDTId / CP_CanFuncReqId\n[Pairs]\n')
            for (req, resp) in sorted(allp):
                if len(conflicts[req]) == 1:
                    fh.write('0x%X=0x%X\n' % (req, resp))
            fh.write('[Functional]\n')
            for i, (k, c) in enumerate(allf.most_common()):
                fh.write('F%d=0x%X\n' % (i, k[0]))
        print('geschrieben:', ini)


main()
