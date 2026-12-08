# Makes assets/ui/tri-left.png and tri-right.png: the arrows beside a choice's value (menu.rcss .arrow) and on
# Customize (customise.rcss), white (tinted by image-color as the text's), smooth-edged (8 x 8 samples a pixel).
# A triangle a little narrower than equilateral, its point at one side, its flat side at the other, placed so its
# weight sits in the middle (between its box's middle and its centroid). No game data.
#   python3 tools/ui/make_triangles.py assets/ui
import struct, sys, zlib

N, SS = 64, 8
def triangle(pointing_right):
    w, h = 0.50, 0.62                    # (of the square: its width, its flat side's height)
    shift = w / 12                       # (toward the flat side: half the way from the box's middle to the centroid)
    x0 = 0.5 - w / 2 - (shift if pointing_right else -shift)
    flat = x0 if pointing_right else x0 + w
    point = x0 + w if pointing_right else x0
    rows = b''
    for y in range(N):
        rows += b'\0'
        for x in range(N):
            n = 0
            for sy in range(SS):
                for sx in range(SS):
                    px = (x + (sx + 0.5) / SS) / N
                    py = (y + (sy + 0.5) / SS) / N
                    t = (px - flat) / (point - flat)          # (0 at the flat side, 1 at the point)
                    if 0 <= t <= 1 and abs(py - 0.5) <= h / 2 * (1 - t): n += 1
            rows += bytes((255, 255, 255, round(255 * n / (SS * SS))))
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xFFFFFFFF)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', N, N, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b'')
open(sys.argv[1] + '/tri-left.png', 'wb').write(triangle(False))
open(sys.argv[1] + '/tri-right.png', 'wb').write(triangle(True))
