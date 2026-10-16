import math
import os
import sys

import numpy
from PIL import Image, ImageDraw

import ui_atlas

SIDE = 32
FINE = 8
BIG = SIDE * FINE

TONES = {
    "ink": (16, 14, 20),
    "st0": (46, 58, 74),
    "st1": (86, 104, 124),
    "st2": (140, 158, 176),
    "st3": (196, 208, 220),
    "st4": (246, 248, 252),
    "wd0": (60, 32, 34),
    "wd1": (98, 52, 44),
    "wd2": (140, 82, 58),
    "wd3": (182, 120, 80),
    "sh0": (70, 38, 48),
    "sh1": (104, 58, 60),
    "sh2": (140, 84, 74),
    "sh3": (170, 110, 92),
    "gd0": (120, 80, 36),
    "gd1": (188, 134, 52),
    "gd2": (236, 190, 88),
    "gd3": (252, 232, 160),
    "fx0": (150, 52, 30),
    "fx1": (224, 104, 36),
    "fx2": (246, 170, 56),
    "fx3": (252, 226, 130),
    "fx4": (255, 250, 224),
    "bl0": (36, 68, 140),
    "bl1": (60, 124, 212),
    "bl2": (124, 188, 246),
    "bl3": (206, 236, 255),
    "rd0": (110, 24, 36),
    "rd1": (176, 40, 44),
    "rd2": (228, 84, 66),
    "fe0": (150, 150, 160),
    "fe1": (232, 228, 214),
    "bw0": (22, 12, 18),
    "bw1": (38, 18, 24),
    "bw2": (58, 26, 30),
    "bw3": (84, 38, 36),
    "bc0": (12, 18, 24),
    "bc1": (18, 32, 38),
    "bc2": (26, 50, 54),
    "bc3": (38, 72, 70),
}
NAMES = list(TONES)
BAYER = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]


def tone(name):
    return NAMES.index(name) + 1


class Frame:
    def __init__(self, origin, degrees, scale=1.0):
        self.origin = origin
        self.cos = math.cos(math.radians(degrees))
        self.sin = math.sin(math.radians(degrees))
        self.scale = scale

    def at(self, along, across):
        x = self.origin[0] + (along * self.cos - across * self.sin) * self.scale
        y = self.origin[1] + (along * self.sin + across * self.cos) * self.scale
        return (x, y)


