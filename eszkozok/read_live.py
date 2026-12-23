import sys, time
from pathlib import Path
try:
    import serial
except ImportError:
    import subprocess
    subprocess.check_call([sys.executable, "-m", "pip", "install", "pyserial"])
    import serial

port = "COM9"
out = Path(r"C:\Users\gaala\Desktop\Zenelejatszo\factory\boot_villog_live.txt")
ser = serial.Serial()
ser.port = port
ser.baudrate = 115200
ser.timeout = 0.2
ser.dtr = False
ser.rts = False
ser.open()
time.sleep(0.2)
deadline = time.time() + 12
buf = bytearray()
while time.time() < deadline:
    chunk = ser.read(4096)
    if chunk:
        buf.extend(chunk)
ser.close()
text = buf.decode("utf-8", "replace")
out.write_text(text, encoding="utf-8")
print("bytes", len(buf))
print("reset", "rst:" in text)
for key in ("Music UI", "Track change", "play_index", "Guru", "abort", "rst:", "opening file", "Track ended"):
    if key in text:
        print("hit", key)
print("--- tail ---")
print(text[-1500:] if text else "(empty)")
