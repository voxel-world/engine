import json
import os
import struct
import sys
import zlib

from PIL import Image

WIDTH = 128
HEIGHT = 128

CLEAR = (0, 0, 0, 0)
INK = (16, 14, 20, 255)
TRIM_LIGHT = (226, 208, 160, 255)
TRIM = (176, 150, 100, 255)
TRIM_DARK = (112, 90, 58, 255)
WELL = (26, 24, 32, 255)
WELL_SHADE = (18, 16, 22, 255)
IRON = (62, 58, 74, 255)
IRON_LIGHT = (96, 90, 112, 255)
IRON_DARK = (40, 36, 48, 255)

INKS = {
    ".": CLEAR,
    "o": INK,
    "W": (246, 248, 252, 255),
    "S": (196, 206, 222, 255),
    "s": (122, 134, 156, 255),
    "K": (120, 146, 150, 255),
    "k": (76, 98, 106, 255),
    "D": (132, 80, 72, 255),
    "d": (84, 48, 56, 255),
    "B": (150, 92, 62, 255),
    "b": (98, 52, 48, 255),
    "R": (214, 72, 58, 255),
    "r": (140, 36, 40, 255),
    "Y": (250, 224, 136, 255),
    "A": (234, 170, 56, 255),
    "a": (160, 104, 30, 255),
    "C": (140, 196, 248, 255),
    "c": (64, 128, 216, 255),
    "n": (36, 72, 140, 255),
    "F": (232, 228, 214, 255),
    "L": (147, 95, 76, 255),
    "M": (122, 72, 65, 255),
    "m": (99, 57, 58, 255),
    "N": (77, 43, 50, 255),
    "I": (72, 94, 99, 255),
    "i": (129, 151, 150, 255),
}

DODGE = [
    "...............",
    ".....KKKKK.....",
    ".....BBBBb.....",
    ".CCCCBBBBb.....",
    ".....BBBBb.....",
    "..CCCBBBBb.....",
    ".....BBBBBb....",
    "CCCCCBBBBBBBB..",
    ".....BBBBBBBBb.",
    ".....bbbbbbbbb.",
    "...............",
    "...............",
]

STUN = [
    ".............",
    ".....Y.......",
    "....YWY...Y..",
    ".....Y...YWY.",
    "..Y.......Y..",
    ".YWY..Y......",
    "..Y..YWY.....",
    "......Y......",
    ".............",
]

HEART = [
    "...........",
    "..RR...RR..",
    ".RWRR.RRRr.",
    ".RRRRRRRRr.",
    ".RRRRRRRRr.",
    "..RRRRRRr..",
    "...RRRRr...",
    "....RRr....",
    ".....r.....",
    "...........",
]

RAGE = [
    "...........",
    ".....A.....",
    "....AA.....",
    "....AYA....",
    "...AAYA.A..",
    "..AAYYAAA..",
    "..AYYWYAA..",
    ".AAYWWYYAA.",
    ".AAYWWWYAA.",
    ".AAYYWYYAa.",
    "..AAYYYAa..",
    "...aAAAa...",
    "....aaa....",
    "...........",
]

ENERGY = [
    ".........",
    ".....CCc.",
    "....CCc..",
    "....CCc..",
    "...CCc...",
    "...CCc...",
    "..CWCCCc.",
    "..CCCCCc.",
    ".....Cc..",
    "....Cc...",
    "....Cc...",
    "...Cc....",
    "...c.....",
    ".........",
]

QUIVER = [
    ".........",
    "....W....",
    "...SWs...",
    "..SSWss..",
    "....B....",
    "....B....",
    "....B....",
    "....B....",
    "....b....",
    "...RbR...",
    "..RRbRr..",
    "..R.b.r..",
    "....b....",
    ".........",
]

LOCK = [
    ".........",
    "...SSS...",
    "..S...S..",
    "..S...S..",
    ".AAAAAAA.",
    ".AYYYYYa.",
    ".AYYoYYa.",
    ".AYYoYYa.",
    ".AYYYYYa.",
    ".aaaaaaa.",
    ".........",
]

