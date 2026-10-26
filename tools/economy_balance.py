import argparse
import copy
import json
import re
import sys

from economy import arrows, combat, dungeon, economy, loot, report, variety

MODULES = {
    "arrows": arrows, "combat": combat, "dungeon": dungeon, "economy": economy, "loot": loot,
    "report": report, "variety": variety,
}
CONSTANT = re.compile(r"^(\w+)\.([A-Z][A-Z0-9_]*)$")


def parse_value(text: str):
    try:
        return json.loads(text)
    except json.JSONDecodeError:
        return text


def set_path(tree: dict, path: str, value) -> None:
    keys = path.split(".")
    node = tree
    for key in keys[:-1]:
        node = node[int(key)] if isinstance(node, list) else node[key]
    last = keys[-1]
    if isinstance(node, list):
        node[int(last)] = value
    else:
        node[last] = value


def apply(sets: list[str], gen: dict, drops: dict) -> None:
    for item in sets:
        key, _, text = item.partition("=")
        value = parse_value(text)
        if ":" in key:
            name, _, path = key.partition(":")
            trees = {"dungeons": gen, "loot": drops["loot"], "items": drops["items"]}
            if name not in trees:
                raise SystemExit(f"--set {item}: файл {name} неизвестен, есть {', '.join(trees)}")
            set_path(trees[name], path, value)
        elif match := CONSTANT.match(key):
            module = MODULES.get(match.group(1))
            if module is None or not hasattr(module, match.group(2)):
                raise SystemExit(f"--set {item}: нет константы {key}")
            setattr(module, match.group(2), value)
        else:
            set_path(gen, key, value)


def main() -> int:
    parser = argparse.ArgumentParser(description="Модель спуска и экономика MVP")
    parser.add_argument("--tier", type=int, action="append", choices=(1, 2, 3))
    parser.add_argument("--set", action="append", default=[], metavar="ПУТЬ=ЗНАЧЕНИЕ")
    parser.add_argument("--diff", action="store_true")
    args = parser.parse_args()

    tiers = sorted(set(args.tier or (1, 2, 3)))
    gen, drops = dungeon.load(), loot.load()
    if args.diff:
        before = report.run(copy.deepcopy(gen), copy.deepcopy(drops), tiers)
        apply(args.set, gen, drops)
        report.print_diff(before, report.run(gen, drops, tiers))
        return 0

    apply(args.set, gen, drops)
    data = economy.averaged(gen, drops)
    report.print_model(gen, drops, report.run(gen, drops, tiers), tiers, economy.runs_per_tier(data))
    return economy.main(data, drops)


if __name__ == "__main__":
    sys.exit(main())
