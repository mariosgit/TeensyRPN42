#!/usr/bin/env python3
"""Generate SolidCraft batch files for TeensyRPN42_keycaps.sc.

Key centres = switch centres SW38..SW78 in TeensyRPN42_case_check.sc world coords
(x as KiCad, y = -KiCad y, z: board bottom = 0, keycap underside on Choc stem top 9.72).
Labels = main labels of the HP-42S (shift labels are on the case).
"""
import json, pathlib

OUT = pathlib.Path(__file__).parent

# (row, col, cx, cy, width_param, name, text, size_param)   text None -> shift patch
KEYS = [
    # row 1
    (1, 1, 56.730, -120.0, "w1", "SumPlus", "Σ+", "txt_word"),
    (1, 2, 75.438, -120.0, "w1", "Inv", "1/x", "txt_word"),
    (1, 3, 94.146, -120.0, "w1", "Sqrt", "√x", "txt_word"),
    (1, 4, 112.776, -120.0, "w1", "Log", "LOG", "txt_word"),
    (1, 5, 131.572, -120.0, "w1", "Ln", "LN", "txt_word"),
    (1, 6, 150.280, -120.0, "w1", "Xeq", "XEQ", "txt_word"),
    # row 2
    (2, 1, 56.730, -140.0, "w1", "Sto", "STO", "txt_word"),
    (2, 2, 75.438, -140.0, "w1", "Rcl", "RCL", "txt_word"),
    (2, 3, 94.234, -140.0, "w1", "RDown", "R↓", "txt_word"),
    (2, 4, 112.864, -140.0, "w1", "Sin", "SIN", "txt_word"),
    (2, 5, 131.660, -140.0, "w1", "Cos", "COS", "txt_word"),
    (2, 6, 150.280, -140.0, "w1", "Tan", "TAN", "txt_word"),
    # row 3
    (3, 1, 65.698, -160.0, "w2", "Enter", "ENTER", "txt_word"),
    (3, 2, 94.146, -160.0, "w1", "XY", "x≷y", "txt_word"),
    (3, 3, 113.030, -160.0, "w1", "Chs", "+/−", "txt_word"),
    (3, 4, 131.826, -160.0, "w1", "E", "E", "txt_word"),
    (3, 5, 150.368, -160.0, "w1", "Bksp", "⬅", "txt_sym"),
    # row 4
    (4, 1, 58.332, -182.626, "w125", "Up", "▲", "txt_sym"),
    (4, 2, 80.938, -182.626, "w125", "7", "7", "txt_big"),
    (4, 3, 103.544, -182.626, "w125", "8", "8", "txt_big"),
    (4, 4, 126.062, -182.626, "w125", "9", "9", "txt_big"),
    (4, 5, 148.668, -182.626, "w125", "Div", "÷", "txt_big"),
    # row 5
    (5, 1, 58.332, -202.626, "w125", "Down", "▼", "txt_sym"),
    (5, 2, 80.938, -202.626, "w125", "4", "4", "txt_big"),
    (5, 3, 103.544, -202.626, "w125", "5", "5", "txt_big"),
    (5, 4, 126.150, -202.626, "w125", "6", "6", "txt_big"),
    (5, 5, 148.668, -202.626, "w125", "Mul", "×", "txt_big"),
    # row 6
    (6, 1, 58.410, -222.626, "w125", "Shift", None, None),
    (6, 2, 80.938, -222.626, "w125", "1", "1", "txt_big"),
    (6, 3, 103.544, -222.626, "w125", "2", "2", "txt_big"),
    (6, 4, 126.150, -222.626, "w125", "3", "3", "txt_big"),
    (6, 5, 148.588, -222.626, "w125", "Minus", "−", "txt_big"),
    # row 7
    (7, 1, 58.410, -242.626, "w125", "Exit", "EXIT", "txt_word"),
    (7, 2, 80.938, -242.626, "w125", "0", "0", "txt_big"),
    (7, 3, 103.544, -242.626, "w125", "Dot", ".", "txt_big"),
    (7, 4, 126.150, -242.626, "w125", "RS", "R/S", "txt_word"),
    (7, 5, 148.668, -242.626, "w125", "Plus", "+", "txt_big"),
]
W = {"w1": 15.0, "w125": 18.75, "w2": 33.7}
D = 15.0
FONT = "DejaVu Sans Condensed"

PARAMS = [
    ("cap_z", "9.72 mm", "keycap underside = Choc V1 stem top"),
    ("cap_h", "2 mm", "plate thickness"),
    ("cap_d", "15 mm", "keycap depth (y)"),
    ("cap_r", "3 mm", "corner radius = case cap-hole r 3.5 - 0.5 gap"),
    ("w1", "15 mm", "1u width"),
    ("w125", "18.75 mm", "1.25u width"),
    ("w2", "33.7 mm", "2u width (ENTER)"),
    ("leg_w", "1.05 mm", "leg size x (tested STEP)"),
    ("leg_d", "2.85 mm", "leg size y (tested STEP)"),
    ("leg_pitch", "5.7 mm", "Choc stem leg spacing"),
    ("leg_len", "3 mm", "straight leg length below plate"),
    ("tip_len", "1 mm", "tapered tip length"),
    ("tip_taper", "16.699 deg", "tip taper: 0.3 mm per side over 1 mm"),
    ("legend_depth", "0.4 mm", "legend inlay depth (2nd colour)"),
    ("txt_big", "5 mm", "cap height of digits / operators"),
    ("txt_word", "3.2 mm", "cap height of words"),
    ("txt_sym", "4.5 mm", "height of arrow symbols"),
    ("shift_w", "10 mm", "shift patch width"),
    ("shift_h", "5.5 mm", "shift patch height"),
    ("shift_r", "1.2 mm", "shift patch corner radius"),
]


