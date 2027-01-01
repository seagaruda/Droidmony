#!/usr/bin/env python3
"""shaders.py GPU.LOG FOLDER: writes the shaders that a phone's compiler has died of as files of SPIR-V (drivers/vkbridge/net.h puts them into gpu.log)

A line is "spv PROCESS.NUMBER STAGE PART/PARTS BASE64", packed with zlib. The file is called PROCESS.NUMBER.STAGE.spv; the stage is Vulkan's, in hexadecimal: 1 vertex, 10 fragment, 20 compute.
"""
import base64, pathlib, re, sys, zlib

if len(sys.argv) != 3: sys.exit(__doc__)
to = pathlib.Path(sys.argv[2]); to.mkdir(parents=True, exist_ok=True); found = {}
for l in open(sys.argv[1], errors='replace'):
    m = re.fullmatch(r'spv (\d+\.\d+) ([0-9a-f]+) (\d+)/(\d+) ([A-Za-z0-9+/=]+)\s*', l)
    if m: found.setdefault((m[1], m[2], int(m[4])), {})[int(m[3])] = m[5]
for (which, stage, parts), have in found.items():
    f = to / f'{which}.{stage}.spv'
    if len(have) != parts: print(f'{f.name}: {len(have)} of {parts} parts, left out'); continue
    f.write_bytes(zlib.decompress(b''.join(base64.b64decode(have[i]) for i in range(1, parts + 1)))); print(f'{f}: {f.stat().st_size} bytes')