WEIGHT = [
    "...........",
    "...SSSSs...",
    "..S.....s..",
    "..S.....s..",
    "..sSSSSSs..",
    ".SSWSSSSSs.",
    ".SWSSSSSSs.",
    ".SSSSSSSSs.",
    ".sSSSSSSss.",
    "..sssssss..",
    "...........",
]

ARROW = [
    "......",
    "...YY.",
    "..YY..",
    ".YY...",
    "..YY..",
    "...YY.",
    "......",
]

ICON_SIDE = 16

SHIELD = [
    ".KKKKKK.",
    "KDDDDDDk",
    "KDDDDDDk",
    "KDDDDDdk",
    "KDDDDddk",
    "KdDDdddk",
    "Kddddddk",
    ".Kddddk.",
    ".Kddddk.",
    "..kddk..",
    "...kk...",
]


def padded(rows):
    blank = "." * (len(rows[0]) + 2)
    return [blank] + ["." + row + "." for row in rows] + [blank]

ICON_NAMES = [
    "icon_whirl", "icon_pommel", "icon_charge", "icon_volley", "icon_pin", "icon_backstep", "icon_fury",
    "icon_focus",
]


def plate(pixels, x0, y0, width, height, chamfer, rings, well):
    for y in range(height):
        for x in range(width):
            near_x = min(x, width - 1 - x)
            near_y = min(y, height - 1 - y)
            ring = min(near_x, near_y, near_x + near_y - chamfer)
            if ring < 0:
                continue
            lit = y < height / 2 if near_y <= near_x else x < width / 2
            if ring < len(rings):
                tone = rings[ring]
                pixels[y0 + y][x0 + x] = tone[0] if lit else tone[1]
            else:
                pixels[y0 + y][x0 + x] = well


def stamp(pixels, x0, y0, rows, edged):
    height = len(rows)
    width = len(rows[0])
    for y, row in enumerate(rows):
        assert len(row) == width, (row, width)
        for x, sign in enumerate(row):
            if sign != ".":
                pixels[y0 + y][x0 + x] = INKS[sign]
    if not edged:
        return
    for y in range(height):
        for x in range(width):
            if rows[y][x] != ".":
                continue
            beside = [(x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)]
            if any(0 <= bx < width and 0 <= by < height and rows[by][bx] != "." for bx, by in beside):
                pixels[y0 + y][x0 + x] = INK


def fill(pixels, x0, y0, light, body, dark, tip):
    tones = [light, light, body, body, body, body, body, dark, dark, dark]
    for y, tone in enumerate(tones):
        for x in range(4):
            pixels[y0 + y][x0 + x] = tip if x == 3 and 0 < y < 9 else tone
    pixels[y0][x0 + 3] = light
    pixels[y0 + 9][x0 + 3] = dark


