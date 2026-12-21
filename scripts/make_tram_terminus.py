#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The tram termini of OpenCiM: content/opencim/tracks/<kind>_terminus.object.

They replace the look and the lanes of the original's tram dead ends
(drawn below with the end at +x, written half a turn round as the
originals lie, the end at -x)
(metro/objects/tracks/{small,large,avenue}_deadend.object). Same rails as
the original (the strip of metro/objects/tracks/tram.dds, 1.4 m wide, one
texture length every 6 m) on both tracks to the end, and a crossover: from
the end of the track coming in, back onto the other track, joining it at a
lane node of the track piece before. The tram stops at the end, changes cab
and leaves over the crossover (RoadNetwork's tram turns).

Lanes, as the original track pieces name them (t-<letter><index>):
  t-b  the track coming in (+x), to the end
  t-c  the crossover, from the end back onto the other track (-x)
  t-a  the other track from the end (-x), when the crossover joins nothing

Layout of an .object: docs/formats/object.md. Run from anywhere:
  python3 scripts/make_tram_terminus.py
"""
import math
import os
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "content", "opencim", "tracks")

# The game's tram material, named by its path (CityRenderer reads a name
# starting with '/' as a path in the game files).
MATERIAL = b"/metro/objects/tracks/tram"
# Colours and flags of the original slots (small_deadend.object).
SLOT = bytes.fromhex("000000ff00040000808080ff808080ffffffffffffffffff")

# kind: (half the distance between the tracks, the piece's half length,
#        where the crossover joins the other track: a lane node of the piece before)
KINDS = {
    "small": (1.5, 3.0, -9.0),
    "avenue": (1.5, 6.0, -18.0),
    "large": (4.5, 6.0, -30.0),
}
HALF_WIDTH = 0.7            # of a rail strip
V_OUT, V_IN = -0.8125, -0.9375  # the strip's row in tram.dds
U_METRES = 6.0              # one texture length
LIFT = 0.03                 # the crossover over the straight rails
END_MARGIN = 0.5            # where a tram stops before the end


def smooth(t):
    return t * t * (3 - 2 * t)


def smooth_slope(t):
    return 6 * t * (1 - t)


def strip(points, y, verts, idx):
    """A rail strip along points [(x, z)], with its texture along it."""
    base = len(verts)
    u = 0.0
    for i, (x, z) in enumerate(points):
        if i:
            u += math.hypot(x - points[i - 1][0], z - points[i - 1][1]) / U_METRES
        a = points[max(i - 1, 0)]
        b = points[min(i + 1, len(points) - 1)]
        dx, dz = b[0] - a[0], b[1] - a[1]
        n = math.hypot(dx, dz)
        sx, sz = -dz / n, dx / n  # across the strip
        verts.append((x + sx * HALF_WIDTH, y, z + sz * HALF_WIDTH, u, V_OUT))
        verts.append((x - sx * HALF_WIDTH, y, z - sz * HALF_WIDTH, u, V_IN))
    for i in range(len(points) - 1):
        p = base + 2 * i
        # Both faces: decals are drawn without culling, but keep them up.
        idx += [p, p + 2, p + 1, p + 1, p + 2, p + 3]


def heading_quaternion(fx, fz):
    """The stored rotation of a node whose lane goes towards (fx, 0, fz)."""
    phi = math.atan2(fz, -fx)
    cy, sy = math.cos(phi / 2), math.sin(phi / 2)
    s = c = math.sqrt(0.5)
    x, y, z, w = cy * s, c * sy, -sy * s, cy * c
    return (-x, -y, -z, w)  # the file keeps the conjugate


def node(name, x, z, fx, fz):
    # Drawn with the end at +x, the piece has it at -x: half a turn.
    x, z, fx, fz = -x, -z, -fx, -fz
    q = heading_quaternion(fx, fz)
    body = struct.pack("<I", 0) + name.encode().ljust(32, b"\0") + struct.pack("<3f4f", x, 0.0, z, *q)
    return struct.pack("<II", 0x02600000, len(body)) + body


def chunk(kind, body):
    return struct.pack("<II", kind, len(body)) + body


def build(kind):
    h, half, join = KINDS[kind]
    end = half - END_MARGIN
    verts, idx = [], []
    # Both tracks to the end of the piece, as the original dead end.
    for z in (-h, h):
        strip([(-half, z), (0.0, z), (half, z)], 0.0, verts, idx)
    # The crossover: an S from the end of the track coming in (+h) back to
    # the other track (-h) at the join.
    steps = 24
    curve = []
    for i in range(steps + 1):
        t = i / steps
        curve.append((half + (join - half) * t, h - 2 * h * smooth(t)))
    strip(curve, LIFT, verts, idx)

    # Drawn with the end at +x; the original dead ends have it at -x (their
    # open side, the connection 0x40 turned as the mesh lies, at +x): half a turn.
    vertex_bytes = b"".join(struct.pack("<3f3fI2f", -x, y, -z, 0.0, 1.0, 0.0, 0x80808080, u, v) for x, y, z, u, v in verts)
    mesh = chunk(0x02011000, struct.pack("<I", len(verts)) + vertex_bytes)
    mesh += chunk(0x02012000, struct.pack("<I", len(idx)) + struct.pack("<%dI" % len(idx), *idx))
    slot = MATERIAL.ljust(32, b"\0") + SLOT + struct.pack("<4I", 0, len(verts), 0, len(idx))
    mesh += chunk(0x02013000, struct.pack("<I", 1) + chunk(0x02013100, slot))

    nodes = b""
    # t-b: in, to the end.
    for i, x in enumerate((-half, 0.0, end)):
        nodes += node("t-b%d" % i, x, h, 1.0, 0.0)
    # t-c: the crossover, from the end.
    lane = [(end, h)] + [(half + (join - half) * t, h - 2 * h * smooth(t)) for t in (i / 8 for i in range(1, 9))]
    for i, (x, z) in enumerate(lane):
        t = (x - half) / (join - half) if x <= half else 0.0
        dz = -2 * h * smooth_slope(max(t, 0.0)) / (join - half)  # dz / dx
        n = math.hypot(1.0, dz)
        nodes += node("t-c%d" % i, x, z, -1.0 / n, -dz / n)
    # t-a: the other track from the end, when the crossover joins nothing.
    for i, x in enumerate((end, 0.0, -half)):
        nodes += node("t-a%d" % i, x, -h, -1.0, 0.0)

    name = ("tram_%s_terminus" % kind).encode().ljust(32, b"\0")
    body = name + struct.pack("<7f", 0, 0, 0, 0, 0, 0, 1) + chunk(0x02010000, mesh) + nodes
    return chunk(0x02000000, body)


def main():
    os.makedirs(OUT, exist_ok=True)
    for kind in KINDS:
        path = os.path.join(OUT, "%s_terminus.object" % kind)
        with open(path, "wb") as f:
            f.write(build(kind))
        print(os.path.normpath(path))


if __name__ == "__main__":
    main()
