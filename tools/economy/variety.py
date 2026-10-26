import random

from economy import combat

DESCENTS = {1: 3, 2: 4, 3: 4}
WIDTHS = (0.1, 0.15, 0.2, 0.25)
HIT_SPREAD = 0.05
CRIT_POWER = 2.0
FIGHTS = 4000
SEED = 11
GEAR = ("gear_common", "gear_uncommon", "gear_rare")


def worn(drops: dict) -> list[dict]:
    kinds = drops["items"]["items"].values()
    return [k for k in kinds if k.get("tier") == 1 and k.get("slot") not in (None, "none", "back")]


def allows(klass: dict, kind: dict) -> bool:
    return kind.get("line") in klass["lines"] or kind.get("holds") in klass["holds"]


def slot_shares(drops: dict, klass: str) -> tuple[float, float]:
    rules = drops["items"]["classes"][klass]
    share = drops["loot"]["gear"]["class_share"]
    kinds = worn(drops)
    own = sum(allows(rules, k) for k in kinds)
    return share / own, (1 - share) / (len(kinds) - own)


def per_slot(drops: dict, results: dict, klass: str, tier: int) -> tuple[float, float]:
    gear = sum(results[(tier, 1)][f"{klass}.{key}"].mean for key in GEAR)
    own, other = slot_shares(drops, klass)
    runs = DESCENTS[tier]
    return gear * own * runs, gear * other * runs


def best_found(width: float, seen: float) -> float:
    return width * (seen - 1) / (seen + 1) if seen > 1 else 0.0


def hits_to_kill(damage: float, health: float, crit: float, rng: random.Random) -> int:
    hits = 0
    while health > 0:
        blow = damage * rng.uniform(1 - HIT_SPREAD, 1 + HIT_SPREAD)
        health -= blow * CRIT_POWER if rng.random() < crit else blow
        hits += 1
    return hits


def hits_shares(drops: dict, roll: float, bonus: float) -> dict[int, float]:
    rng = random.Random(f"{SEED}:{roll}:{bonus}")
    crit = drops["items"]["character"]["base_crit"]
    health = combat.HEALTH["sword"]
    damage = (combat.SWORD_DAMAGE * (1 + roll) + bonus) * combat.SWORD_MULTIPLIER
    counts: dict[int, int] = {}
    for _ in range(FIGHTS):
        hits = hits_to_kill(damage, health, crit, rng)
        counts[hits] = counts.get(hits, 0) + 1
    return {hits: counts[hits] / FIGHTS for hits in sorted(counts)}
