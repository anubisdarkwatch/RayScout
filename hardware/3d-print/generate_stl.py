"""Generate a ready-to-slice binary STL for the RayScout Orbic RC400L + XIAO ESP32-S3 Piggyback Mount.

Zero external dependencies (pure Python stdlib). Builds a manifold box-composed mesh
matching hardware/3d-print/orbic-xiao-mount.scad.
"""
import struct
from pathlib import Path

TRIS = []

def add_box(x0, y0, z0, x1, y1, z1):
    # 8 vertices of axis-aligned box
    v = [
        (x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0),
        (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1),
    ]
    faces = [
        ((0, 0, -1), (0, 3, 2, 1)),  # bottom
        ((0, 0,  1), (4, 5, 6, 7)),  # top
        ((0, -1, 0), (0, 1, 5, 4)),  # front
        ((0,  1, 0), (2, 3, 7, 6)),  # back
        ((-1, 0, 0), (0, 4, 7, 3)),  # left
        (( 1, 0, 0), (1, 2, 6, 5)),  # right
    ]
    for n, (a, b, c, d) in faces:
        TRIS.append((n, v[a], v[b], v[c]))
        TRIS.append((n, v[a], v[c], v[d]))

def build_mount():
    orbic_w = 66.6
    orbic_t = 17.8
    L = 58.0
    w = 2.6
    lip = 2.8

    # Flip Z so base plate sits flat at z=0..w (ready to slice without rotation)
    # 1. Main bridge plate
    add_box(0, 0, 0, orbic_w + 2*w, L, w)

    # 2. Orbic snap-fit cradle walls (extending upward +Z on side A -> print upright or flip for clips)
    # Place cradle walls + retention lips downward from plate, then shift all Z so min Z = 0
    z_shift = orbic_t + w
    TRIS.clear()

    def box(x0, y0, z0, x1, y1, z1):
        add_box(x0, y0, z0 + z_shift, x1, y1, z1 + z_shift)

    # Base bridge plate
    box(0, 0, 0, orbic_w + 2*w, L, w)

    # Left Orbic cradle arm + lip
    box(0, 0, -orbic_t, w, L, 0)
    box(0, 0, -orbic_t - w, w + lip, L, -orbic_t)

    # Right Orbic cradle arm + lip
    rx = orbic_w + w
    box(rx, 0, -orbic_t, rx + w, L, 0)
    box(rx - lip, 0, -orbic_t - w, rx + w, L, -orbic_t)

    # XIAO ESP32-S3 / Wio-SX1262 bay walls (with USB-C front notch & SMA rear notch)
    bx, by, bw, bl, bh = w + 4.0, (L - 24.0) / 2.0, 22.0, 24.0, 11.0
    # Left & right walls
    box(bx - w, by - w, w, bx, by + bl + w, w + bh)
    box(bx + bw, by - w, w, bx + bw + w, by + bl + w, w + bh)
    # Front wall split for 11mm USB-C port cutout
    box(bx, by - w, w, bx + 5.5, by, w + bh)
    box(bx + bw - 5.5, by - w, w, bx + bw, by, w + bh)
    # Rear wall split for 8mm LoRa SMA/IPEX antenna cable notch
    box(bx, by + bl, w, bx + 7.0, by + bl + w, w + bh)
    box(bx + bw - 7.0, by + bl, w, bx + bw, by + bl + w, w + bh)

    # Optional 0.96" I2C OLED pocket walls (with wire pass-through slot on XIAO side)
    ox, oy, ow, ol, oh = bx + bw + w + 4.0, (L - 28.0) / 2.0, 28.0, 28.0, 6.5
    box(ox - w, oy - w, w, ox, oy + 10.0, w + oh)
    box(ox - w, oy + ol - 10.0, w, ox, oy + ol + w, w + oh)
    box(ox + ow, oy - w, w, ox + ow + w, oy + ol + w, w + oh)
    box(ox, oy - w, w, ox + ow, oy, w + oh)
    box(ox, oy + ol, w, ox + ow, oy + ol + w, w + oh)

def write_binary_stl(path: Path):
    header = b"RayScout Orbic RC400L + XIAO ESP32-S3 / Wio-SX1262 Mount v0.5".ljust(80, b" ")
    with path.open("wb") as f:
        f.write(header[:80])
        f.write(struct.pack("<I", len(TRIS)))
        for n, a, b, c in TRIS:
            f.write(struct.pack("<12fH",
                n[0], n[1], n[2],
                a[0], a[1], a[2],
                b[0], b[1], b[2],
                c[0], c[1], c[2],
                0
            ))

if __name__ == "__main__":
    build_mount()
    out = Path(__file__).parent / "orbic-xiao-mount.stl"
    write_binary_stl(out)
    print(f"Wrote {out} ({len(TRIS)} triangles, {out.stat().st_size} bytes)")
