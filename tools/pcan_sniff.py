"""Passiver Mitschnitt mit PCAN-USB (500 kbit/s, Listen-Only), nur Diagnose-IDs 0x700-0x7FF.
Aufruf: python pcan_sniff.py <sekunden> <ausgabedatei>"""
import sys, time, can

dauer = float(sys.argv[1]); out = open(sys.argv[2], 'w', encoding='ascii')
try:
    bus = can.Bus(interface='pcan', channel='PCAN_USBBUS1', bitrate=500000, state=can.BusState.PASSIVE)
except Exception as e:
    bus = can.Bus(interface='pcan', channel='PCAN_USBBUS1', bitrate=500000)
    out.write('# Listen-Only nicht verfuegbar: %s\n' % e)
t0 = time.time(); n = 0
while time.time() - t0 < dauer:
    m = bus.recv(0.2)
    if m is None: continue
    n += 1
    if m.is_extended_id or not (0x700 <= m.arbitration_id <= 0x7FF): continue
    out.write('%.3f %03X %s\n' % (m.timestamp, m.arbitration_id, m.data.hex(' ').upper()))
out.write('# Frames gesamt %d\n' % n)
bus.shutdown(); out.close()
