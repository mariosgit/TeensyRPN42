#!/usr/bin/env python3
"""Turn SolidCraft's per-body 3MF export of TeensyRPN42_keycaps.sc into print files.

  python3 export_keycaps.py raw_export.3mf ../TeensyRPN42_keycaps

writes  <out>.3mf   one object, parts "Caps" + "Legends" (aligned; Bambu: 2nd filament on Legends)
        <out>.stl   caps + legends in one mesh (aligned, single colour)

Every key is flipped face-down (rotation 180 deg about X): top face on the bed (z = 0), legs up.
The layout is centred on (CX, CY) of the build plate.
"""
import re, struct, sys, zipfile
import xml.etree.ElementTree as ET
from collections import OrderedDict

NS = "http://schemas.microsoft.com/3dmanufacturing/core/2015/02"
CAP_TOP = 11.72          # cap_z + cap_h in the design
CX, CY = 128.0, 128.0    # plate centre (256 mm Bambu plates)


def read_meshes(path):
    with zipfile.ZipFile(path) as z:
        root = ET.fromstring(z.read("3D/3dmodel.model"))
    out = []
    for obj in root.iter(f"{{{NS}}}object"):
        mesh = obj.find(f"{{{NS}}}mesh")
        if mesh is None:
            continue
        v = [(float(e.get("x")), float(e.get("y")), float(e.get("z")))
             for e in mesh.find(f"{{{NS}}}vertices")]
        t = [(int(e.get("v1")), int(e.get("v2")), int(e.get("v3")))
             for e in mesh.find(f"{{{NS}}}triangles")]
        out.append((obj.get("name"), v, t))
    return out


def flip(v):
    # 180 deg about X (proper rotation, winding stays valid), top face to z = 0
    return [(x, -y, CAP_TOP - z) for x, y, z in v]


def merge(meshes):
    V, T = [], []
    for v, t in meshes:
        o = len(V)
        V += v
        T += [(a + o, b + o, c + o) for a, b, c in t]
    return V, T


def main(raw, out):
    meshes = read_meshes(raw)
    keys = OrderedDict()
    for name, v, t in meshes:
        key = re.sub(r"_legend( \(\d+\))?$", "", name)
        part = "legend" if key != name else "cap"
        keys.setdefault(key, {"cap": [], "legend": []})[part].append((flip(v), t))
    if len(keys) != 37:
        print(f"note: {len(keys)} keys (subset export)")

    # layout centre after flipping
    allv = [p for k in keys.values() for v, _ in k["cap"] for p in v]
    mx = (min(p[0] for p in allv) + max(p[0] for p in allv)) / 2
    my = (min(p[1] for p in allv) + max(p[1] for p in allv)) / 2
    dx, dy = CX - mx, CY - my

    caps, legs = [], []
    for parts in keys.values():
        for v, t in parts["cap"]:
            caps.append(([(x + dx, y + dy, z) for x, y, z in v], t))
        for v, t in parts["legend"]:
            legs.append(([(x + dx, y + dy, z) for x, y, z in v], t))
    caps, legs = merge(caps), merge(legs)

    def obj(oid, name, VT):
        V, T = VT
        vs = "".join(f'<vertex x="{x:.5f}" y="{y:.5f}" z="{z:.5f}"/>' for x, y, z in V)
        ts = "".join(f'<triangle v1="{a}" v2="{b}" v3="{c}"/>' for a, b, c in T)
        return f'<object id="{oid}" type="model" name="{name}"><mesh><vertices>{vs}</vertices><triangles>{ts}</triangles></mesh></object>'

    res = (obj(1, "Caps", caps) + obj(2, "Legends", legs) +
           '<object id="3" type="model" name="TeensyRPN42_keycaps"><components>'
           '<component objectid="1"/><component objectid="2"/></components></object>')
    model = ('<?xml version="1.0" encoding="UTF-8"?>\n'
             f'<model unit="millimeter" xml:lang="en-US" xmlns="{NS}">'
             '<metadata name="Application">SolidCraft + export_keycaps.py</metadata>'
             f'<resources>{res}</resources><build><item objectid="3"/></build></model>')
    with zipfile.ZipFile(raw) as zin, zipfile.ZipFile(out + ".3mf", "w", zipfile.ZIP_DEFLATED) as zout:
        for n in zin.namelist():
            zout.writestr(n, model if n == "3D/3dmodel.model" else zin.read(n))

    V, T = merge([caps, legs])
    with open(out + ".stl", "wb") as f:
        f.write(b"TeensyRPN42 keycaps (caps + legends)".ljust(80, b" "))
        f.write(struct.pack("<I", len(T)))
        for a, b, c in T:
            p, q, r = V[a], V[b], V[c]
            u = [q[i] - p[i] for i in range(3)]
            w = [r[i] - p[i] for i in range(3)]
            n = (u[1]*w[2]-u[2]*w[1], u[2]*w[0]-u[0]*w[2], u[0]*w[1]-u[1]*w[0])
            l = sum(x*x for x in n) ** 0.5 or 1.0
            f.write(struct.pack("<12fH", *(x / l for x in n), *p, *q, *r, 0))
    print(f"{len(keys)} keys -> {out}.3mf (1 object: Caps + Legends), {out}.stl")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
