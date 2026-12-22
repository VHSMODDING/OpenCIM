#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Export generated tram icons to the game's BGRA DDS button format.

Uses macOS sips only to resize; PNG decoding and DDS writing need no packages.
Run from the repository root after changing content/opencim/ui/*.png.
"""
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parent.parent / 'content/opencim/ui'


def rgba_png(path):
    data = path.read_bytes()
    offset, packed = 8, bytearray()
    while offset < len(data):
        size = struct.unpack_from('>I', data, offset)[0]
        kind, chunk = data[offset+4:offset+8], data[offset+8:offset+8+size]
        if kind == b'IHDR':
            width, height, depth, color, _, _, interlace = struct.unpack('>IIBBBBB', chunk)
            if depth != 8 or color not in (2, 6) or interlace:
                raise ValueError('Expected non-interlaced RGB(A)8 PNG')
        if kind == b'IDAT':
            packed.extend(chunk)
        offset += size + 12
    pixels = zlib.decompress(packed)
    channels = 4 if color == 6 else 3
    stride, decoded, previous = width*channels, bytearray(), bytearray(width*channels)
    for y in range(height):
        mode = pixels[y*(stride+1)]
        row = bytearray(pixels[y*(stride+1)+1:(y+1)*(stride+1)])
        for x in range(stride):
            a = row[x-channels] if x >= channels else 0
            b, c = previous[x], previous[x-channels] if x >= channels else 0
            if mode == 4:
                p = a+b-c
                da, db, dc = abs(p-a), abs(p-b), abs(p-c)
                predictor = a if da <= db and da <= dc else b if db <= dc else c
            else:
                predictor = (0, a, b, (a+b)//2)[mode]
            row[x] = (row[x]+predictor) & 255
        for x in range(0, stride, channels):
            decoded.extend(row[x:x+3])
            decoded.append(row[x+3] if channels == 4 else 255)
        previous = row
    return width, height, decoded


def export(source):
    with tempfile.TemporaryDirectory(prefix='opencim-icon-') as folder:
        resized = Path(folder) / '64.png'
        subprocess.run(['sips', '-z', '64', '64', str(source), '--out', str(resized)], check=True, stdout=subprocess.DEVNULL)
        width, height, rgba = rgba_png(resized)
    header = [124, 0x100F, height, width, width*4, 0, 0] + [0]*11
    header += [32, 0x41, 0, 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000, 0x1000, 0, 0, 0, 0]
    for suffix in ('', '_ho', '_se'):
        bgra = bytearray()
        for i in range(0, len(rgba), 4):
            r, g, b, a = rgba[i:i+4]
            if suffix == '_ho':
                r, g, b = [min(255, round(v*1.2)) for v in (r, g, b)]
            elif suffix == '_se':
                r, g, b = min(255, round(r*1.1+15)), min(255, round(g*1.05+9)), round(b*0.85)
            bgra.extend((b, g, r, a))
        source.with_name(source.stem+suffix+'.dds').write_bytes(b'DDS '+struct.pack('<31I', *header)+bgra)


if __name__ == '__main__':
    for variant in ('grass', 'left', 'right'):
        export(ROOT / f'tram-rails-{variant}.png')