class Layer:
    def __init__(self):
        self.image = Image.new("L", (BIG, BIG), 0)
        self.draw = ImageDraw.Draw(self.image)

    def shape(self, points, name):
        self.draw.polygon([(x * FINE, y * FINE) for x, y in points], fill=tone(name))

    def box(self, frame, along0, along1, across0, across1, name):
        self.shape(
            [frame.at(along0, across0), frame.at(along1, across0), frame.at(along1, across1), frame.at(along0, across1)],
            name,
        )

    def disc(self, centre, radius, name):
        x, y = centre
        self.draw.ellipse(
            [(x - radius) * FINE, (y - radius) * FINE, (x + radius) * FINE, (y + radius) * FINE], fill=tone(name)
        )

    def ring(self, centre, inner, outer, name):
        steps = 48
        for index in range(steps):
            a0 = math.tau * index / steps
            a1 = math.tau * (index + 1) / steps
            self.shape(
                [
                    (centre[0] + math.cos(a0) * inner, centre[1] + math.sin(a0) * inner),
                    (centre[0] + math.cos(a0) * outer, centre[1] + math.sin(a0) * outer),
                    (centre[0] + math.cos(a1) * outer, centre[1] + math.sin(a1) * outer),
                    (centre[0] + math.cos(a1) * inner, centre[1] + math.sin(a1) * inner),
                ],
                name,
            )

    def sweep(self, centre, radius, thick, start, end, names):
        steps = 64
        for band, name in enumerate(names):
            share = 1.0 - band / len(names)
            for index in range(steps):
                u0 = index / steps
                u1 = (index + 1) / steps
                points = []
                for u, side in ((u0, 1), (u1, 1), (u1, -1), (u0, -1)):
                    angle = math.radians(start + (end - start) * u)
                    half = thick * share * math.sin(math.pi * min(max(u, 0.0), 1.0)) ** 0.7
                    reach = radius + side * half
                    points.append((centre[0] + math.cos(angle) * reach, centre[1] + math.sin(angle) * reach))
                self.shape(points, name)

    def burst(self, centre, rays, long, short, names, turn=0.0):
        for band, name in enumerate(names):
            share = 1.0 - band / (len(names) + 0.5)
            points = []
            for index in range(rays * 2):
                angle = math.radians(turn) + math.pi * index / rays
                reach = (long if index % 2 == 0 else short) * share
                points.append((centre[0] + math.cos(angle) * reach, centre[1] + math.sin(angle) * reach))
            self.shape(points, name)

    def streak(self, head, tail, width, names):
        dx = tail[0] - head[0]
        dy = tail[1] - head[1]
        length = math.hypot(dx, dy)
        nx = -dy / length * width * 0.5
        ny = dx / length * width * 0.5
        for band, name in enumerate(names):
            share = 1.0 - band / len(names)
            end = (head[0] + dx * share, head[1] + dy * share)
            self.shape([(head[0] + nx, head[1] + ny), (head[0] - nx, head[1] - ny), end], name)

    def cells(self):
        grid = numpy.asarray(self.image).reshape(SIDE, FINE, SIDE, FINE).transpose(0, 2, 1, 3).reshape(SIDE, SIDE, -1)
        made = numpy.zeros((SIDE, SIDE), dtype=numpy.int32)
        for y in range(SIDE):
            for x in range(SIDE):
                filled = grid[y, x][grid[y, x] > 0]
                if filled.size * 2 >= FINE * FINE:
                    made[y, x] = numpy.bincount(filled).argmax()
        return made


def sword(layer, frame, length=22.0):
    layer.box(frame, 6.0, length - 3.0, -1.6, 0.0, "st3")
    layer.box(frame, 6.0, length - 3.0, 0.0, 1.6, "st1")
    layer.box(frame, 6.0, length - 3.0, -0.45, 0.45, "st4")
    layer.shape([frame.at(length - 3.0, -1.6), frame.at(length, 0.0), frame.at(length - 3.0, 0.0)], "st3")
    layer.shape([frame.at(length - 3.0, 1.6), frame.at(length, 0.0), frame.at(length - 3.0, 0.0)], "st1")
    layer.box(frame, 4.6, 6.2, -3.6, 3.6, "gd1")
    layer.box(frame, 4.6, 5.4, -3.6, 3.6, "gd2")
    layer.box(frame, 1.2, 4.6, -1.1, 1.1, "wd1")
    layer.box(frame, 1.2, 4.6, -1.1, 0.0, "wd2")
    layer.disc(frame.at(0.4, 0.0), 1.5 * frame.scale, "gd1")
    layer.disc(frame.at(0.2, -0.4), 0.7 * frame.scale, "gd3")


def arrow(layer, frame, length=22.0):
    layer.box(frame, 0.5, length - 4.0, -0.6, 0.6, "wd3")
    layer.box(frame, 0.5, length - 4.0, 0.0, 0.6, "wd1")
    layer.shape([frame.at(length - 5.5, -2.6), frame.at(length, 0.0), frame.at(length - 4.5, 0.0)], "st4")
    layer.shape([frame.at(length - 5.5, 2.6), frame.at(length, 0.0), frame.at(length - 4.5, 0.0)], "st2")
    layer.shape([frame.at(0.5, -0.6), frame.at(-1.0, -2.8), frame.at(3.5, -2.8), frame.at(5.0, -0.6)], "fe1")
    layer.shape([frame.at(0.5, 0.6), frame.at(-1.0, 2.8), frame.at(3.5, 2.8), frame.at(5.0, 0.6)], "fe0")


