#!/usr/bin/env python3
"""Generate the SolidCraft batch that cuts the honeycomb vents of display_case_v2.sc.

Writes a JSON list of SolidCraft commands (for the MCP `batch` tool's `path`):
one sketch of pointy hexagons per face, each cut by one extrude.
  - back cover: solid zone in the middle for the glued magnet bar (планка.stl)
  - side walls (±X) and end walls (±Y): 3 rows, vertex up along Z (prints without supports)

Frame: case centred in XY, Z = 0 front face, Z = D rear rim. Positions are numbers,
so rerun this after changing D, the bar size or the cable hole, and replace the
Hex* features.

usage: python3 gen_hex_vents.py OUT.json
"""
import json
import math
import sys

S = 5.0            # hexagon across flats
WEB = 1.6          # bar between hexagons
PX = S + WEB       # pitch along a row
PY = PX * math.sqrt(3) / 2   # row pitch
R = S / math.sqrt(3)         # circumradius (vertex distance)

D, COV_T, WALL = 24.0, 1.5, 2.0

# back cover
COVER_XL, COVER_YL = 25.6, 48.8          # hexes stay inside the lip
BOSSES = [(0.0, 3.0), (0.0, 23.0), (0.0, -17.0)]   # magnet bosses inside, r 5
BOSS_R, BOSS_KEEP = 5.0, 1.2
PAD_LX, PAD_LY, PAD_M = 40.0, 20.0, 2.0  # glued bar footprint (long side along X) + margin

# walls: rows between the front plate and the cover lip
Z_LO, Z_HI = 3.0, 21.0
ZC = (2.5 + 21.0) / 2
SIDE_YL = 46.0                     # clear of the corner columns (|y| >= 47.5)
END_XL = 23.0                      # clear of the corner columns (|x| >= 24)
KH_Z, KH_R, KH_W, KH_KEEP = D - 10.5, 2.5, 1.0, 1.5   # cable keyhole on the end walls


def hexagon(cx, cy):
    return [(cx + R * math.cos(math.radians(90 + 60 * i)),
             cy + R * math.sin(math.radians(90 + 60 * i))) for i in range(6)]


def seg_dist(p, a, b):
    ax, ay = a; bx, by = b; px, py = p
    dx, dy = bx - ax, by - ay
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy)))
    return math.hypot(px - ax - t * dx, py - ay - t * dy)


def dist_to_hex(p, cx, cy):
    """Distance from point p to the hexagon at (cx, cy); 0 inside."""
    h = hexagon(cx, cy)
    inside = all(((h[(i + 1) % 6][0] - h[i][0]) * (p[1] - h[i][1])
                  - (h[(i + 1) % 6][1] - h[i][1]) * (p[0] - h[i][0])) >= 0 for i in range(6))
    return 0.0 if inside else min(seg_dist(p, h[i], h[(i + 1) % 6]) for i in range(6))


def grid(rows, cols_half):
    for k in rows:
        off = 0.0 if k % 2 == 0 else PX / 2
        for j in range(-cols_half, cols_half + 1):
            yield j * PX + off, k


def cover_centres():
    out = []
    for cx, k in grid(range(-10, 11), 6):
        cy = k * PY
        if abs(cx) + S / 2 > COVER_XL or abs(cy) + R > COVER_YL:
            continue
        if any(dist_to_hex(b, cx, cy) < BOSS_R + BOSS_KEEP for b in BOSSES):
            continue
        if abs(cx) - S / 2 < PAD_LX / 2 + PAD_M and abs(cy) - R < PAD_LY / 2 + PAD_M:
            continue
        out.append((cx, cy))
    return out


def wall_centres(half_len, keyhole):
    """(u, z) centres on a wall; u runs along the wall."""
    out = []
    for u, k in grid((-1, 0, 1), 8):
        z = ZC + k * PY
        if z - R < Z_LO or z + R > Z_HI or abs(u) + S / 2 > half_len:
            continue
        if keyhole:
            if dist_to_hex((0.0, KH_Z), u, z) < KH_R + KH_KEEP:
                continue
            # slot from the hole up to the rim
            if abs(u) - S / 2 < KH_W + KH_KEEP and z + R > KH_Z:
                continue
        out.append((u, z))
    return out


def sketch_cut(name, plane, offset, centres, distance, direction, target):
    cmds = [{"command": "sketch.create",
             "params": {"plane": plane, "offset": offset, "name": name + "Sketch"}}]
    for x, y in centres:
        cmds.append({"command": "sketch.polygon.inscribed",
                     "params": {"center": [round(x, 4), round(y, 4)], "radius": round(R, 5),
                                "sides": 6, "angle": 90}})
    cmds.append({"command": "sketch.finish", "params": {}})
    cmds.append({"command": "solid.extrude",
                 "params": {"sketch": name + "Sketch", "distance": distance,
                            "direction": direction, "operation": "cut",
                            "targets": [target], "name": name}})
    return cmds


def main():
    area = 1.5 * math.sqrt(3) * R * R
    cover = cover_centres()
    side = wall_centres(SIDE_YL, keyhole=False)
    end = wall_centres(END_XL, keyhole=True)
    cmds = []
    cmds += sketch_cut("HexCover", "XY", "D + cov_t", cover, "cov_t + 0.1", "negative", "Cover")
    # YZ plane: sketch x = +Y, y = +Z
    cmds += sketch_cut("HexSideR", "YZ", "W/2", side, "wall + 0.2", "negative", "Case")
    cmds += sketch_cut("HexSideL", "YZ", "-W/2", side, "wall + 0.2", "positive", "Case")
    # XZ plane: sketch x = +X, y = -Z
    end_xz = [(u, -z) for u, z in end]
    cmds += sketch_cut("HexEndB", "XZ", "L/2", end_xz, "wall + 0.2", "negative", "Case")
    cmds += sketch_cut("HexEndF", "XZ", "-L/2", end_xz, "wall + 0.2", "positive", "Case")
    with open(sys.argv[1], "w") as f:
        json.dump(cmds, f)
    removed_cover = len(cover) * area * COV_T
    removed_walls = (2 * len(side) + 2 * len(end)) * area * WALL
    print(f"cover {len(cover)}, side wall {len(side)} each, end wall {len(end)} each")
    print(f"removed: cover {removed_cover:.2f} mm3, walls {removed_walls:.2f} mm3")


if __name__ == "__main__":
    main()
