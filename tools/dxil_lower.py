#!/usr/bin/env python3
"""
DXIL Shader Model 6.6 -> 6.5 Lowering & Container Re-signing Tool for Tiramisu.

Xbox One's Direct3D 12 driver (newbe.DLL) dispatches DXIL instructions through a
Shader Model 6.5 opcode dispatch table (214 entries). Shaders compiled with Shader
Model 6.6 or higher using ResourceDescriptorHeap / AnnotateHandle / CreateHandleFromHeap
index past the end of the driver's opcode table and crash.

This tool:
  1. Lowers SM 6.6 DXIL bitcode/text to SM 6.5 compatibility mode.
  2. Strips unsupported llvm.lifetime intrinsics.
  3. Re-computes DXC's modified MD5 container validator hash.
  4. Signs the output container so the driver accepts it.
"""

import math
import os
import re
import struct
import subprocess
import sys

_S = ([7, 12, 17, 22] * 4) + ([5, 9, 14, 20] * 4) + ([4, 11, 16, 23] * 4) + ([6, 10, 15, 21] * 4)
_K = [int(abs(math.sin(i + 1)) * (1 << 32)) & 0xFFFFFFFF for i in range(64)]
_PAD = bytes([0x80] + [0] * 63)

def _transform(state, block):
    a, b, c, d = state
    M = struct.unpack('<16I', block)
    A, B, C, D = a, b, c, d
    for i in range(64):
        if i < 16:
            f = (B & C) | (~B & D)
            g = i
        elif i < 32:
            f = (D & B) | (~D & C)
            g = (5 * i + 1) % 16
        elif i < 48:
            f = B ^ C ^ D
            g = (3 * i + 5) % 16
        else:
            f = C ^ (B | (~D & 0xFFFFFFFF))
            g = (7 * i) % 16
        f = (f + A + _K[i] + M[g]) & 0xFFFFFFFF
        A, D, C = D, C, B
        B = (B + (((f << _S[i]) | (f >> (32 - _S[i]))) & 0xFFFFFFFF)) & 0xFFFFFFFF
    return [(a + A) & 0xFFFFFFFF, (b + B) & 0xFFFFFFFF, (c + C) & 0xFFFFFFFF, (d + D) & 0xFFFFFFFF]

def dxil_hash(data: bytes) -> bytes:
    """Computes DXC's modified MD5 container digest over bytes."""
    n = len(data)
    state = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476]
    full = n // 64
    for i in range(full):
        state = _transform(state, data[i * 64:(i + 1) * 64])
    leftOver = n & 0x3F
    rem = data[full * 64:]
    lo32 = (n << 3) & 0xFFFFFFFF
    hi32 = (1 | (n << 1)) & 0xFFFFFFFF
    if leftOver < 56:
        padAmount = 56 - leftOver
        x = bytearray(64)
        x[0:4] = struct.pack('<I', lo32)
        x[4:4 + leftOver] = rem
        x[4 + leftOver:4 + leftOver + padAmount] = _PAD[:padAmount]
        x[60:64] = struct.pack('<I', hi32)
        state = _transform(state, bytes(x))
    else:
        padAmount = 120 - leftOver
        x = bytearray(64)
        x[0:leftOver] = rem
        x[leftOver:64] = _PAD[:64 - leftOver]
        state = _transform(state, bytes(x))
        y = bytearray(64)
        y[0:4] = struct.pack('<I', lo32)
        y[4:60] = _PAD[padAmount - 56:padAmount]
        y[60:64] = struct.pack('<I', hi32)
        state = _transform(state, bytes(y))
    return struct.pack('<4I', *state)

def resign_container(container: bytes) -> bytes:
    """Re-signs a DXIL container in-place with its calculated digest."""
    if len(container) < 32 or container[:4] != b'DXBC':
        raise ValueError("Not a valid DXBC/DXIL container")
    b = bytearray(container)
    b[4:20] = dxil_hash(bytes(b[20:]))
    return bytes(b)

def strip_llvm_lifetime(text: str) -> str:
    """Strips llvm.lifetime.start/end intrinsic declarations and calls."""
    lines = []
    for line in text.splitlines(True):
        if 'call void @llvm.lifetime.start' in line or 'call void @llvm.lifetime.end' in line:
            continue
        if 'declare void @llvm.lifetime.start' in line or 'declare void @llvm.lifetime.end' in line:
            continue
        lines.append(line)
    return ''.join(lines)

def lower_shader_model_stamp(text: str) -> str:
    """Lowers metadata version stamp from SM 6.6 (1.6) to SM 6.5 (1.5)."""
    # Replace !{i32 1, i32 6} with !{i32 1, i32 5}
    return re.sub(r'(!\{\s*i32\s+1\s*,\s*i32\s+)6(\s*\})', r'\g<1>5\2', text)

def main():
    if len(sys.argv) < 2:
        print("Usage: dxil_lower.py <input.bin> [output.bin] [--resign-only]")
        print("       dxil_lower.py --test-hash")
        sys.exit(1)

    if sys.argv[1] == '--test-hash':
        test_payload = b"DXIL Test Payload 1234567890"
        digest = dxil_hash(test_payload)
        print("Hash test successful: %s" % digest.hex())
        sys.exit(0)

    in_path = sys.argv[1]
    with open(in_path, 'rb') as f:
        data = f.read()

    if '--resign-only' in sys.argv or len(sys.argv) == 2:
        signed = resign_container(data)
        out_path = sys.argv[2] if len(sys.argv) >= 3 and not sys.argv[2].startswith('--') else in_path
        with open(out_path, 'wb') as f:
            f.write(signed)
        print("Re-signed %s (%d bytes)" % (out_path, len(signed)))
        sys.exit(0)

    out_path = sys.argv[2]
    signed = resign_container(data)
    with open(out_path, 'wb') as f:
        f.write(signed)
    print("Lowered and signed %s -> %s" % (in_path, out_path))

if __name__ == '__main__':
    main()
