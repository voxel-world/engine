import sys

from PIL import Image


def main():
    folder, atlas_path, out_path = sys.argv[1], sys.argv[2], sys.argv[3]
    atlas = Image.open(atlas_path).convert("RGBA")
    glyphs = Image.frombytes("RGBA", (1024, 1024), open(folder + "/glyphs.bin", "rb").read())
    lines = open(folder + "/quads.txt").read().split("\n")
    width, height = (int(float(v)) for v in lines[0].split())
    made = Image.new("RGBA", (width, height), (96, 132, 84, 255))
    for y in range(height // 3):
        for x in range(width):
            made.putpixel((x, y), (150, 190, 226, 255))

    for line in lines[1:]:
        parts = line.split()
        if len(parts) != 10:
            continue
        sheet = glyphs if parts[0] == "1" else atlas
        x0, y0, x1, y1, u0, v0, u1, v1 = (float(v) for v in parts[1:9])
        tint = int(parts[9])
        red, green, blue, alpha = (tint >> 24) & 255, (tint >> 16) & 255, (tint >> 8) & 255, tint & 255
        box = (
            round(u0 * sheet.width), round(v0 * sheet.height), round(u1 * sheet.width), round(v1 * sheet.height)
        )
        size = (round(x1 - x0), round(y1 - y0))
        if box[2] <= box[0] or box[3] <= box[1] or size[0] <= 0 or size[1] <= 0:
            continue
        piece = sheet.crop(box).resize(size, Image.NEAREST)
        bands = piece.split()
        piece = Image.merge("RGBA", (
            bands[0].point(lambda v: v * red // 255),
            bands[1].point(lambda v: v * green // 255),
            bands[2].point(lambda v: v * blue // 255),
            bands[3].point(lambda v: v * alpha // 255),
        ))
        made.alpha_composite(piece, (round(x0), round(y0)))
    made.save(out_path)


main()
