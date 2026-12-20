"""Independent HMAC/packet verification of the native C++ fixture."""
import hashlib
import hmac
import struct
import subprocess
import sys
from pathlib import Path

exe = Path(sys.argv[1]).resolve()
result = subprocess.run([str(exe)], capture_output=True, text=True, check=True)
packet = bytes.fromhex(result.stdout.splitlines()[0])
assert packet[-8:] == hmac.new(bytes(range(32)), packet[:-8], hashlib.sha256).digest()[:8]
assert packet[0] == 3 and len(packet) == 64
assert struct.unpack_from('<HHHBI', packet, 1) == (3001, 64, 65432, 0, 1791061200)
assert struct.unpack_from('<BBHiiHHB', packet, 14) == (0x11, 0, 0x103d, 519059786, -22394294, 10, 2, 8)
assert packet[31:39] == bytes(8)
assert packet[39:41] == b'\0\x01'
assert packet[41:56] == bytes(15)
print(result.stdout.splitlines()[-1])
print('PASS: independent Python HMAC and V3 wire-layout verification')