def shield(layer, frame):
    rim = [(-7.0, -8.5), (7.0, -8.5), (7.0, 1.0), (4.5, 6.0), (0.0, 9.0), (-4.5, 6.0), (-7.0, 1.0)]
    field = [(-5.2, -6.7), (5.2, -6.7), (5.2, 0.6), (3.3, 4.6), (0.0, 6.9), (-3.3, 4.6), (-5.2, 0.6)]
    layer.shape([frame.at(x, y) for x, y in rim], "st2")
    layer.shape([frame.at(x, y) for x, y in [(-7.0, -8.5), (7.0, -8.5), (5.2, -6.7), (-5.2, -6.7)]], "st3")
    layer.shape([frame.at(x, y) for x, y in [(7.0, -8.5), (7.0, 1.0), (4.5, 6.0), (0.0, 9.0), (0.0, 6.9), (3.3, 4.6), (5.2, 0.6), (5.2, -6.7)]], "st1")
    layer.shape([frame.at(x, y) for x, y in field], "sh2")
    layer.shape([frame.at(x, y) for x, y in [(5.2, -1.5), (5.2, 0.6), (3.3, 4.6), (0.0, 6.9), (-3.3, 4.6), (-5.2, 0.6), (-1.0, 1.5)]], "sh1")
    layer.shape([frame.at(x, y) for x, y in [(3.3, 4.6), (0.0, 6.9), (-3.3, 4.6), (0.0, 3.6)]], "sh0")
    layer.shape([frame.at(x, y) for x, y in [(-5.2, -6.7), (-1.5, -6.7), (-5.2, -2.0)]], "sh3")


def backdrop(names, centre, reach):
    made = numpy.zeros((SIDE, SIDE), dtype=numpy.int32)
    for y in range(SIDE):
        for x in range(SIDE):
            far = math.hypot(x + 0.5 - centre[0], y + 0.5 - centre[1]) / reach
            level = (1.0 - min(far, 1.0)) * (len(names) - 1) + (BAYER[y % 4][x % 4] / 16.0 - 0.5) * 0.9
            made[y, x] = tone(names[int(min(max(round(level), 0), len(names) - 1))])
    return made


def edged(cells):
    made = cells.copy()
    for y in range(SIDE):
        for x in range(SIDE):
            if cells[y, x] != 0:
                continue
            beside = [(x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)]
            if any(0 <= bx < SIDE and 0 <= by < SIDE and cells[by, bx] != 0 for bx, by in beside):
                made[y, x] = tone("ink")
    return made


def stacked(*grids):
    made = numpy.zeros((SIDE, SIDE), dtype=numpy.int32)
    for grid in grids:
        made = numpy.where(grid != 0, grid, made)
    return made


SWORD = [
    "..W..",
    ".SWs.",
    ".SWs.",
    ".SWs.",
    ".SWs.",
    ".SWs.",
    ".SWs.",
    ".SWs.",
    "kKKKk",
    ".bBb.",
    ".bBb.",
    ".bBb.",
    ".kKk.",
]

ARROW = [
    ".W.",
    "SWs",
    "SWs",
    ".B.",
    ".B.",
    ".B.",
    ".B.",
    ".B.",
    "FBF",
    "FBF",
    "F.F",
]

SHIELD = ui_atlas.SHIELD

CHEVRONS = [
    "....C....C",
    "...CC...CC",
    "..CCc..CCc",
    ".CCc..CCc.",
    "CCc..CCc..",
    ".CCc..CCc.",
    "..CCc..CCc",
    "...CC...CC",
    "....C....C",
]


def sheet(width=16, height=16):
    return [["."] * width for _ in range(height)]


def lay(onto, x0, y0, rows):
    for y, row in enumerate(rows):
        for x, sign in enumerate(row):
            if sign != ".":
                onto[y0 + y][x0 + x] = sign


def flipped(rows):
    return list(reversed(rows))


def turned_right(rows):
    return ["".join(rows[len(rows) - 1 - y][x] for y in range(len(rows))) for x in range(len(rows[0]))]


def joined(onto):
    return ["".join(row) for row in onto]


