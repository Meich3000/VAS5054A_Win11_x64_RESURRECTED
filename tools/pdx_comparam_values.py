"""Zaehlt die Werte ausgewaehlter ComParams in einer PDX (nur lesen).
Aufruf: python -I pdx_comparam_values.py <pdx> [CP_Name ...]"""
import zipfile, re, collections, sys

pdx = sys.argv[1]
want = sys.argv[2:] or ['CP_CanFillerByte', 'CP_CanFillerByteHandling', 'CP_BlockSize', 'CP_StMin',
                        'CP_P2Max', 'CP_P2Star', 'CP_RC78Handling', 'CP_TesterPresentHandling']
c = collections.Counter()
with zipfile.ZipFile(pdx) as z:
    for n in z.namelist():
        if not n.lower().endswith(('.odx', '.odx-d', '.odx-c', '.odx-cs')):
            continue
        t = z.read(n).decode('utf-8', 'replace')
        for m in re.finditer(r'<COMPARAM-REF\b[^>]*ID-REF="([^"]+)"[^>]*>(.*?)</COMPARAM-REF>', t, re.S):
            for w in want:
                if m.group(1).endswith(w):
                    v = re.search(r'<(?:SIMPLE-)?VALUE>\s*([^<]+?)\s*</', m.group(2))
                    c[(w, 'REF ' + (v.group(1) if v else '?'))] += 1
        for w in want:
            for m in re.finditer(r'<COMPARAM\b[^>]*>\s*<SHORT-NAME>' + w + r'</SHORT-NAME>.*?<PHYSICAL-DEFAULT-VALUE>([^<]*)<', t, re.S):
                c[(w, 'DEFAULT ' + m.group(1))] += 1
for k, v in sorted(c.items()):
    print('%-28s %-22s x%d' % (k[0], k[1], v))
