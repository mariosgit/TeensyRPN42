
## Benchmark ?

Something to compare CPU speed ? (can be changed in the service menu .. hold shift+exit)
Here's the listing:

```
00 { 9-Byte Prgm }
01 LBL "FX"
02 MVAR "X"
03 RCL "X"
04 SIN
05 END
```

The line 00 byte count is approximate; the calculator shows the real value.

**Entering it**
1. **SHIFT R/S** (PRGM) turns program mode on. Then **SHIFT XEQ** (GTO), **.** and **.** start a new program at the end.
2. **SHIFT 3** (PGM.FCN) → **LBL**, then **ALPHA**, type `FX`, **ENTER**.
3. **SHIFT 3** → **MVAR**, then **ALPHA**, type `X`, **ENTER**.
4. **RCL**, then **ALPHA**, type `X`, **ENTER**.
5. **SIN**.
6. **SHIFT R/S** to leave program mode.

**Running the integral**
1. **SHIFT +/-** (MODES) → **RAD**. This matters for SIN.
2. **SHIFT 8** (∫f(x)) → pick **FX**, then pick **X**.
3. `0` **LLIM**, then **SHIFT R↓** (π) **ULIM**.
4. `1E-6` **ACC**. This is the relative precision, not a step size; a larger value like `1E-3` is much faster.
5. Press **∫**. The result is `2`.

For 0 to 2π, set **ULIM** to π `2` ×. The result is about `1E-16`, which is zero within rounding. It's slow because the true result is 0, so the relative precision you asked for can almost never be reached.

To save it on the PC, turn the calculator off (that saves the state) and run `python3 tools/rpn42_prog.py get sinfx.raw`.

## GFX ?

Yes, but only in the HP-42S way. There is no built-in plotter. Instead you get a 131×16 pixel display and commands to set pixels from a program:

- **PIXEL**: X = column (1–131), Y = row (1–16, counted from the top). A negative row draws a whole horizontal line; a negative column draws a whole vertical line.
- **CLLCD** clears the display. **AGRAPH** draws the alpha register as a pixel pattern.

This program plots your **FX** from 0 to 2π across the full width, scaled for −1…+1:

```
01 LBL "PLOT"
02 RAD
03 CLLCD
04 -8
05 ENTER
06 0
07 PIXEL        x axis: whole row 8
08 1.131        loop counter 1..131
09 STO 00
10 LBL 01
11 RCL 00
12 IP           column 1..131
13 1
14 -
15 130
16 ÷
17 2
18 ×
19 PI
20 ×            x = 0..2π
21 STO "X"
22 XEQ "FX"     f(x), the MVAR line in FX does nothing when run
23 -7.5
24 ×
25 8.5
26 +            row: +1 → top, −1 → bottom
27 RCL 00
28 IP           column
29 PIXEL
30 ISG 00
31 GTO 01
32 END
```

Run it with **XEQ "PLOT"**. The sine wave stays on screen until you press a key.

**Finding the commands:**
- **IP** is in **SHIFT 5** (CONVERT).
- **ISG** is in **SHIFT 3** (PGM.FCN).
- **CLLCD** is in **SHIFT ←** (CLEAR).
- **PIXEL** is easiest through **SHIFT +** (CATALOG) → **FCN**, which lists every command alphabetically.
- **PI** is **SHIFT R↓**.

To plot another function, change FX or point line 22 at another program. Change the `-7.5` / `8.5` scaling for other value ranges.

The Free42 core in this firmware only does the classic 131×16 picture, even though the OLED has 256×64 pixels. The core already contains bigger graphics modes from the SwissMicros DM42, but this build has them switched off. Turning one on to use the full OLED for plots would be a firmware project.