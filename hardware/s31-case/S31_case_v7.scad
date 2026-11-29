// S31 webcam remote case v0.7: ESP32-S31-DevKitC + USB-A socket cable (Adafruit 4449)
//
// Two bottoms, one lid (the `board` setting):
//   headers = no soldering: an S31 with header pins fitted (pointing down), and the
//             4449's four female jumper sockets pushed onto +5V, GND, DM and DP.
//             The board sits high enough for the sockets and their wires underneath.
//   solder  = slimmer: an S31 without headers, the jumper sockets cut off and the
//             four wires soldered to the same pads.
// Wires: red +5V, black GND, white D- -> DM, green D+ -> DP.
// The cable leaves the USB-C end beside the two USB-C ports and is clamped
// between a cradle in the bottom and a block in the lid.
// The lid is the same part for both bottoms (its posts are bored to clear pin tips).
//
// Board coordinates: origin at the S31's top-left corner (antenna end),
// x to the right, y DOWN toward the USB-C end; drawn as X = x, Y = -y,
// Z up with the floor top at Z = 0. Values marked EST are estimates.

/* [Printing process] */
// fdm = home printer (PLA/PETG/ASA); mjf = JLC3DP / MJF nylon PA12: lettering 0.8 mm deep
// with every stroke, gap and letter hole at least 0.5 mm; 2.0 mm lid; 1.5 mm wall above
// the USB-C openings and round the light pipe; 0.3 mm lid clearance
process = "fdm"; // [fdm, mjf]

/* [Board version] */
// headers = S31 with header pins + jumper-socket cable (no soldering); solder = no headers, wires soldered (slimmer)
board = "headers"; // [headers, solder]
// headers: plastic spacer of the header strip, under the board (EST)
header_spacer = 2.5;
// headers: length of a female jumper housing (EST, measure the 4449's)
socket_len = 14.0;
// headers: room under the sockets for the wires to bend
wire_room = 3.0;
// headers: board support posts under the board [x, y], clear of the header rows (EST, check the underside)
header_supports = [[17.76, 3.0], [9.0, 45.0], [26.5, 45.0], [17.76, 66.0]];

/* [What to show] */
// bottom / lid in their assembled positions, the assembled view with ghosted parts, or both parts laid out for printing
part = "assembly"; // [assembly, closed, bottom, lid, print]
// show the board and cable in the assembly view
show_reference = true;

/* [Lid lettering] */
// deboss = sunk into the lid (prints cleanly with the lid top-face down);
// emboss = raised (needs the lid printed top-face up, with supports under the posts)
text_mode = "deboss"; // [deboss, emboss, none]
text_depth = 0.6;
title_line1 = "ESP32-S31";
title_line2 = "DevKitC";
title_size = 5.0;
// optional label along the USB-A pigtail cable channel (empty = none)
cable_label = "";
label_size = 3.0;
font = "Liberation Sans:style=Bold";

/* [Pigtail cable] */
// outside diameter of the USB cable (EST, measure with calipers)
cable_d = 4.5;
// how much each clamp half squeezes the jacket
pinch = 0.3;
// cable centre height above the board's underside
cable_dz = 1.0;
// clamp start and end, measured from the antenna end
clamp_y0 = 66.0;
clamp_y1 = 75.0;

/* [USB-C ports (measure these)] */
// port centres measured from the board's left edge: [UART, USB] (EST)
usbc_x = [10.5, 23.9];
// metal shell width and height (USB-C standard: 8.94 x 3.26)
usbc_w = 8.94;
usbc_h = 3.26;
// how far the shells stick out past the board's end edge (EST)
usbc_overhang = 1.7;
// opening size: room for the cable plug's moulded grip, which sits about 2.3 mm into the wall
usbc_open_w = 12.4;
usbc_open_h = 6.8;
// wall left above each opening
usbc_top_wall = 1.0;

/* [S31 board] */
pcb_w = 35.52;
pcb_l = 78.74;
pcb_t = 1.6;
// RESET and BOOT button centres [x, y] (EST)
buttons = [[10.5, 62.0], [23.9, 62.0]];
// button height above the board (EST)
button_h = 2.0;
// RGB LED centre [x, y] (EST)
led = [25.9, 35.0];
// module (WROOM-3) height above the board
module_h = 3.3;
// solder version: board underside above the floor
z_board_solder = 2.0;

