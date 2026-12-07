#!/usr/bin/env python3
# Laver haendelseslog.bin: en Windows MESSAGETABLE med hændelses-id 1000-1007, hvor teksten blot er "%1"
# (selve meddelelsen). Bruges af Hændelsesviser, når OneSFTP er registreret som kilde.
# Kør:  python3 tools/lav-haendelseslog-bin.py  (resultatet ligger i repoet, så bygget kræver ikke Python)
import struct
LOW, HIGH = 1000, 1007
entries = b""
for _ in range(LOW, HIGH + 1):
    txt = "%1\r\n\0".encode("utf-16-le")
    ln = 4 + len(txt)
    ln += (-ln) % 4
    entries += struct.pack("<HH", ln, 1) + txt + b"\0" * (ln - 4 - len(txt))
data = struct.pack("<I", 1) + struct.pack("<III", LOW, HIGH, 4 + 12) + entries
open("haendelseslog.bin", "wb").write(data)
print(len(data), "bytes")
