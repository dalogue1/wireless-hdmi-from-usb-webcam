# S31 webcam remote case v0.6: home printing or JLC3DP nylon

One design, `S31_case_v6.scad`, with a new Customizer setting, `process`:

| `process` | For | Lid lettering | Lid | Wall above USB-C openings | Light pipe wall | Lid clearance | Outside size |
|---|---|---|---|---|---|---|---|
| `fdm` (default) | home printer | 0.6 mm deep | 1.6 mm | 1.0 mm | 1.0 mm | 0.25 mm | 45 × 85 × 12.8 mm |
| `mjf` | JLC3DP MJF nylon PA12 | 0.8 mm deep; every stroke, gap and letter hole ≥ 0.5 mm | 2.0 mm | 1.5 mm | 1.5 mm | 0.3 mm | 45 × 85 × 13.7 mm |

The `fdm` result is identical to v0.5. In `mjf` the title is slightly smaller, the
letters are spaced a little wider, RESET and BOOT sit slightly further apart,
and the panel groove is 0.5 mm closer to the edge, to make room.
`lid_top_mjf.png` shows the MJF lid.

## Folders

- `JLC3DP_MJF_PA12/`: `S31_case_v6_bottom_MJF.stl` and `S31_case_v6_lid_MJF.stl`, ready to upload.
- `home_print_FDM/`: STLs and a 3MF with both parts laid out (lid top-face down).

## Ordering from JLC3DP

1. **Measure the S31 first.** The USB-C, button and LED positions are still estimates; see the measuring table below. Enter your numbers in the Customizer, set `process` to `mjf`, then render (F6) and export each part with `part` set to `bottom` and then `lid`. The STLs in this zip use the estimates.
2. Upload both STLs, in mm. Choose **MJF, nylon PA12**. Its natural colour is the standard dark grey; a dyed black is usually offered too.
3. Order one of each part.

### Checked against JLC3DP's MJF guidelines

- Walls 2.0 mm, floor 1.6 mm, lid 2.0 mm. They suggest roughly 1.5–2.0 mm for a part this size.
- Lettering and panel groove 0.8 mm deep. Strokes, gaps between letters and holes inside letters are all at least 0.5 mm, measured on the exported shapes. Their general table asks for 0.8 mm wide and their MJF page for 0.5 mm wide; 3 mm labels can't reach 0.8 mm on every feature, so 0.5 mm is the target.
- Lid-to-case clearance 0.3 mm. They list 0.2–0.4 mm for assembled parts.
- Gaps round the button tongues 0.8 mm. They ask for 0.6 mm for moving parts.
- Posts 2.2 mm and plungers 2.6 mm diameter; the minimum column is 2.0 mm. The light-pipe hole is 3.0 mm; the minimum hole is 1.5 mm.

Thin by design, and may be flagged in their review:
- **Button tongues, 1.0 mm thick.** They're meant to flex, and nylon is good at that.
- **The rib between the two USB-C openings, 1.0 mm wide.** If your USB-C cables have slim plug grips, reduce `usbc_open_w` to about 11.9 mm to widen it to 1.5 mm.

## What to measure on the S31

| Setting | What to measure | Default |
|---|---|---|
| `usbc_x` | Each USB-C socket's centre, from the board's left edge (antenna end at the top) | 10.5, 23.9 |
| `usbc_w`, `usbc_h` | Socket shell width and height | 8.94 × 3.26 |
| `usbc_overhang` | How far the shells stick out past the board's end edge | 1.7 |
| `pcb_t` | Board thickness | 1.6 |
| `buttons` | RESET and BOOT centres [x, y] | (10.5, 62), (23.9, 62) |
| `button_h` | Button height above the board | 2.0 |
| `led` | RGB LED centre [x, y] | (25.9, 35) |
| `usbc_open_w`, `usbc_open_h` | Your USB-C cables' plug grips, plus about 0.4 mm | 12.4 × 6.8 |
| `cable_d` | USB-A pigtail cable diameter | 4.5 |

Positions are in mm from the board's top-left corner, antenna end at the top.
