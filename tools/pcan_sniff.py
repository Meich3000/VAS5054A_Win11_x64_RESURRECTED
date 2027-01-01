"""Passiver Mitschnitt mit PCAN-USB (500 kbit/s, nur Listen-Only), nur Diagnose-IDs 0x700-0x7FF.
Aufruf: python pcan_sniff.py <sekunden> <ausgabedatei>

Unterstuetzt: python-can 4.6.1 (Interface 'pcan', Kanal PCAN_USBBUS1).

Das Werkzeug nimmt NIE aktiv am Bus teil (kein Senden, kein ACK, keine Error-Frames):
- Listen-Only wird in python-can 4.6.1 ueber den Konstruktor-Parameter
  state=can.BusState.PASSIVE gesetzt (can/interfaces/pcan/pcan.py: __init__ setzt self.state
  VOR Initialize, der state-Setter ruft SetValue(PCAN_LISTEN_ONLY, PCAN_PARAMETER_ON)).
  Einen Parameter 'listen_only' gibt es im pcan-Interface von 4.6.1 nicht.
- Der state-Setter wertet den Rueckgabewert von SetValue nicht aus und bus.state liefert nur den
  angeforderten Wert zurueck. Deshalb setzt dieses Skript Listen-Only vorher selbst mit
  Rueckgabepruefung und liest nach dem Oeffnen PCAN_LISTEN_ONLY aus der PCAN-Basic-API zurueck.
- Ist Listen-Only nicht setzbar oder nach dem Oeffnen nicht aktiv: Abbruch, KEIN Rueckfall
  auf den aktiven Modus.

Exitcodes: 0 = ok, 1 = Aufruf falsch, 2 = Listen-Only nicht moeglich / Oeffnen fehlgeschlagen,
           3 = Zustand nach dem Oeffnen nicht passiv (Bus sofort wieder geschlossen).
"""
import sys, time, can
from can.interfaces.pcan.basic import (PCANBasic, PCAN_USBBUS1, PCAN_LISTEN_ONLY,
                                       PCAN_PARAMETER_ON, PCAN_ERROR_OK)

KANAL = 'PCAN_USBBUS1'


def abbruch(code, text):
    sys.stderr.write('pcan_sniff: %s\n' % text)
    sys.exit(code)


if len(sys.argv) != 3:
    abbruch(1, 'Aufruf: python pcan_sniff.py <sekunden> <ausgabedatei>')
dauer = float(sys.argv[1])

if not can.__version__.startswith('4.6.'):
    sys.stderr.write('pcan_sniff: Warnung: geprueft nur mit python-can 4.6.1, installiert %s\n'
                     % can.__version__)

# 1. Listen-Only auf dem noch nicht initialisierten Kanal setzen, mit Rueckgabepruefung.
#    (python-can macht dasselbe im Konstruktor, prueft das Ergebnis aber nicht.)
try:
    r = PCANBasic().SetValue(PCAN_USBBUS1, PCAN_LISTEN_ONLY, PCAN_PARAMETER_ON)
except Exception as e:
    abbruch(2, 'PCAN-Basic nicht nutzbar (%s) - Abbruch, kein aktiver Modus' % e)
if r is None or r != PCAN_ERROR_OK:
    abbruch(2, 'Listen-Only nicht setzbar (Status %r) - Abbruch, kein aktiver Modus' % (r,))

# 2. Bus nur im Listen-Only-Modus oeffnen; jede Ausnahme fuehrt zum Abbruch.
try:
    bus = can.Bus(interface='pcan', channel=KANAL, bitrate=500000, state=can.BusState.PASSIVE)
except Exception as e:
    abbruch(2, 'Oeffnen im Listen-Only-Modus fehlgeschlagen: %s - Abbruch, kein aktiver Modus' % e)

# 3. Tatsaechlichen Zustand pruefen: bus.state (angefordert) und PCAN_LISTEN_ONLY (Treiber).
try:
    ok_state = bus.state is can.BusState.PASSIVE
    res = bus.m_objPCANBasic.GetValue(bus.m_PcanHandle, PCAN_LISTEN_ONLY)
    ok_hw = res is not None and res[0] == PCAN_ERROR_OK and res[1] == PCAN_PARAMETER_ON
except Exception as e:
    ok_state, ok_hw, res = False, False, 'Ausnahme: %s' % e
if not (ok_state and ok_hw):
    bus.shutdown()
    abbruch(3, 'Kanal nicht passiv (bus.state=%r, PCAN_LISTEN_ONLY=%r) - Bus geschlossen'
            % (getattr(bus, 'state', None), res))

# 4. Mitschnitt
try:
    with open(sys.argv[2], 'w', encoding='ascii') as out:
        out.write('# PCAN %s 500 kbit/s Listen-Only bestaetigt, python-can %s\n'
                  % (KANAL, can.__version__))
        t0 = tf = time.time(); n = 0
        while time.time() - t0 < dauer:
            m = bus.recv(0.2)
            if time.time() - tf > 2: out.flush(); tf = time.time()   # Datei auch waehrend des Mitschnitts lesbar
            if m is None: continue
            n += 1
            if m.is_extended_id or not (0x700 <= m.arbitration_id <= 0x7FF): continue
            out.write('%.6f %03X %s\n' % (m.timestamp, m.arbitration_id, m.data.hex(' ').upper()))
        out.write('# Frames gesamt %d\n' % n)
finally:
    bus.shutdown()