/* [Case] */
clr = 0.4;
wall = 2.0;
floor_t = 1.6;
lid_t = 1.6;
// headroom over the tallest part (for the wires)
headroom = 1.6;
// outside corner radius (seen from above)
corner_r = 5.0;
// 45-degree chamfer on the top edge of the lid and the bottom edge of the case
edge_chamfer = 0.8;
// panel outline groove on the lid: inset from the edge, width, depth (0 = off)
panel_inset = 3.0;
panel_groove_w = 0.8;
panel_groove_d = 0.5;

/* [Hidden] */
$fn = 48;
mjf = process == "mjf";
td = mjf ? max(text_depth, 0.8) : text_depth;          // JLC3DP MJF: engraved >= 0.8 deep
tthick = mjf ? 0.03 : 0;                                // slightly fatter strokes (>= 0.5 wide)
lsz = label_size;
tsz = mjf ? min(title_size, 4.2) : title_size;
tsp = mjf ? 1.25 : 1;                                     // title letter spacing
lsp = mjf ? 1.15 : 1;                                    // label letter spacing
btn_nudge = mjf ? 1.5 : 0;                               // move RESET left, BOOT right
pgd = mjf ? max(panel_groove_d, 0.8) : panel_groove_d;
pgi = mjf ? min(panel_inset, 2.5) : panel_inset;           // groove inset (room for the labels)
lt = mjf ? max(lid_t, 2.0) : lid_t;                     // lid stays >= 1.2 under the lettering
lip_c = mjf ? 0.3 : 0.25;                               // lid lip clearance per side
utw = mjf ? max(usbc_top_wall, 1.5) : usbc_top_wall;    // wall above the USB-C openings
led_od = mjf ? 6.0 : 5.0;                               // light pipe wall 1.5 / 1.0
hdr = board == "headers";
z_board = hdr ? header_spacer + socket_len + wire_room : z_board_solder;
cable_z = z_board + cable_dz;
z_top = z_board + pcb_t;
// pin tips above the board top (headers soldered from below); bored into the lid posts
pin_tip = 3.0;
posts = [[1.62, 1.5], [35.52 - 1.62, 1.5], [1.62, 1.5 + 2.54 * 15], [35.52 - 1.62, 1.5 + 2.54 * 15], [1.62, 1.5 + 2.54 * 30], [35.52 - 1.62, 1.5 + 2.54 * 26]];
post_od = 2.6;
pin_lx = 1.62;
pin_rx = pcb_w - 1.62;
function pin_y(i) = 1.5 + 2.54 * i;
usbc_zc = z_top + usbc_h / 2;
button_top = z_top + button_h;
led_top = z_top + 0.9;
module_top = z_top + module_h;
cable_x = pcb_w + clr + 0.15 + cable_d / 2;
y_end = pcb_l + usbc_overhang + 0.3;       // inner face of the end wall
x0 = -clr;
x1 = cable_x + cable_d / 2 + 0.4;
h_in = max(max(module_top, usbc_zc + usbc_h / 2, cable_z + cable_d / 2) + headroom, usbc_zc + usbc_open_h / 2 + utw);
cw = cable_d / 2 + 1.6;                    // clamp half-width

// ---------------- helpers (board coordinates) ----------------
module rect2(xa, ya, xb, yb) { translate([xa, -yb]) square([xb - xa, yb - ya]); }
module bx(xa, ya, xb, yb, za, zb) { translate([xa, -yb, za]) cube([xb - xa, yb - ya, zb - za]); }
module cylz(x, y, d, za, zb) { translate([x, -y, za]) cylinder(h = zb - za, d = d); }
module cyly(x, z, d, ya, yb) { translate([x, -ya, z]) rotate([90, 0, 0]) cylinder(h = yb - ya, d = d); }
// rounded-end opening through the end wall, centred at (x, z)
module stadium_y(x, z, w, h, ya, yb) { hull() { cyly(x - (w - h) / 2, z, h, ya, yb); cyly(x + (w - h) / 2, z, h, ya, yb); } }
module inner2() { rect2(x0, -clr, x1, y_end); }
// rounded outside outline: wall thickness at the sides, corner_r at the corners
module outer2() { offset(r = corner_r) offset(delta = wall - corner_r) inner2(); }
// solid of the outer outline from za to zb, chamfered at the bottom and/or top
module outer_solid(za, zb, cb = 0, ct = 0) {
  hull() {
    translate([0, 0, za]) linear_extrude(0.01) offset(delta = -cb) outer2();
    translate([0, 0, za + cb]) linear_extrude(zb - za - cb - ct) outer2();
    translate([0, 0, zb - 0.01]) linear_extrude(0.01) offset(delta = -ct) outer2();
  }
}

