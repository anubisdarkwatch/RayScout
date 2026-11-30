// RayScout Piggyback Snap-Fit Mount — Orbic RC400L + Seeed XIAO ESP32-S3 / Wio-SX1262 + 0.96" OLED
// Print flat on the base plate with ZERO supports! Recommended: PETG or PLA+, 0.2mm layer, 3 walls, 20% infill.

// --- Parametric Dimensions (mm) ---
orbic_width       = 66.6;   // Orbic RC400L width + 0.6mm clearance
orbic_thick       = 17.8;   // Orbic RC400L thickness + 0.3mm clearance
cradle_length     = 58.0;   // Band length gripping center of Orbic (leaves screen, buttons & USB-C clear)
wall              = 2.6;    // Structural wall thickness
clip_lip          = 2.8;    // Top retention lip gripping Orbic bezel edges

xiao_w            = 22.0;   // XIAO ESP32-S3 / Wio-SX1262 width + tolerance
xiao_l            = 24.0;   // XIAO length + USB-C clearance
xiao_wall_h       = 11.0;   // Protective bay wall height

oled_w            = 28.0;   // Optional 0.96" SSD1306 I2C OLED pocket width
oled_l            = 28.0;   // Optional 0.96" SSD1306 I2C OLED pocket length
oled_wall_h       = 6.5;

$fn = 24;

module base_plate() {
    cube([orbic_width + wall*2, cradle_length, wall]);
}

// Left & right snap-fit cradle arms wrapping around the Orbic RC400L body (downward -Z)
module orbic_clips() {
    // Left arm
    translate([0, 0, -orbic_thick])
        cube([wall, cradle_length, orbic_thick]);
    translate([0, 0, -orbic_thick - wall])
        cube([wall + clip_lip, cradle_length, wall]);

    // Right arm
    translate([orbic_width + wall, 0, -orbic_thick])
        cube([wall, cradle_length, orbic_thick]);
    translate([orbic_width + wall - clip_lip, 0, -orbic_thick - wall])
        cube([wall + clip_lip, cradle_length, wall]);
}

// Upper piggyback bay for XIAO ESP32-S3 / Wio-SX1262 (with USB-C & SMA antenna notches)
module xiao_bay() {
    bx = wall + 4.0;
    by = (cradle_length - xiao_l) / 2;
    difference() {
        translate([bx - wall, by - wall, wall])
            cube([xiao_w + wall*2, xiao_l + wall*2, xiao_wall_h]);
        // Inner cavity
        translate([bx, by, wall])
            cube([xiao_w, xiao_l, xiao_wall_h + 1]);
        // USB-C cable cutout (bottom end)
        translate([bx + xiao_w/2 - 5.5, by - wall - 1, wall + 1.5])
            cube([11.0, wall + 2, xiao_wall_h]);
        // IPEX / SMA LoRa antenna cable notch (top end)
        translate([bx + xiao_w/2 - 4.0, by + xiao_l - 1, wall + 2.0])
            cube([8.0, wall + 2, xiao_wall_h]);
    }
}

// Adjacent 0.96" I2C OLED pocket + wire channel to XIAO GPIO5/6
module oled_bay() {
    ox = wall + 4.0 + xiao_w + wall + 4.0;
    oy = (cradle_length - oled_l) / 2;
    difference() {
        translate([ox - wall, oy - wall, wall])
            cube([oled_w + wall*2, oled_l + wall*2, oled_wall_h]);
        translate([ox, oy, wall])
            cube([oled_w, oled_l, oled_wall_h + 1]);
        // Wire pass-through slot between OLED and XIAO
        translate([ox - wall - 1, oy + oled_l/2 - 4.0, wall + 0.5])
            cube([wall + 2, 8.0, oled_wall_h]);
    }
}

union() {
    base_plate();
    orbic_clips();
    xiao_bay();
    oled_bay();
}
