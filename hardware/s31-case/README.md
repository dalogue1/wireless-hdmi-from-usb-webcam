# S31 webcam remote case v0.7: two bottoms, one lid

One design, `S31_case_v7.scad`, with two Customizer settings:

| `board` | For | Outside height (FDM) |
|---|---|---|
| `headers` | **No soldering.** An S31 with header pins fitted (pointing down) and the Adafruit 4449 USB-A cable's four jumper sockets pushed onto +5V, GND, DM and DP. The board stands on four posts, high enough for the sockets and their wires underneath. | about 30 mm |
| `solder` | **Slimmer.** An S31 without headers, or with the plastic strips pulled off and the pins clipped to 1.5 mm or less; the 4449's jumper sockets cut off and its four wires soldered to the same pads (or a cut USB-A extension cable). The board sits on four 2 mm posts between the pin rows (v0.7.1; before that, pads under the board's edges). | about 13 mm |

Both bottoms take the **same lid**. New in v0.7: the lid's six hold-down posts are bored (1.3 mm) so they fit over header pin tips; on a board without headers they press on the pin rings as before.

`process` picks `fdm` (home printer) or `mjf` (JLC3DP nylon PA12):

| `process` | Lid lettering | Lid | Wall above USB-C openings | Light pipe wall | Lid clearance |
|---|---|---|---|---|---|
| `fdm` (default) | 0.6 mm deep | 1.6 mm | 1.0 mm | 1.0 mm | 0.25 mm |
| `mjf` | 0.8 mm deep; every stroke, gap and letter hole ≥ 0.5 mm | 2.0 mm | 1.5 mm | 1.5 mm | 0.3 mm |

`lid_top_mjf.png` shows the MJF lid.

## Folders

- `home_print_FDM/`: `S31_case_v7_bottom_headers.stl`, `S31_case_v7_bottom_solder.stl`, `S31_case_v7_lid.stl`, and a 3MF per version with its bottom and the lid laid out (lid top-face down).
- `JLC3DP_MJF_PA12/`: the same three parts with `_MJF`, ready to upload. Order one bottom (the version you need) and one lid.

## Headers version: what to check

These are estimates until checked on a real board and cable:

| Setting | What it is | Default |
|---|---|---|
| `header_spacer` | Black plastic strip of the header, under the board | 2.5 |
| `socket_len` | Length of one 4449 jumper housing | 14.0 |
| `wire_room` | Room under the sockets for the wires to bend | 3.0 |
| `header_supports` | Support posts under the board [x, y], between the header rows; must miss any parts on the board's underside | 4 posts |
| `pin_tip` (hidden) | How far the pins stick up above the board | 3.0 |

## Ordering from JLC3DP

1. **Measure the S31 first.** The USB-C, button and LED positions are still estimates; see the measuring table below. Enter your numbers in the Customizer, set `process` to `mjf`, then render (F6) and export each part with `part` set to `bottom` and then `lid` (and `board` set to your version). The STLs here use the estimates.
2. Upload the bottom you need and the lid, in mm. Choose **MJF, nylon PA12**. Its natural colour is the standard dark grey; a dyed black is usually offered too.
3. Order one of each part.

### Checked against JLC3DP's MJF guidelines

- Walls 2.0 mm, floor 1.6 mm, lid 2.0 mm. They suggest roughly 1.5–2.0 mm for a part this size.
- Lettering and panel groove 0.8 mm deep. Strokes, gaps between letters and holes inside letters are all at least 0.5 mm, measured on the exported shapes. Their general table asks for 0.8 mm wide and their MJF page for 0.5 mm wide; 3 mm labels can't reach 0.8 mm on every feature, so 0.5 mm is the target.
- Lid-to-case clearance 0.3 mm. They list 0.2–0.4 mm for assembled parts.
- Gaps round the button tongues 0.8 mm. They ask for 0.6 mm for moving parts.
- Posts 2.6 mm (bored 1.3 mm at the tip, 0.65 mm wall) and plungers 2.6 mm diameter; the minimum column is 2.0 mm. The bored post tips may be flagged as thin. The light-pipe hole is 3.0 mm; the minimum hole is 1.5 mm.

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
