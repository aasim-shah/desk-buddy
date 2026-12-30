"""Saves the voice server's address and secret key on the board, over USB (make voice-pair)."""
import os, re, sys, time
import serial

port, server = sys.argv[1], sys.argv[2]
env = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".env")).read()
key = re.search(r"^VOICE_KEY=(\w+)", env, re.M)[1]
s = serial.Serial()
s.port, s.baudrate, s.timeout = port, 115200, 0.5
s.dtr = s.rts = False
s.open()


def read(seconds, until=None):
    end = time.time() + seconds
    while time.time() < end:
        line = s.readline().decode(errors="replace").strip()
        if line:
            print(line.replace(key, "<key>"), flush=True)
        if until and until in line:
            return True
    return False


if not read(30, 'Type "help"'):     # opening the port restarts the board
    s.write(b"\n")
s.write(f"voice {server} {key}\n".encode())
if not read(8, "Voice server saved"):
    sys.exit("The board did not answer. Is firmware/ on it (make flash)?")
read(40, "[voice] Connected")
