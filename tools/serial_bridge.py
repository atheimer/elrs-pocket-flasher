#!/usr/bin/env python3
"""Hold the board's serial port open (opening it resets the ESP32-S3) and bridge it to files.

  serial_bridge.py [port]        default /dev/ttyACM0
  echo read > $BRIDGE/cmd        send a command line (cmd is a FIFO)
  tail -f $BRIDGE/serial.log     everything the board prints

BRIDGE = $ELRS_BRIDGE_DIR or /tmp/elrs-bridge.
"""
import os, sys, time, threading, serial

port = sys.argv[1] if len(sys.argv) > 1 else '/dev/ttyACM0'
d = os.environ.get('ELRS_BRIDGE_DIR', '/tmp/elrs-bridge')
os.makedirs(d, exist_ok=True)
fifo = os.path.join(d, 'cmd')
if not os.path.exists(fifo):
    os.mkfifo(fifo)
log = open(os.path.join(d, 'serial.log'), 'ab', buffering=0)

def open_port():
    while True:
        try:
            s = serial.Serial()
            s.port, s.baudrate, s.timeout, s.dtr, s.rts = port, 115200, 0.2, False, False
            s.open()
            log.write(b'\n[bridge] port open\n')
            return s
        except Exception as e:
            time.sleep(1)

ser = open_port()

def writer():
    while True:
        with open(fifo, 'rb') as f:  # blocks until someone writes
            for line in f:
                try:
                    ser.write(line.rstrip(b'\r\n') + b'\n')
                    shown = line.rstrip()
                    if shown.startswith(b'wifi add') and b'|' in shown:  # never log a password
                        shown = shown.split(b'|', 1)[0] + b'|***'
                    log.write(b'[bridge] sent: ' + shown + b'\n')
                except Exception:
                    pass

threading.Thread(target=writer, daemon=True).start()
while True:
    try:
        data = ser.read(4096)
        if data:
            log.write(data)
    except Exception:
        log.write(b'\n[bridge] port lost, reopening\n')
        try:
            ser.close()
        except Exception:
            pass
        time.sleep(1)
        ser = open_port()