def name(k):
    r, c, *_rest = k
    return f"K{r}{c}_{k[5]}"


def cmd(c, **p):
    return {"command": c, "params": p}


def stage1():
    """Parameters, cap plates, corner fillet."""
    s = []
    for n, e, cm in PARAMS:
        s.append(cmd("parameters.add", name=n, expression=e, comment=cm))
    edges = []
    for k in KEYS:
        _, _, cx, cy, wp = k[:5]
        s.append(cmd("solid.box", length=wp, width="cap_d", height="cap_h",
                     center=[cx, cy, "cap_z + cap_h/2"], operation="new_body",
                     body_name=name(k), name=f"Plate_{name(k)}"))
        hw = W[wp] / 2
        for sx in (-1, 1):
            for sy in (-1, 1):
                edges.append([round(cx + sx * hw, 4), round(cy + sy * D / 2, 4), 10.72])
    s.append(cmd("solid.fillet", edges=edges, radius="cap_r", name="CapCorners"))
    return s


def stage2():
    """Legs + tapered tips from one sketch (2 rectangles per key)."""
    s = [cmd("sketch.create", plane="XY", offset="cap_z", name="LegSketch")]
    i = 0
    for k in KEYS:
        cx, cy = k[2], k[3]
        for sgn, op in ((-1, "-"), (1, "+")):
            i += 1
            lx = cx + sgn * 2.85
            s.append(cmd("sketch.draw.dimensioned", command="sketch.rectangle.center",
                         params={"center": [lx, cy], "corner": [lx + 0.525, cy + 1.425]},
                         dimensions={"width": "leg_w", "height": "leg_d"}))
            s.append(cmd("sketch.dimension", entities=["origin", f"p{5*i}"], type="horizontal",
                         value=f"{cx} mm {op} leg_pitch/2"))
            s.append(cmd("sketch.dimension", entities=["origin", f"p{5*i}"], type="vertical",
                         value=f"{-cy} mm"))
    s.append(cmd("sketch.solve"))
    s.append(cmd("sketch.finish"))
    caps = [name(k) for k in KEYS]
    s.append(cmd("solid.extrude", sketch="LegSketch", distance="leg_len", direction="negative",
                 operation="join", targets=caps, name="Legs"))
    s.append(cmd("solid.extrude", sketch="LegSketch", distance="tip_len", direction="negative",
                 start_offset="-leg_len", taper="-tip_taper", operation="join", targets=caps,
                 name="LegTips"))
    return s


def stage3():
    """Legends: one text sketch + shift patch sketch, cut into caps, fill as legend bodies."""
    s = [cmd("sketch.create", plane="XY", offset="cap_z + cap_h", name="LegendSketch")]
    links = []
    for k in KEYS:
        if k[6] is None:
            continue
        s.append(cmd("sketch.text", text=k[6], at=[k[2], k[3]], height=k[7], font=FONT,
                     bold=True, align="center", vertical_align="middle"))
        links.append((k, f"j{len(links)+1}"))
    s.append(cmd("sketch.finish"))
    shift = next(k for k in KEYS if k[6] is None)
    cx, cy = shift[2], shift[3]
    s += [
        cmd("sketch.create", plane="XY", offset="cap_z + cap_h", name="ShiftSketch"),
        cmd("sketch.draw.dimensioned", command="sketch.rectangle.center",
            params={"center": [cx, cy], "corner": [cx + 5, cy + 2.75]},
            dimensions={"width": "shift_w", "height": "shift_h"}),
        cmd("sketch.dimension", entities=["origin", "p5"], type="horizontal", value=f"{cx} mm"),
        cmd("sketch.dimension", entities=["origin", "p5"], type="vertical", value=f"{-cy} mm"),
        cmd("sketch.fillet", a="l1", b="l2", radius="shift_r"),
        cmd("sketch.fillet", a="l2", b="l3", radius="shift_r"),
        cmd("sketch.fillet", a="l3", b="l4", radius="shift_r"),
        cmd("sketch.fillet", a="l4", b="l1", radius="shift_r"),
        cmd("sketch.solve"),
        cmd("sketch.finish"),
    ]
    caps = [name(k) for k in KEYS if k[6] is not None]
    s.append(cmd("solid.extrude", sketch="LegendSketch", distance="legend_depth",
                 direction="negative", operation="cut", targets=caps, name="LegendCut"))
    s.append(cmd("solid.extrude", sketch="ShiftSketch", distance="legend_depth",
                 direction="negative", operation="cut", targets=[name(shift)], name="ShiftCut"))
    for k, j in links:
        s.append(cmd("solid.extrude", sketch="LegendSketch",
                     profiles={"type": "text_regions", "links": [j]}, distance="legend_depth",
                     direction="negative", operation="new_body", body_name=f"{name(k)}_legend",
                     name=f"Fill_{name(k)}"))
    s.append(cmd("solid.extrude", sketch="ShiftSketch", distance="legend_depth",
                 direction="negative", operation="new_body", body_name=f"{name(shift)}_legend",
                 name=f"Fill_{name(shift)}"))
    return s


if __name__ == "__main__":
    for i, f in enumerate((stage1, stage2, stage3), 1):
        p = OUT / f"stage{i}.json"
        p.write_text(json.dumps({"commands": f()}, ensure_ascii=False, indent=0))
        print(p, len(f()))
