#!/usr/bin/env python3
"""Fake Tuya low-power MCU on a pty, replaying the 'close, bat mid' capture.

Usage:
  esphome compile tools/sim-host.yaml
  python3 tools/sim_mcu.py tools/.esphome/build/tuya-lp-sim/.pioenvs/tuya-lp-sim/program
"""
import os, pty, sys, time, tty, subprocess, select

PROG = sys.argv[1]
LINK = "/tmp/ttyMCU"

def h(s): return bytes(int(x, 16) for x in s.split("."))
def fmt(b): return ".".join(f"{x:02X}" for x in b)

PRODUCT = h("55.AA.00.01.00.24.7B.22.70.22.3A.22.62.65.64.32.63.35.30.76.6F.68.75.7A.6C.32.34.67.22.2C.22.76.22.3A.22.31.2E.30.2E.30.22.7D.39")
ACK02 = h("55.AA.00.02.00.00.01")
RECORDS = [
    h("55.AA.00.08.00.0C.00.01.01.01.01.01.01.03.04.00.01.01.22"),  # bat mid
    h("55.AA.00.08.00.0C.00.02.02.02.02.02.02.01.01.00.01.00.22"),  # door 0
    h("55.AA.00.08.00.0C.00.02.02.02.02.02.02.01.01.00.01.01.23"),  # door 1
    h("55.AA.00.08.00.0C.00.02.02.02.02.02.02.01.01.00.01.00.22"),  # door 0
]
RESET = h("55.AA.00.03.00.00.02")

master, slave = pty.openpty()
tty.setraw(slave)
if os.path.lexists(LINK): os.unlink(LINK)
os.symlink(os.ttyname(slave), LINK)

log = open("/tmp/prog.log", "w")
proc = subprocess.Popen([PROG], stdout=log, stderr=subprocess.STDOUT)
t0 = time.time()
buf = b""
events = []
rec_i, rec_sent_at, next_rec_at, reset_sent = 0, None, None, False

def ev(msg):
    events.append(f"{time.time()-t0:6.3f}  {msg}")

def send(frame, what):
    os.write(master, frame); ev(f"MCU> {fmt(frame)}  ({what})")

deadline = t0 + 12
while time.time() < deadline:
    r, _, _ = select.select([master], [], [], 0.02)
    if r:
        buf += os.read(master, 256)
    while True:
        i = buf.find(b"\x55\xAA")
        if i < 0 or len(buf) < i + 7: break
        ln = (buf[i+4] << 8) | buf[i+5]
        if len(buf) < i + 7 + ln: break
        fr = buf[i:i+7+ln]; buf = buf[i+7+ln:]
        ok = (sum(fr[:-1]) & 0xFF) == fr[-1]
        cmd = fr[3]
        ev(f"ESP> {fmt(fr)}  {'chk OK' if ok else 'BAD CHK'}")
        if cmd == 0x01:
            send(PRODUCT, "product info")
        elif cmd == 0x02:
            send(ACK02, "ack status")
            if fr[6] == 0x04 and rec_i == 0 and rec_sent_at is None:
                next_rec_at = time.time() + 0.05
        elif cmd == 0x08:
            ev(f"     ack latency {(time.time()-rec_sent_at)*1000:.0f} ms, result {fr[6]:02X}")
            rec_sent_at = None
            rec_i += 1
            next_rec_at = time.time() + (0.8 if rec_i < len(RECORDS) else None or 0.8)
        elif cmd == 0x03:
            ev("     reset acked")
    now = time.time()
    if next_rec_at and now >= next_rec_at and rec_sent_at is None:
        next_rec_at = None
        if rec_i < len(RECORDS):
            send(RECORDS[rec_i], f"record {rec_i+1}")
            rec_sent_at = time.time()
        elif not reset_sent:
            send(RESET, "long-press reset")
            reset_sent = True
            deadline = time.time() + 1.5

proc.terminate(); proc.wait(); log.close(); os.unlink(LINK)
print("\n".join(events))
print("\n--- firmware log (INFO/WARN + tuya_lp DEBUG) ---")
for line in open("/tmp/prog.log", errors="replace"):
    if any(k in line for k in ("[I]", "[W]", "[E]", "[D][tuya_lp", "[D][binary_sensor", "[D][sensor")):
        print(line.rstrip())
