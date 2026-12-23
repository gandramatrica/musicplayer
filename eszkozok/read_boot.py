import sys
import time
from pathlib import Path

import serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM9"
seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 25
out_path = Path(sys.argv[3] if len(sys.argv) > 3 else r"C:\Users\gaala\Desktop\Zenelejatszo\factory\boot_blue.txt")

ser = serial.Serial(port, 115200, timeout=0.2)
ser.dtr = False
ser.rts = False
time.sleep(0.15)
deadline = time.time() + seconds
buf = bytearray()
while time.time() < deadline:
    chunk = ser.read(4096)
    if chunk:
        buf.extend(chunk)
ser.close()
text = buf.decode("utf-8", "replace")
out_path.write_text(text, encoding="utf-8")
print("bytes", len(buf))
keys = (
    "rst:",
    "Project name",
    "Guru",
    "abort",
    "assert",
    "panic",
    "Blue",
    "blue",
    "SD card",
    "file_iterator_new failed",
    "Failed to",
    "Backtrace",
    "Rebooting",
    "Brownout",
    "watchdog",
    "TG1WDT",
    "Cache error",
    "MusicPlayer",
    "Returned from app_main",
    "checksum",
    "invalid header",
)
for line in text.splitlines():
    if any(k.lower() in line.lower() for k in keys):
        print(line.encode("ascii", "replace").decode())
print("--- tail ---")
for line in text.splitlines()[-25:]:
    print(line.encode("ascii", "replace").decode())
