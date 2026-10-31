import argparse
import json
import pathlib
import sys

from PIL import Image


def unique_object(pairs):
    made = {}
    for key, value in pairs:
        if key in made:
            raise ValueError(f"duplicate JSON key: {key}")
        made[key] = value
    return made


def integers(value, count):
    return isinstance(value, list) and len(value) == count and all(type(v) is int for v in value)


def check(image_path, layout_path, icon_folder):
    failures = []
    layout = json.loads(layout_path.read_text(encoding="utf-8"), object_pairs_hook=unique_object)
    with Image.open(image_path) as source:
        if source.format != "PNG" or source.mode != "RGBA":
            failures.append("atlas must be an RGBA PNG")
        atlas = source.convert("RGBA")
    size = layout.get("size")
    if not integers(size, 2) or min(size) <= 0 or tuple(size) != atlas.size:
        failures.append(f"layout size {size} does not match image {atlas.size}")
    regions = layout.get("regions")
    if not isinstance(regions, dict) or not regions:
        return failures + ["regions must be a nonempty object"]
    valid = {}
    for name, region in regions.items():
        if not isinstance(region, dict) or not integers(region.get("rect"), 4):
            failures.append(f"{name}: rect must contain four integers")
            continue
        x, y, width, height = region["rect"]
        if min(x, y) < 0 or min(width, height) <= 0 or x + width > atlas.width or y + height > atlas.height:
            failures.append(f"{name}: rect outside atlas: {region['rect']}")
            continue
        valid[name] = (x, y, x + width, y + height)
        if "border" in region:
            border = region["border"]
            if not integers(border, 4) or min(border) < 0:
                failures.append(f"{name}: border must contain four nonnegative integers")
            elif border[0] + border[2] > width or border[1] + border[3] > height:
                failures.append(f"{name}: border exceeds rect")
    entries = list(valid.items())
    for index, (name, rect) in enumerate(entries):
        for other_name, other in entries[index + 1:]:
            if max(rect[0], other[0]) < min(rect[2], other[2]) and max(rect[1], other[1]) < min(rect[3], other[3]):
                failures.append(f"overlap: {name} and {other_name}")
    if icon_folder is not None:
        icons = sorted(icon_folder.glob("*.png"))
        if not icons:
            failures.append(f"no PNG icons found in {icon_folder}")
        for path in icons:
            if path.stem not in valid:
                failures.append(f"{path.name}: no valid atlas region")
                continue
            with Image.open(path) as source:
                if source.format != "PNG" or source.mode != "RGBA" or source.size != (16, 16):
                    failures.append(f"{path.name}: expected RGBA PNG 16x16")
                icon = source.convert("RGBA")
            cropped = atlas.crop(valid[path.stem])
            if cropped.size != icon.size or cropped.tobytes() != icon.tobytes():
                failures.append(f"{path.name}: atlas pixels differ from source")
    return failures


def main():
    parser = argparse.ArgumentParser(description="Check voxelworld UI atlas and source icons")
    parser.add_argument("image", type=pathlib.Path)
    parser.add_argument("layout", type=pathlib.Path)
    parser.add_argument("--icons", type=pathlib.Path)
    args = parser.parse_args()
    try:
        failures = check(args.image, args.layout, args.icons)
    except (OSError, ValueError, TypeError, AttributeError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    for failure in failures:
        print(f"FAIL: {failure}", file=sys.stderr)
    if failures:
        return 1
    print("OK: UI atlas" + (" and source icons" if args.icons is not None else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