def whirl():
    made = sheet()
    for y in range(16):
        for x in range(16):
            dx = x - 7.5
            dy = y - 7.5
            reach = math.hypot(dx, dy)
            sweep = (math.degrees(math.atan2(dx, dy)) + 360.0) % 360.0
            if sweep > 310.0:
                continue
            if 6.5 <= reach < 7.7:
                made[y][x] = "Y"
            elif 5.5 <= reach < 6.5 and sweep < 280.0:
                made[y][x] = "A"
    lay(made, 5, 1, SWORD)
    return joined(made)


def pommel():
    made = sheet()
    for y in range(16):
        for x in range(16):
            across = x - y
            along = x + y
            if along <= 7 and abs(across) <= 2:
                made[y][x] = "W" if across == 0 else ("S" if across > 0 else "s")
            elif along in (8, 9) and abs(across) <= 7:
                made[y][x] = "K" if along == 8 else "k"
            elif 10 <= along <= 18 and abs(across) <= 1:
                made[y][x] = "B" if across == 0 else "b"
            elif 19 <= along <= 23 and abs(across) <= 2:
                made[y][x] = "K" if across >= 0 else "k"
    lay(made, 11, 10, [
        "....Y",
        ".....",
        "...Y.",
        "..WYY",
        "..YY.",
        "Y.Y.Y",
    ])
    return joined(made)


def charge():
    made = sheet()
    lay(made, 0, 4, ["..AYYYY.", "........", "........", ".AYYYYY.", "........", "........", "...AYYYY"])
    lay(made, 7, 2, SHIELD)
    return joined(made)


def volley():
    made = sheet()
    lay(made, 1, 3, ARROW)
    lay(made, 6, 1, ARROW)
    lay(made, 11, 3, ARROW)
    return joined(made)


def pin():
    made = sheet()
    for y in range(16):
        for x in range(16):
            reach = math.hypot(x - 7, y - 11)
            if 3.3 <= reach < 4.4:
                made[y][x] = "R"
    for step in range(-2, 3):
        made[11][7 + step] = "r"
        made[11 + step][7] = "r"
    lay(made, 6, 0, flipped(ARROW))
    return joined(made)


def backstep():
    made = sheet()
    lay(made, 1, 1, CHEVRONS)
    lay(made, 3, 12, turned_right(ARROW))
    return joined(made)


HELMET = [
    "................",
    "....11111111....",
    "...1111311111...",
    "..111113111112..",
    "..111113111112..",
    "..111113111112..",
    "..222222222222..",
    "..1oooo3oooo12..",
    "..111113111112..",
    "..1o1o131o1o12..",
    "..1o1o131o1o12..",
    "..111113111112..",
    "..222222222222..",
    "................",
    "................",
    "................",
]

CHESTPLATE = [
    "................",
    ".111........111.",
    ".1111.1331.1112.",
    ".11111133111112.",
    "..111113311112..",
    "..111113311112..",
    "...1111331112...",
    "...1111331112...",
    "...1111331112...",
    "...2222222222...",
    "...1111331112...",
    "....11133112....",
    "....22222222....",
    "................",
    "................",
    "................",
]

GLOVE = [
    "................",
    "................",
    "......3111......",
    ".....3111112....",
    ".....3111112....",
    "...1.3111112....",
    "..31.3111112....",
    "..31111111112...",
    "..31111111112...",
    "...3111111112...",
    "....311111112...",
    "....22222222....",
    "....31111112....",
    "....31111112....",
    "................",
    "................",
]

BOOT = [
    "................",
    "................",
    "................",
    "...33333333.....",
    "...22222222.....",
    "....311112......",
    "....311112......",
    "....3111112.....",
    "....31111112....",
    "....311111112...",
    "...33111111112..",
    "...31111111112..",
    "...22222222222..",
    "...222.....222..",
    "................",
    "................",
]

POTION = [
    "................",
    "................",
    "......BBBb......",
    "......bbbb......",
    ".......SS.......",
    ".......SS.......",
    "......SRRs......",
    ".....SRRRRs.....",
    "....SRWRRRRs....",
    "....SRWRRRRs....",
    "....SRRRRRrs....",
    "....SRRRRrrs....",
    ".....SRrrrs.....",
    "......ssss......",
    "................",
    "................",
]