// ---------------- bottom ----------------
module bottom() {
  difference() {
    union() {
      difference() {
        outer_solid(-floor_t, h_in, cb = edge_chamfer);
        linear_extrude(h_in + 1) inner2();
      }
      // board support: corner pads (solder version) or posts between the header rows (headers)
      if (hdr) {
        for (p = header_supports) cylz(p[0], p[1], 4.0, 0, z_board);
      } else intersection() {
        union() for (p = [[0, 0], [pcb_w, 0], [0, pcb_l / 2], [pcb_w, pcb_l / 2], [0, pcb_l - 2.5], [pcb_w, pcb_l - 2.5]])
          bx(p[0] - 2.5, p[1] - 2.5, p[0] + 2.5, p[1] + 2.5, 0, z_board);
        linear_extrude(z_board) rect2(x0, -clr, pcb_w + clr, y_end);
      }
      // cable cradle (lower clamp half)
      difference() {
        bx(cable_x - cw, clamp_y0, min(cable_x + cw, x1), clamp_y1, 0, cable_z);
        cyly(cable_x, cable_z, cable_d - 2 * pinch, clamp_y0 - 1, clamp_y1 + 1);
        bx(cable_x - cw - 1, clamp_y0 - 1, pcb_w + clr, clamp_y1 + 1, -1, cable_z + 1);
      }
    }
    // one fitted, rounded opening per USB-C port
    for (x = usbc_x) stadium_y(x, usbc_zc, usbc_open_w, usbc_open_h, y_end - 1, y_end + wall + 1);
    // cable notch: round bottom, open to the top
    cyly(cable_x, cable_z, cable_d + 0.2, y_end - 1, y_end + wall + 1);
    bx(cable_x - (cable_d + 0.2) / 2, y_end - 1, cable_x + (cable_d + 0.2) / 2, y_end + wall + 1, cable_z, h_in + 1);
  }
}

// ---------------- lid lettering (2D, board coordinates) ----------------
module lettering() { offset(r = tthick) lettering_raw(); }
module lettering_raw() {
  cx = (x0 + x1) / 2;
  translate([cx, -11]) text(title_line1, size = tsz, font = font, spacing = tsp, halign = "center", valign = "center");
  translate([cx, -19]) text(title_line2, size = tsz, font = font, spacing = tsp, halign = "center", valign = "center");
  translate([buttons[0][0] - btn_nudge, -(buttons[0][1] + 5.6)]) text("RESET", size = lsz, font = font, spacing = lsp, halign = "center", valign = "center");
  translate([buttons[1][0] + btn_nudge, -(buttons[1][1] + 5.6)]) text("BOOT", size = lsz, font = font, spacing = lsp, halign = "center", valign = "center");
  translate([usbc_x[0], -(pcb_l - 3.0)]) text("UART", size = lsz, font = font, spacing = lsp, halign = "center", valign = "center");
  translate([usbc_x[1], -(pcb_l - 3.0)]) text("USB", size = lsz, font = font, spacing = lsp, halign = "center", valign = "center");
  // along the cable channel, reading toward the cable exit
  if (cable_label != "") translate([cable_x, -(pcb_l - 9.0)]) rotate(-90) text(cable_label, size = lsz, font = font, spacing = lsp, halign = "center", valign = "center");
}

