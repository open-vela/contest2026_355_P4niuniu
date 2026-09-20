#!/usr/bin/env python3
"""ESP32-P4X openvela serial monitor.

Single long-window capture (per known board pitfall: every connect resets
the board; keep ONE session open from before boot).

Usage:
  python3 tools/p4x_mon.py [port] [seconds]
  python3 tools/p4x_mon.py /dev/cu.usbmodem101 180 --send "tbdemo paint" --at 30

- Connect resets the board; script waits and logs everything from boot.
- --send writes ONE whole line burst at second --at (slow char-by-char
  typing loses characters on this board; a single write() does not).
- Output mirrored to /tmp/p4x_mon.log.
"""
import sys
import time
import glob
import serial

args = [a for a in sys.argv[1:] if not a.startswith("--")]
port = None
secs = 180.0
if len(args) > 0 and args[0].startswith("/dev/"):
    port = args[0]
if len(args) > (1 if port else 0):
    secs = float(args[1 if port else 0])

send = None
at = 15.0
if "--send" in sys.argv:
    send = sys.argv[sys.argv.index("--send") + 1]
if "--at" in sys.argv:
    at = float(sys.argv[sys.argv.index("--at") + 1])

if port is None:
    cands = sorted(glob.glob("/dev/cu.usbmodem*"))
    if len(cands) != 1:
        sys.exit(f"ERROR: expected exactly one usbmodem port, got {cands}; pass one explicitly")
    port = cands[0]

log = open("/tmp/p4x_mon.log", "wb")
print(f"=== p4x_mon on {port} for {secs}s (connect will reset the board) ===")

if "--noreset" in sys.argv:
    # Open WITHOUT toggling DTR/RTS so the board is not reset: lets us
    # observe an in-flight cold boot instead of causing a warm one.
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = 115200
    ser.timeout = 1
    ser.dtr = False
    ser.rts = False
    ser.open()
else:
    ser = serial.Serial(port, 115200, timeout=1)
# No DTR/RTS toggling beyond what open already did; the reset it causes is
# exactly how we get a clean boot log.
t0 = time.time()
sent = False
while time.time() - t0 < secs:
    data = ser.read(4096)
    if data:
        sys.stdout.write(data.decode("utf-8", "replace"))
        sys.stdout.flush()
        log.write(data)
        log.flush()
    if send and not sent and time.time() - t0 >= at:
        ser.write((send + "\n").encode())  # one whole-line burst
        sent = True
        print(f"\n=== sent: {send} ===")

log.close()
print(f"\n=== done, log at /tmp/p4x_mon.log ===")