def png(pixels):
    raw = b"".join(b"\x00" + b"".join(bytes(p) for p in row) for row in pixels)

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    head = struct.pack(">IIBBBBB", len(pixels[0]), len(pixels), 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", head) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def build(icon_folder):
    pixels = [[CLEAR for _ in range(WIDTH)] for _ in range(HEIGHT)]
    regions = {}

    def region(name, x, y, width, height, border=None):
        regions[name] = {"rect": [x, y, width, height]}
        if border is not None:
            regions[name]["border"] = border

    ink = (INK, INK)
    gold = (TRIM_LIGHT, TRIM_DARK)

    plate(pixels, 0, 0, 24, 24, 2, [ink, gold, ink], (38, 34, 46, 236))
    region("panel", 0, 0, 24, 24, [4, 4, 4, 4])

    plate(pixels, 24, 0, 24, 24, 2, [ink, gold, ink], WELL)
    for x in range(27, 45):
        pixels[3][x] = WELL_SHADE
    for y in range(3, 21):
        pixels[y][27] = WELL_SHADE
    region("slot", 24, 0, 24, 24, [4, 4, 4, 4])

    plate(pixels, 48, 0, 24, 14, 1, [ink, gold], WELL)
    for y in range(2, 12):
        pixels[y][50] = TRIM
        pixels[y][69] = TRIM
    for x in range(51, 69):
        pixels[2][x] = WELL_SHADE
    region("bar", 48, 0, 24, 14, [3, 2, 3, 2])

    fill(pixels, 72, 0, (240, 124, 108, 255), (204, 52, 52, 255), (132, 30, 40, 255), (248, 172, 152, 255))
    region("fill_health", 72, 0, 4, 10, [1, 3, 1, 3])
    fill(pixels, 76, 0, (150, 204, 250, 255), (68, 134, 222, 255), (38, 76, 150, 255), (200, 230, 255, 255))
    region("fill_energy", 76, 0, 4, 10, [1, 3, 1, 3])
    fill(pixels, 80, 0, (250, 224, 136, 255), (236, 172, 56, 255), (160, 104, 30, 255), (255, 244, 196, 255))
    region("fill_rage", 80, 0, 4, 10, [1, 3, 1, 3])

    for y in range(4):
        for x in range(4):
            pixels[y][84 + x] = (10, 8, 14, 184)
    region("veil", 84, 0, 4, 4)

    plate(pixels, 88, 0, 8, 6, 0, [ink, (IRON_LIGHT, IRON_DARK)], WELL)
    region("pip", 88, 0, 8, 6, [2, 2, 2, 2])
    for x in range(2):
        pixels[0][96 + x] = (188, 224, 252, 255)
        pixels[1][96 + x] = (188, 224, 252, 255)
    region("pip_fill", 96, 0, 2, 2)

    plate(pixels, 100, 0, 9, 11, 1, [ink], IRON)
    for x in range(102, 107):
        pixels[1][x] = IRON_LIGHT
        pixels[9][x] = IRON_DARK
    region("keycap", 100, 0, 9, 11, [3, 3, 3, 3])

    for at in range(7):
        pixels[at][113] = (255, 255, 255, 255)
        pixels[3][110 + at] = (255, 255, 255, 255)
    pixels[3][113] = CLEAR
    region("crosshair", 110, 0, 7, 7)

    plate(pixels, 64, 16, 8, 5, 0, [ink], WELL)
    region("mark_bar", 64, 16, 8, 5, [1, 1, 1, 1])
    for x in range(2):
        pixels[16][72 + x] = (240, 124, 108, 255)
        pixels[17][72 + x] = (204, 52, 52, 255)
        pixels[18][72 + x] = (132, 30, 40, 255)
        pixels[16][74 + x] = (232, 240, 248, 255)
        pixels[17][74 + x] = (150, 176, 206, 255)
        pixels[18][74 + x] = (92, 112, 148, 255)
    region("mark_health", 72, 16, 2, 3)
    region("mark_guard", 74, 16, 2, 3)
    stamp(pixels, 80, 16, STUN, True)
    region("icon_stun", 80, 16, 13, 9)

    plate(pixels, 0, 48, 24, 16, 1, [ink, (IRON_LIGHT, IRON_DARK)], IRON)
    region("button", 0, 48, 24, 16, [3, 3, 3, 3])
    plate(pixels, 24, 48, 24, 16, 1, [ink, gold], IRON)
    region("button_focus", 24, 48, 24, 16, [3, 3, 3, 3])
    plate(pixels, 48, 48, 24, 16, 1, [ink, (TRIM_DARK, TRIM_LIGHT)], IRON_DARK)
    region("button_down", 48, 48, 24, 16, [3, 3, 3, 3])

    stamp(pixels, 96, 16, padded(SHIELD), True)
    region("icon_guard", 96, 16, len(SHIELD[0]) + 2, len(SHIELD) + 2)

    stamp(pixels, 108, 16, HEART, True)
    region("icon_health", 108, 16, 11, 10)
    stamp(pixels, 92, 104, RAGE, True)
    region("icon_rage", 92, 104, 11, 14)
    stamp(pixels, 104, 104, ENERGY, True)
    region("icon_energy", 104, 104, 9, 14)
    stamp(pixels, 118, 0, QUIVER, True)
    region("icon_arrows", 118, 0, 9, 14)

    stamp(pixels, 114, 102, LOCK, True)
    region("icon_lock", 114, 102, 9, 11)
    stamp(pixels, 114, 114, WEIGHT, True)
    region("icon_weight", 114, 114, 11, 11)
    stamp(pixels, 0, 24, ARROW, True)
    region("arrow_left", 0, 24, 6, 7)
    stamp(pixels, 8, 24, [row[::-1] for row in ARROW], True)
    region("arrow_right", 8, 24, 6, 7)
    fill(pixels, 92, 118, (214, 206, 186, 255), (168, 160, 140, 255), (110, 104, 92, 255), (236, 230, 214, 255))
    region("fill_load", 92, 118, 4, 10, [1, 3, 1, 3])

    stamp(pixels, 48, 16, DODGE, True)
    region("icon_dodge", 48, 16, 15, 12)

    for index, name in enumerate(ICON_NAMES):
        path = os.path.join(icon_folder, name + ".png")
        if not os.path.exists(path):
            continue
        drawn = Image.open(path).convert("RGBA")
        assert drawn.size == (ICON_SIDE, ICON_SIDE), (path, drawn.size)
        for y in range(ICON_SIDE):
            for x in range(ICON_SIDE):
                pixels[32 + y][index * ICON_SIDE + x] = drawn.getpixel((x, y))
        region(name, index * ICON_SIDE, 32, ICON_SIDE, ICON_SIDE)

    plate(pixels, 0, 96, 24, 24, 2, [ink, ((250, 236, 190, 255), (214, 178, 96, 255)), ink], WELL)
    region("slot_focus", 0, 96, 24, 24, [4, 4, 4, 4])

    stone = (36, 34, 46, 255)
    bevel = (56, 54, 70, 255)
    plate(pixels, 24, 96, 32, 32, 2, [ink, gold, (TRIM, TRIM), ink, (bevel, bevel)], stone)
    region("window", 24, 96, 32, 32, [6, 6, 6, 6])

    for y in range(2):
        for x in range(2):
            pixels[116 + y][60 + x] = (255, 255, 255, 255)
    region("blank", 60, 116, 2, 2)

    knot = [
        "....oGo....",
        "..ooGYGoo..",
        "ooGGYWYGGoo",
        "..ooGYGoo..",
        "....oGo....",
    ]
    stamp(pixels, 96, 96, [row.replace("G", "L") for row in knot], False)
    region("window_knot", 96, 96, 11, 5)

    others = sorted(
        name[:-4] for name in os.listdir(icon_folder)
        if name.endswith(".png") and name[:-4] not in ICON_NAMES
    )
    for index, name in enumerate(others):
        drawn = Image.open(os.path.join(icon_folder, name + ".png")).convert("RGBA")
        assert drawn.size == (ICON_SIDE, ICON_SIDE), (name, drawn.size)
        at_x = (index % 8) * ICON_SIDE
        at_y = 64 + (index // 8) * ICON_SIDE
        for y in range(ICON_SIDE):
            for x in range(ICON_SIDE):
                pixels[at_y + y][at_x + x] = drawn.getpixel((x, y))
        region(name, at_x, at_y, ICON_SIDE, ICON_SIDE)

    return pixels, regions


def main():
    pixels, regions = build(sys.argv[3])
    with open(sys.argv[1], "wb") as out:
        out.write(png(pixels))
    lines = ["{", '  "size": [%d, %d],' % (WIDTH, HEIGHT), '  "regions": {']
    rows = ['    "%s": %s' % (name, json.dumps(body)) for name, body in regions.items()]
    lines.append(",\n".join(rows))
    lines += ["  }", "}", ""]
    with open(sys.argv[2], "w", encoding="utf-8", newline="\n") as out:
        out.write("\n".join(lines))


if __name__ == "__main__":
    main()