// ---------------- lid ----------------
module panel_groove() {
  if (pgd > 0)
    translate([0, 0, h_in + lt - pgd]) linear_extrude(pgd + 1) difference() {
      offset(delta = -pgi) outer2();
      offset(delta = -(pgi + panel_groove_w)) outer2();
    }
}
module lid() {
  difference() { lid_lettered(); panel_groove(); }
}
module lid_lettered() {
  if (text_mode == "deboss")
    difference() { lid_body(); translate([0, 0, h_in + lt - td]) linear_extrude(td + 1) lettering(); }
  else if (text_mode == "emboss")
    union() { lid_body(); translate([0, 0, h_in + lt - 0.01]) linear_extrude(td + 0.01) lettering(); }
  else lid_body();
}
module lid_body() {
  tw = 6.0; tl = 10.0; slot = 0.8;           // button tongues
  difference() {
    union() {
      outer_solid(h_in, h_in + lt, ct = edge_chamfer);
      // locating lip (left out at the USB end and over the module)
      translate([0, 0, h_in - 2.0]) linear_extrude(2.0) difference() {
        offset(delta = -lip_c) inner2();
        offset(delta = -(lip_c + 1.2)) inner2();
        rect2(usbc_x[0] - 7, y_end - 4, x1 + 4, y_end + 5);
        rect2(5.0, -5, 30.0, 3.0);
      }
      // notch filler: closes the cable notch above the cable
      difference() {
        bx(cable_x - (cable_d + 0.2) / 2 + 0.15, y_end + 0.15, cable_x + (cable_d + 0.2) / 2 - 0.15, y_end + wall, cable_z, h_in + 0.01);
        cyly(cable_x, cable_z, cable_d, y_end - 1, y_end + wall + 1);
      }
      // upper clamp half
      difference() {
        bx(cable_x - cw + 0.3, clamp_y0, min(cable_x + cw, x1) - 0.3, clamp_y1, cable_z, h_in + 0.01);
        cyly(cable_x, cable_z, cable_d - 2 * pinch, clamp_y0 - 1, clamp_y1 + 1);
        bx(cable_x - cw - 1, clamp_y0 - 1, pcb_w + clr, clamp_y1 + 1, cable_z - 1, h_in + 1);
      }
      // posts holding the S31 down (on free header pin rings; bored below for pin tips)
      for (p = posts) cylz(p[0], p[1], post_od, z_top + 0.1, h_in + 0.01);
      // button plungers
      for (b = buttons) cylz(b[0], b[1], 2.6, button_top + 0.4, h_in + 0.5);
      // LED light pipe
      cylz(led[0], led[1], led_od, led_top + 0.6, h_in + 0.01);
    }
    // flexible tongues: U-shaped slot, thinned to 1.0 mm
    for (b = buttons) {
      ty0 = b[1] - tl + 1.5; ty1 = b[1] + 1.5;
      difference() {
        bx(b[0] - tw / 2 - slot, ty0, b[0] + tw / 2 + slot, ty1 + slot, h_in - 1, h_in + lt + 1);
        bx(b[0] - tw / 2, ty0 - 1, b[0] + tw / 2, ty1, h_in - 1, h_in + lt + 1);
      }
      bx(b[0] - tw / 2, ty0 + 2.5, b[0] + tw / 2, ty1, h_in + 1.0, h_in + lt + 1);
    }
    cylz(led[0], led[1], 3.0, led_top, h_in + lt + 1);
    // bore in each post for a header pin's tip above the board
    for (p = posts) cylz(p[0], p[1], 1.3, z_top - 1, z_top + pin_tip + 0.5);
  }
  // the plungers hang from the thinned tongues
  for (b = buttons) cylz(b[0], b[1], 2.6, button_top + 0.4, h_in + 0.5);
}

// ---------------- reference parts ----------------
module reference() {
  color("#1d3f8a") bx(0, 0, pcb_w, pcb_l, z_board, z_top);
  if (hdr) {
    color("#222") for (x = [pin_lx, pin_rx]) bx(x - 1.27, pin_y(0) - 1.27, x + 1.27, pin_y(30) + 1.27, z_board - header_spacer, z_board);
    color("#d4af37") for (x = [pin_lx, pin_rx], i = [0:30]) bx(x - 0.32, pin_y(i) - 0.32, x + 0.32, pin_y(i) + 0.32, z_board - header_spacer - 6.0, z_top + pin_tip);
    color("#444") for (q = [[pin_lx, 28], [pin_lx, 29], [pin_rx, 29], [pin_rx, 30]])
      bx(q[0] - 1.25, pin_y(q[1]) - 1.25, q[0] + 1.25, pin_y(q[1]) + 1.25, z_board - header_spacer - socket_len, z_board - header_spacer);
  }
  color("#9a9a95") bx(6.25, 0, 28.7, 25.0, z_top, module_top);
  color("#c8c8c8") for (x = usbc_x) bx(x - usbc_w / 2, pcb_l - 7.0, x + usbc_w / 2, pcb_l + usbc_overhang, z_top, z_top + usbc_h);
  color("#f2f2f2") for (b = buttons) bx(b[0] - 2.5, b[1] - 1.75, b[0] + 2.5, b[1] + 1.75, z_top, button_top);
  color("#2a2a2a") cyly(cable_x, cable_z, cable_d - 2 * pinch, 60, y_end + wall + 25);
}

// ---------------- output ----------------
if (part == "bottom") bottom();
else if (part == "closed") { color("#d9d6cc") bottom(); color("#d9d6cc") lid(); if (show_reference) reference(); }
else if (part == "lid") lid();
else if (part == "print") {
  translate([0, 0, floor_t]) bottom();
  translate([x1 + 2 * wall + 8 - x0 + wall, 0, h_in + lt]) rotate([180, 0, 0]) translate([0, 0, 0]) lid();
} else {
  color("#d9d6cc") bottom();
  %lid();
  if (show_reference) reference();
}
