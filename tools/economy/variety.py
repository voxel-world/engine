import random

from economy import combat

WIDTHS = (0.1, 0.15, 0.2, 0.25)
HIT_SPREAD = 0.05
CRIT_POWER = 2.0
FIGHTS = 4000
SEED = 11
GEAR = ("gear_common", "gear_uncommon", "gear_rare")


def worn(drops: dict) -> list[dict]:
    kinds = drops["items"]["items"].values()
    return [k for k in kinds if k.get("tier") == 1 and k.get("slot") not in (None, "none", "back")]


def slots_for(drops: dict, attribute: str) -> int:
    held = drops["items"]["rules"]["held_attributes"]
    armour = {k["slot"] for k in worn(drops) if "line" in k}
    weapons = {k["holds"] for k in worn(drops) if "holds" in k and held[k["holds"]] == attribute}
    return len(armour) + len(weapons)


def slot_shares(drops: dict, klass: str) -> tuple[float, float]:
    own = drops["items"]["classes"][klass]["attribute"]
    other = next(a for a in drops["items"]["rules"]["line_attributes"].values() if a != own)
    share = drops["loot"]["gear"]["class_share"]
    return share / slots_for(drops, own), (1 - share) / slots_for(drops, other)


def per_slot(drops: dict, results: dict, klass: str, tier: int, runs: float) -> tuple[float, float]:
    gear = sum(results[(tier, 1)][f"{klass}.{key}"].mean for key in GEAR)
    own, other = slot_shares(drops, klass)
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