BACKPACK = [
    "................",
    "......2222......",
    ".....2....2.....",
    "...3333333333...",
    "..311111111112..",
    "..311111111112..",
    "..222222222222..",
    "..31111YY11112..",
    "..31111YY11112..",
    "..311111111112..",
    "..31oooooooo12..",
    "..31o222222o12..",
    "..31o222222o12..",
    "..31oooooooo12..",
    "...2222222222...",
    "................",
]

LINES = {
    "heavy": {"1": "K", "2": "k", "3": "S"},
    "medium": {"1": "B", "2": "b", "3": "D"},
}


def toned(rows, line):
    return ["".join(LINES[line].get(sign, sign) for sign in row) for row in rows]


def centred(rows):
    made = sheet()
    lay(made, (16 - len(rows[0])) // 2, (16 - len(rows)) // 2, rows)
    return joined(made)


SLOT_ICONS = {
    "slot_head": lambda: toned(HELMET, "heavy"),
    "slot_body": lambda: toned(CHESTPLATE, "heavy"),
    "slot_hands": lambda: toned(GLOVE, "heavy"),
    "slot_feet": lambda: toned(BOOT, "heavy"),
    "slot_weapon": lambda: centred(SWORD),
    "slot_offhand": lambda: centred(SHIELD),
    "slot_pocket": lambda: POTION,
    "slot_back": lambda: toned(BACKPACK, "medium"),
}

FURY = [
    "................",
    ".......R........",
    "......RR........",
    "......RRR..R....",
    ".....RRRR.RR....",
    "....RRRRRRRR....",
    "...RRRYRRRRRR...",
    "...RRYYRRYRRR...",
    "..RRRYYYRYYRRR..",
    "..RRYYYYYYYRRR..",
    "..RRYYYYYYYYRR..",
    "..RRYYYWWYYYRR..",
    "..rRRYYWWYYRRr..",
    "...rRRYYYYRRr...",
    "....rrRRRRrr....",
    "................",
]

FOCUS = [
    "................",
    "................",
    "................",
    ".....YYYYYY.....",
    "...YYYWWWWYYY...",
    "..YYWWoooWWWYY..",
    ".YYWWoAAAAoWWYY.",
    ".YWWWoAAoAoWWWY.",
    ".YYWWoAAAAoWWYY.",
    "..YYWWoooWWWYY..",
    "...YYYWWWWYYY...",
    ".....YYYYYY.....",
    "................",
    "................",
    "................",
    "................",
]

ICONS = {
    "icon_fury": lambda: FURY,
    "icon_focus": lambda: FOCUS,
    "icon_whirl": whirl,
    "icon_pommel": pommel,
    "icon_charge": charge,
    "icon_volley": volley,
    "icon_pin": pin,
    "icon_backstep": backstep,
}


def picture(rows):
    pixels = [[(0, 0, 0, 0) for _ in rows[0]] for _ in rows]
    ui_atlas.stamp(pixels, 0, 0, rows, True)
    made = Image.new("RGBA", (len(rows[0]), len(rows)))
    for y, row in enumerate(pixels):
        for x, ink in enumerate(row):
            made.putpixel((x, y), ink)
    return made


def main():
    folder = sys.argv[1]
    os.makedirs(folder, exist_ok=True)
    made = {name: picture(draw()) for name, draw in ICONS.items()}
    made |= {name: picture(draw()) for name, draw in SLOT_ICONS.items()}
    for name, image in made.items():
        path = os.path.join(folder, name + ".png")
        if not os.path.exists(path):
            image.save(path)
    if len(sys.argv) > 2:
        zoom = 14
        side = 16
        sheet_image = Image.new("RGBA", ((side + 2) * len(made) * zoom, (side + 2) * zoom), (26, 24, 32, 255))
        for index, name in enumerate(made):
            image = Image.open(os.path.join(folder, name + ".png")).convert("RGBA")
            large = image.resize((side * zoom, side * zoom), Image.NEAREST)
            sheet_image.paste(large, ((index * (side + 2) + 1) * zoom, zoom), large)
        sheet_image.save(sys.argv[2])


if __name__ == "__main__":
    main()
