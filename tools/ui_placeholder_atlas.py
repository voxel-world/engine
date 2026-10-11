import struct
import sys
import zlib

SIZE = 64


def blank():
    return [[(0, 0, 0, 0) for _ in range(SIZE)] for _ in range(SIZE)]


def box(pixels, x0, y0, x1, y1, fill, edge):
    for y in range(y0, y1):
        for x in range(x0, x1):
            on_edge = x in (x0, x1 - 1) or y in (y0, y1 - 1)
            pixels[y][x] = edge if on_edge else fill


def png(pixels):
    raw = b"".join(b"\x00" + b"".join(bytes(p) for p in row) for row in pixels)

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    head = struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", head) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def main():
    pixels = blank()
    box(pixels, 0, 0, 24, 24, (38, 34, 46, 230), (214, 198, 160, 255))
    box(pixels, 1, 1, 23, 23, (38, 34, 46, 230), (20, 18, 26, 255))
    box(pixels, 24, 0, 48, 8, (24, 22, 30, 255), (214, 198, 160, 255))
    box(pixels, 24, 8, 32, 16, (196, 48, 48, 255), (232, 96, 88, 255))
    box(pixels, 32, 8, 40, 16, (64, 132, 220, 255), (132, 188, 244, 255))
    box(pixels, 40, 8, 48, 16, (232, 176, 56, 255), (248, 220, 132, 255))
    box(pixels, 24, 16, 40, 32, (52, 48, 62, 255), (214, 198, 160, 255))
    for at in range(7):
        pixels[40 + at][7] = (255, 255, 255, 255)
        pixels[43][4 + at] = (255, 255, 255, 255)
    pixels[43][7] = (0, 0, 0, 0)
    with open(sys.argv[1], "wb") as out:
        out.write(png(pixels))


main()
