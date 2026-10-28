import json

from economy.dungeon import DATA

RARITIES = ("common", "uncommon", "rare")
ELITE_TABLE = [{"gear": [32, 62, 6], "count": 1}, {"chance": 0.4, "item": "spark"}]
BOSS_TABLE = [{"gear": [0, 80, 20], "count": 2}, {"item": "clot"}]


def load() -> dict:
    loot = json.loads((DATA / "loot.json").read_text(encoding="utf-8"))
    items = json.loads((DATA / "items.json").read_text(encoding="utf-8"))
    classes = json.loads((DATA / "classes.json").read_text(encoding="utf-8"))
    return {"loot": loot, "items": items, "classes": classes["classes"]}


def source(origin: str, who: str, tier: int, arms: str = "none") -> dict:
    return {"origin": origin, "who": who, "arms": arms, "rank": "common", "tier": tier}


def suits(rule: dict, seen: dict) -> bool:
    if any(key in rule and rule[key] != seen[key] for key in ("origin", "who", "arms", "rank")):
        return False
    tier = rule.get("tier", [1, seen["tier"]])
    low, high = (tier, tier) if isinstance(tier, int) else tier
    return low <= seen["tier"] <= high


def tables(data: dict, seen: dict) -> list[list[dict]]:
    chosen = []
    main = False
    for rule in data["loot"]["rules"]:
        extra = rule.get("extra", False)
        if not suits(rule, seen) or (main and not extra):
            continue
        main = main or not extra
        chosen.append(data["loot"]["tables"][rule["table"]])
    return chosen


def mean_count(entry: dict) -> float:
    count = entry.get("count", 1)
    return (count[0] + count[1]) / 2 if isinstance(count, list) else count


def rarity_shares(data: dict, weights: list[float], tier: int) -> dict[str, float]:
    first = data["items"]["rules"]["first_tier"]
    last_common = data["loot"]["gear"]["last_common_tier"]
    total = sum(weights)
    shares = {r: 0.0 for r in RARITIES}
    for rarity, weight in zip(RARITIES, weights):
        index = RARITIES.index(rarity)
        if rarity == "common" and tier > last_common:
            index = 1
        while index > 0 and tier < first.get(RARITIES[index], 1):
            index -= 1
        shares[RARITIES[index]] += weight / total
    return shares


def expect(data: dict, entries: list[dict], klass: str, tier: int) -> dict[str, float]:
    out: dict[str, float] = {}
    for entry in entries:
        chance = entry.get("class_chance", {}).get(klass, entry.get("chance", 1.0))
        count = chance * mean_count(entry)
        if "gear" in entry:
            older = entry.get("older_chance", 0.0) if tier > 1 else 0.0
            for rarity, share in rarity_shares(data, entry["gear"], tier).items():
                key = f"gear_{rarity}"
                out[key] = out.get(key, 0.0) + count * (1 - older) * share
            if older:
                out["gear_older"] = out.get("gear_older", 0.0) + count * older
        else:
            out[entry["item"]] = out.get(entry["item"], 0.0) + count
    return out


def descent_loot(gen: dict, data: dict, tally: dict, klass: str, tier: int, players: int) -> dict[str, float]:
    sources = []
    for kind, described in gen["kinds"].items():
        seen = source("creature", "skeleton", tier, described.get("arms", "none"))
        sources += [(entries, tally[kind]) for entries in tables(data, seen)]
    for who, count in (("treasury", tally["chests"] - tally["caches"]), ("cache", tally["caches"])):
        sources += [(entries, count * players) for entries in tables(data, source("chest", who, tier))]
    sources += [(ELITE_TABLE, tally["elites"] * players), (BOSS_TABLE, tally["bosses"] * players)]
    out: dict[str, float] = {}
    for entries, times in sources:
        for key, value in expect(data, entries, klass, tier).items():
            out[key] = out.get(key, 0.0) + value * times
    return out
