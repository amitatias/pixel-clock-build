"""Back cap v2 for the pixel clock: 3 MX keys in the top wall + cable out the back.

Built from the v1 cap (enclosure/v1/clock_back_cap.stl) so the ridge, magnet
pockets and outer size stay exactly as printed before.

Coordinates (same as v1, print orientation): z=0 is the back face (on the bed),
z grows toward the front shell. y=0 is the BOTTOM edge, y=165.6 the TOP edge.
Seen from the front of the clock, +x is to the RIGHT.

Run:  python3 enclosure/back_cap_v2.py   (needs: pip install manifold3d trimesh)
Out:  enclosure/back_cap_v2.stl and enclosure/mx_test_coupon.stl
"""
import os
import numpy as np
import trimesh
import manifold3d as mf

HERE = os.path.dirname(os.path.abspath(__file__))

# ---- v1 facts (measured from the v1 STL) ----
SIZE = 165.6        # outer square
WALL = 2.4          # side wall thickness
PLATE = 3.0         # back plate thickness
WALL_TOP = 16.0     # top of the side walls (ridge 16..17.5 sits above)
SPLIT_Z = 10.0      # plain-wall height where we stretch the cap
SLOT = (74.8, 90.8, 6.0, 16.0)  # v1 cable slot in the bottom wall: x0,x1,z0,z1

# ---- v2 parameters ----
EXTRA = 6.0         # cap gets this much deeper (17.5 -> 23.5) to fit the switches
HOLE_SHRINK = 0.3   # Ender-3 V3 makes holes ~0.3-0.4 smaller
MX_HOLE = 14.5        # MX plate cutout: coupon hole 3 (14.5) snapped best on the Ender-3 V3
MX_PLATE = 1.5      # MX clips need a 1.5 mm plate
MX_POCKET = 16.0    # thinned area around each hole (inside face)
KEY_PITCH = 19.05   # standard key spacing
KEY_Z = 12.5        # key centre height on the top wall (from the back face)
KEY_CX = SIZE / 2   # middle key (Volt) centred
WIRE_SLIT = 3.0     # slit between neighbouring key holes for the wire that already joins the switches (2-2.5 mm wire + shrink)
CABLE_W, CABLE_H = 20.5, 12.5  # obround hole in the back: a whole USB-A plug (overmold up to ~20x12) passes
CABLE_Y = 22.0      # hole centre, from the bottom edge


def to_manifold(tm):
    return mf.Manifold(mf.Mesh(vert_properties=np.asarray(tm.vertices, np.float32),
                               tri_verts=np.asarray(tm.faces, np.uint32)))


def to_trimesh(m):
    mesh = m.to_mesh()
    return trimesh.Trimesh(vertices=mesh.vert_properties[:, :3], faces=mesh.tri_verts)


def box(x0, x1, y0, y1, z0, z1):
    return mf.Manifold.cube([x1 - x0, y1 - y0, z1 - z0]).translate([x0, y0, z0])


def obround(cx, cy, w, h, z0, z1):
    r = h / 2
    c = mf.Manifold.cylinder(z1 - z0, r, r, 64)
    shape = (box(-(w / 2 - r), w / 2 - r, -r, r, 0, z1 - z0)
             + c.translate([-(w / 2 - r), 0, 0]) + c.translate([w / 2 - r, 0, 0]))
    return shape.translate([cx, cy, z0])


def build_cap():
    v1 = to_manifold(trimesh.load(os.path.join(HERE, "v1", "clock_back_cap.stl")))

    # 1. close the v1 bottom cable slot (cable now leaves through the back)
    x0, x1, z0, z1 = SLOT
    v1 = v1 + box(x0, x1, 0, WALL, z0, z1)

    # 2. stretch: cut at SPLIT_Z, lift the top part, fill the gap with plain wall
    big = 1000
    low = v1 ^ box(-1, SIZE + 1, -1, SIZE + 1, -1, SPLIT_Z)
    high = (v1 ^ box(-1, SIZE + 1, -1, SIZE + 1, SPLIT_Z, big)).translate([0, 0, EXTRA])
    ring = (box(0, SIZE, 0, SIZE, SPLIT_Z, SPLIT_Z + EXTRA)
            - box(WALL, SIZE - WALL, WALL, SIZE - WALL, SPLIT_Z - 1, SPLIT_Z + EXTRA + 1))
    cap = low + ring + high

    # 3. three MX keys in the top wall (y = SIZE)
    for i in (-1, 0, 1):
        cx = KEY_CX + i * KEY_PITCH
        h = MX_HOLE / 2
        cap -= box(cx - h, cx + h, SIZE - WALL - 1, SIZE + 1, KEY_Z - h, KEY_Z + h)
        p = MX_POCKET / 2
        cap -= box(cx - p, cx + p, SIZE - WALL - 1, SIZE - MX_PLATE, KEY_Z - p, KEY_Z + p)

    # 3b. wire slit through the web between neighbouring holes, at key-centre height.
    # The switches are soldered together first, so the joining wire slides into the
    # slit while each switch goes into its own hole. Keycaps hide it.
    w = WIRE_SLIT / 2
    for i in (-1, 0):
        x0 = KEY_CX + i * KEY_PITCH + MX_HOLE / 2 - 0.5
        x1 = KEY_CX + (i + 1) * KEY_PITCH - MX_HOLE / 2 + 0.5
        cap -= box(x0, x1, SIZE - WALL - 1, SIZE + 1, KEY_Z - w, KEY_Z + w)

    # 4. cable hole through the back plate
    cap -= obround(SIZE / 2, CABLE_Y, CABLE_W, CABLE_H, -1, PLATE + 1)
    return cap


def build_coupon():
    """1.5 mm plate with 3 holes (14.1 / 14.3 / 14.5) to test the switch snap fit.
    Notches on the edge count the hole: 1 notch = 14.1, 2 = 14.3, 3 = 14.5."""
    sizes = (14.1, 14.3, 14.5)
    plate = box(0, 3 * 20 + 4, 0, 24, 0, MX_PLATE)
    for i, s in enumerate(sizes):
        cx = 2 + 10 + i * 20
        plate -= box(cx - s / 2, cx + s / 2, 12 - s / 2, 12 + s / 2, -1, 3)
        for n in range(i + 1):
            plate -= box(cx - 4 + n * 3, cx - 3 + n * 3, -1, 1.5, -1, 3)
    return plate


if __name__ == "__main__":
    cap = build_cap()
    out = to_trimesh(cap)
    out.export(os.path.join(HERE, "back_cap_v2.stl"))
    print("back_cap_v2:", out.extents.round(2), "watertight", out.is_watertight)
    c = to_trimesh(build_coupon())
    c.export(os.path.join(HERE, "mx_test_coupon.stl"))
    print("coupon:", c.extents.round(2), "watertight", c.is_watertight)
