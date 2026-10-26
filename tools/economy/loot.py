import json

from economy.dungeon import DATA

RARITIES = ("common", "uncommon", "rare")
ELITE_TABLE = [{"gear": [32, 62, 6], "count": 1}, {"chance": 0.4, "item": "spark"}]
BOSS_TABLE = [{"gear": [0, 80, 20], "count": 2}, {"item": "clot"}]


def load() -> dict:
    loot = json.loads((DATA / "loot.json").read_text(encoding="utf-8"))
    items = json.loads((DATA / "items.json").read_text(encoding="utf-8"))
    return {"loot": loot, "items": items}


def table(data: dict, origin: str, who: str | None = None) -> list[dict]:
    for rule in data["loot"]["rules"]:
        if rule.get("origin") != origin:
            continue
        if who is not None and rule.get("who") not in (None, who):
            continue
        if rule.get("rank", "common") != "common":
            continue
        return data["loot"]["tables"][rule["table"]]
    raise SystemExit(f"loot.json: нет правила для {origin} {who or ''}")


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
            for rarity, share in rarity_shares(data, entry["gear"], tier).items():
                key = f"gear_{rarity}"
                out[key] = out.get(key, 0.0) + count * share
        else:
            out[entry["item"]] = out.get(entry["item"], 0.0) + count
    return out


def descent_loot(data: dict, tally: dict, klass: str, tier: int, players: int) -> dict[str, float]:
    sources = [
        (table(data, "creature", "skeleton"), tally["enemies"]),
        (table(data, "chest"), tally["chests"] * players),
        (ELITE_TABLE, tally["elites"] * players),
        (BOSS_TABLE, tally["bosses"] * players),
    ]
    out: dict[str, float] = {}
    for entries, times in sources:
        for key, value in expect(data, entries, klass, tier).items():
            out[key] = out.get(key, 0.0) + value * times
    return out
