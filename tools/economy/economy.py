import math
import random
import sys
from dataclasses import dataclass, field

from economy import arrows, combat, dungeon, loot

MVP_TIERS = (1, 2, 3)
TIER_GROWTH = 1.6
TRIALS = 1000
POOL = 300
SEED = 11
RUN_CAP = 40

WHITE = "Белый"
GREEN = "Зелёный"
BLUE = "Синий"
RARITIES = (WHITE, GREEN, BLUE)
RARITY_VALUE = {WHITE: 1.0, GREEN: 2.2, BLUE: 5.0}
WHITE_VALUE = 4
SALE_SHARE = 0.25

MATERIALS = ("iron", "leather", "wood")
MATERIAL_NAMES = {"iron": "Железо", "leather": "Кожа", "wood": "Дерево"}

ARMOR_SLOTS = ("Голова", "Тело", "Руки", "Ноги")
WARRIOR_SLOTS = ARMOR_SLOTS + ("Оружие", "Вторая рука")
ARCHER_SLOTS = ARMOR_SLOTS + ("Лук",)
SLOT_WEIGHT = {"Лук": 2}

TRAVEL_MINUTES = 4
IRON_VEINS_PER_FLOOR = 2
WOOD_VEINS_PER_FLOOR = 1
VEIN_MATERIALS = (2, 4)

SERVICE_GROWTH = 3.0
POTIONS_PER_FLOOR = 0.8
POTION_PRICE = 0.25
ARROW_PRICE = 0.05

REFORGE_GOLD = 0.4
REFORGE_MATERIALS = 3
TO_GREEN_GOLD = 1.2
TO_GREEN_MATERIALS = 5
TO_BLUE_GOLD = 2.6
TO_BLUE_MATERIALS = 8
OFFERING_VALUE = 1.6

CONSUMABLE_SHARE = (0.08, 0.30)
REFORGES_PER_RUN = (6.0, 16.0)
GOLD_HEADROOM = (1.0, 3.0)
SPARKS_PER_RUN = (0.8, 4.0)
CLOTS_PER_RUN = (1.0, 1.0)
MATERIAL_HEADROOM = (1.5, 12.0)
RUNS_TO_BASE = (1.0, 3.0)
RUNS_TO_GREEN = (2.0, 3.0)
RUNS_TO_BLUE = (2.5, 7.0)
HOURS_PER_TIER = (1.5, 3.5)
HOURLY_GROWTH = (1.5, 2.8)
BLUE_PRICE_SHARE = (0.3, 1.0)
OFFERING_SHARE = (0.2, 0.7)
ARROW_SHARE = 0.12


@dataclass(frozen=True)
class Item:
    tier: int
    rarity: str


@dataclass(frozen=True)
class Klass:
    key: str
    name: str
    slots: tuple[str, ...]
    line: dict[str, str]
    arrows: bool


@dataclass(frozen=True)
class Descent:
    tally: dict[str, float]
    minutes: dict[str, float]
    shots: float
    recovered: float


@dataclass
class Haul:
    gear: list[tuple[Item, bool]] = field(default_factory=list)
    stacks: dict[str, int] = field(default_factory=dict)

    def add(self, item: str, count: int) -> None:
        self.stacks[item] = self.stacks.get(item, 0) + count


@dataclass(frozen=True)
class Target:
    label: str
    low: float
    high: float
    values: tuple[float, ...]

    def met(self) -> bool:
        return all(self.low <= v <= self.high for v in self.values)

    def shown(self) -> str:
        low, high = min(self.values), max(self.values)
        return f"{low:g}" if low == high else f"{low:g}–{high:g}"


WARRIOR = Klass("warrior", "Воин", WARRIOR_SLOTS, {s: "iron" for s in WARRIOR_SLOTS}, False)
ARCHER = Klass("archer", "Лучник", ARCHER_SLOTS, {**{s: "leather" for s in ARMOR_SLOTS}, "Лук": "wood"}, True)
CLASSES = (WARRIOR, ARCHER)


def check_classes(drops: dict) -> None:
    shipped = list(drops["classes"])
    modelled = [klass.key for klass in CLASSES]
    if shipped != modelled:
        raise ValueError(f"classes.json holds {shipped}, the model knows {modelled}: give each class its Klass")


def coins(value: float) -> int:
    return max(1, math.floor(value + 0.5))


def unit(tier: int) -> float:
    return WHITE_VALUE * TIER_GROWTH ** (tier - 1)


def service_unit(tier: int) -> float:
    return WHITE_VALUE * SERVICE_GROWTH ** (tier - 1)


def weight(slot: str) -> int:
    return SLOT_WEIGHT.get(slot, 1)


def price(item: Item, slot: str) -> int:
    return coins(unit(item.tier) * RARITY_VALUE[item.rarity] * weight(slot))


def sale(item: Item, slot: str) -> int:
    return coins(unit(item.tier) * RARITY_VALUE[item.rarity] * weight(slot) * SALE_SHARE)


def service(share: float, tier: int) -> int:
    return coins(share * service_unit(tier))


def potion_price(tier: int) -> int:
    return coins(POTION_PRICE * service_unit(tier))


def rank(item: Item) -> int:
    return item.tier * 100 + RARITIES.index(item.rarity)


def top_rarity(drops: dict, tier: int) -> str:
    first = drops["items"]["rules"]["first_tier"]
    return BLUE if tier >= first["rare"] else GREEN


def bag(drops: dict, tier: int) -> int:
    items = drops["items"]
    return items["character"]["bag_slots"] + items["items"][f"backpack_{tier}"]["capacity"]


def stack(drops: dict, item: str) -> int:
    return drops["items"]["items"][item]["stack"]


def places(drops: dict, haul: Haul) -> int:
    return len(haul.gear) + sum(math.ceil(n / stack(drops, k)) for k, n in haul.stacks.items() if n > 0)


def gear_rarity(drops: dict, weights: list[float], tier: int, rng: random.Random) -> str:
    index = rng.choices(range(len(RARITIES)), weights=weights)[0]
    if index == 0 and tier > drops["loot"]["gear"]["last_common_tier"]:
        index = 1
    first = drops["items"]["rules"]["first_tier"]
    while index > 0 and tier < first.get(loot.RARITIES[index], 1):
        index -= 1
    return RARITIES[index]


def roll(drops: dict, entries: list[dict], klass: Klass, tier: int, rng: random.Random, haul: Haul) -> None:
    share = drops["loot"]["gear"]["class_share"]
    for entry in entries:
        chance = entry.get("class_chance", {}).get(klass.key, entry.get("chance", 1.0))
        if chance < 1.0 and rng.random() >= chance:
            continue
        count = entry.get("count", 1)
        count = rng.randint(*count) if isinstance(count, list) else count
        if "gear" not in entry:
            haul.add(entry["item"], count)
            continue
        older = entry.get("older_chance", 0.0)
        for _ in range(count):
            at = tier - 1 if tier > 1 and older and rng.random() < older else tier
            haul.gear.append((Item(at, gear_rarity(drops, entry["gear"], at, rng)), rng.random() < share))


def sources(gen: dict, drops: dict, tally: dict, tier: int) -> list[tuple[list[dict], int]]:
    out = []
    for kind, described in gen["kinds"].items():
        seen = loot.source("creature", "skeleton", tier, described.get("arms", "none"))
        out += [(entries, round(tally[kind])) for entries in loot.tables(drops, seen)]
    for who, count in (("treasury", tally["chests"] - tally["caches"]), ("cache", tally["caches"])):
        out += [(entries, round(count)) for entries in loot.tables(drops, loot.source("chest", who, tier))]
    out += [(loot.ELITE_TABLE, round(tally["elites"])), (loot.BOSS_TABLE, round(tally["bosses"]))]
    return out


def haul_of(gen: dict, drops: dict, descent: Descent, klass: Klass, tier: int, rng: random.Random) -> Haul:
    haul = Haul()
    for entries, times in sources(gen, drops, descent.tally, tier):
        for _ in range(times):
            roll(drops, entries, klass, tier, rng, haul)
    floors = round(descent.tally["floors"])
    for material, veins in (("iron", IRON_VEINS_PER_FLOOR), ("wood", WOOD_VEINS_PER_FLOOR)):
        for _ in range(veins * floors):
            haul.add(material, rng.randint(*VEIN_MATERIALS))
    return haul


def pool(gen: dict, tier: int) -> list[Descent]:
    rng = random.Random(f"{SEED}:pool:{tier}")
    made = []
    for _ in range(POOL):
        tally = dungeon.tally(gen, dungeon.descent(gen, tier, 1, rng))
        minutes: dict[str, float] = {}
        shots = recovered = 0.0
        for klass in CLASSES:
            work = combat.descent_work(gen, tally, klass.key, 1)
            minutes[klass.key] = combat.minutes(tally, work, 1) + TRAVEL_MINUTES
            if klass.arrows:
                shots, recovered = work.shots, arrows.recovered(work)
        made.append(Descent(tally, minutes, shots, recovered))
    return made


def arrow_cost(drops: dict, descent: Descent, haul: Haul) -> float:
    short = descent.shots - descent.recovered - haul.stacks.get("arrows", 0)
    pack = stack(drops, "arrows")
    return math.ceil(max(short, 0.0) / pack) * pack * ARROW_PRICE


def sort_drops(klass: Klass, found: list[tuple[Item, bool]], gear: dict[str, Item], keep: set[str],
               rng: random.Random) -> float:
    sold = 0.0
    for item, own in found:
        slot = rng.choice(klass.slots)
        if own and rank(item) > rank(gear[slot]):
            if slot not in keep:
                sold += sale(gear[slot], slot)
            keep.add(slot)
            gear[slot] = item
        else:
            sold += sale(item, slot)
    return sold


def raise_rarity(klass: Klass, tier: int, top: str, gear: dict[str, Item], purse: dict) -> None:
    while True:
        done = True
        for slot in sorted(klass.slots, key=lambda s: RARITIES.index(gear[s].rarity)):
            item = gear[slot]
            if item.tier != tier or item.rarity == top:
                continue
            step = RARITIES.index(item.rarity)
            share, need = (TO_GREEN_GOLD, TO_GREEN_MATERIALS) if step == 0 else (TO_BLUE_GOLD, TO_BLUE_MATERIALS)
            gold = service(share, tier) * weight(slot)
            token = "spark" if step == 0 else "clot"
            line = klass.line[slot]
            if purse[token] >= weight(slot) and purse["gold"] >= gold and purse[line] >= need * weight(slot):
                purse[token] -= weight(slot)
                purse["gold"] -= gold
                purse[line] -= need * weight(slot)
                gear[slot] = Item(tier, RARITIES[step + 1])
                done = False
        if done:
            return


def simulate_campaign(gen: dict, drops: dict, pools: dict, klass: Klass, rng: random.Random) -> dict[int, dict]:
    gear = {s: Item(1, WHITE) for s in klass.slots}
    starting = set(klass.slots)
    purse = {"gold": 0.0, "spark": 0, "clot": 0, **{m: 0 for m in MATERIALS}}
    gold_stack = stack(drops, "gold")
    phases: dict[int, dict] = {}
    for tier in MVP_TIERS:
        top = top_rarity(drops, tier)
        runs = 0
        to_base = None
        sums = {k: 0.0 for k in (
            "income", "spend", "arrows", "sparks", "clots", "minutes", "places", "revenue_stacks", "older",
        )}
        mined = {m: 0.0 for m in MATERIALS}
        while runs < RUN_CAP:
            runs += 1
            descent = rng.choice(pools[tier])
            haul = haul_of(gen, drops, descent, klass, tier, rng)
            income = sort_drops(klass, haul.gear, gear, starting, rng) + haul.stacks.get("gold", 0)
            shooting = arrow_cost(drops, descent, haul) if klass.arrows else 0.0
            spend = shooting + POTIONS_PER_FLOOR * descent.tally["floors"] * potion_price(tier)
            purse["gold"] += income - spend
            for token in ("spark", "clot"):
                purse[token] += haul.stacks.get(token, 0)
            for m in MATERIALS:
                purse[m] += haul.stacks.get(m, 0)
                mined[m] += haul.stacks.get(m, 0)
            raise_rarity(klass, tier, top, gear, purse)
            for key, value in (
                ("income", income), ("spend", spend), ("arrows", shooting),
                ("sparks", haul.stacks.get("spark", 0)), ("clots", haul.stacks.get("clot", 0)),
                ("minutes", descent.minutes[klass.key]), ("places", places(drops, haul)),
                ("revenue_stacks", math.ceil(income / gold_stack)),
                ("older", sum(item.tier < tier for item, _ in haul.gear)),
            ):
                sums[key] += value
            if to_base is None and all(gear[s].tier == tier for s in klass.slots):
                to_base = runs
            if all(gear[s].tier == tier and gear[s].rarity == top for s in klass.slots):
                break
        phases[tier] = {
            "runs": runs,
            "to_base": to_base or runs,
            **{k: v / runs for k, v in sums.items()},
            "materials": {m: mined[m] / runs for m in MATERIALS},
        }
        starting = set()
    return phases


def averaged(gen: dict, drops: dict) -> dict[str, dict[int, dict]]:
    check_classes(drops)
    pools = {tier: pool(gen, tier) for tier in MVP_TIERS}
    out: dict[str, dict[int, dict]] = {}
    for klass in CLASSES:
        rng = random.Random(f"{SEED}:{klass.key}")
        totals: dict[int, dict] = {}
        for _ in range(TRIALS):
            for tier, phase in simulate_campaign(gen, drops, pools, klass, rng).items():
                acc = totals.setdefault(tier, {})
                for key, value in phase.items():
                    if key == "materials":
                        pot = acc.setdefault(key, {m: 0.0 for m in MATERIALS})
                        for m in MATERIALS:
                            pot[m] += value[m] / TRIALS
                    else:
                        acc[key] = acc.get(key, 0.0) + value / TRIALS
        out[klass.key] = totals
    return out


def runs_per_tier(data: dict) -> dict[str, dict[int, float]]:
    return {klass: {tier: phase["runs"] for tier, phase in phases.items()} for klass, phases in data.items()}


def net(phase: dict) -> float:
    return phase["income"] - phase["spend"]


def hours(phase: dict) -> float:
    return phase["runs"] * phase["minutes"] / 60


def hourly(phase: dict) -> float:
    return net(phase) * 60 / phase["minutes"]


def blue_tiers(drops: dict) -> tuple[int, ...]:
    return tuple(t for t in MVP_TIERS if top_rarity(drops, t) == BLUE)


def markdown_table(header: list[str], rows: list[list[str]]) -> str:
    lines = ["| " + " | ".join(header) + " |", "|" + "---|" * len(header)]
    lines += ["| " + " | ".join(row) + " |" for row in rows]
    return "\n".join(lines)


def price_table() -> str:
    header = ["Услуга", "Тир 1", "Тир 2", "Тир 3", "Материалы"]
    rows = [
        ["Перековать", *[f"{service(REFORGE_GOLD, t)} з" for t in MVP_TIERS], f"{REFORGE_MATERIALS} базовых"],
        ["Белый → зелёный", *[f"{service(TO_GREEN_GOLD, t)} з" for t in MVP_TIERS], f"{TO_GREEN_MATERIALS} базовых + искра"],
        ["Зелёный → синий", *[f"{service(TO_BLUE_GOLD, t)} з" for t in MVP_TIERS], f"{TO_BLUE_MATERIALS} базовых + сгусток"],
        ["Подношение", *[f"{service(OFFERING_VALUE, t)} з" for t in MVP_TIERS], "добычей"],
        ["Зелье", *[f"{potion_price(t)} з" for t in MVP_TIERS], "—"],
        ["Пачка стрел", *[f"{ARROW_PRICE * 20:g} з" for _ in MVP_TIERS], "—"],
    ]
    return markdown_table(header, rows)


def value_table() -> str:
    header = ["Что", "Тир 1", "Тир 2", "Тир 3"]
    rows = [[f"{r} предмет", *[f"{price(Item(t, r), '')} з" for t in MVP_TIERS]] for r in RARITIES]
    rows += [[f"{r}: скупщик даёт", *[f"{sale(Item(t, r), '')} з" for t in MVP_TIERS]] for r in RARITIES]
    return markdown_table(header, rows)


def income_table(data: dict) -> str:
    header = ["Класс · тир", "Доход за спуск", "Расходники", "Чистыми", "Минут", "Чистыми в час", "Перековок"]
    rows = []
    for klass in CLASSES:
        for tier in MVP_TIERS:
            phase = data[klass.key][tier]
            rows.append([
                f"{klass.name} · т{tier}",
                f"{phase['income']:.0f} з",
                f"{phase['spend']:.1f} з",
                f"{net(phase):.0f} з",
                f"{phase['minutes']:.0f}",
                f"{hourly(phase):.0f} з",
                f"{net(phase) / service(REFORGE_GOLD, tier):.1f}",
            ])
    return markdown_table(header, rows)


def material_table(data: dict) -> str:
    header = ["Класс · тир", *MATERIAL_NAMES.values(), "Искра", "Сгусток", "Хватает синих"]
    rows = []
    for klass in CLASSES:
        for tier in MVP_TIERS:
            phase = data[klass.key][tier]
            line = klass.line[ARMOR_SLOTS[0]]
            rows.append([
                f"{klass.name} · т{tier}",
                *[f"{phase['materials'][m]:.0f}" for m in MATERIALS],
                f"{phase['sparks']:.1f}",
                f"{phase['clots']:.1f}",
                f"{phase['materials'][line] / TO_BLUE_MATERIALS:.1f}",
            ])
    return markdown_table(header, rows)


def bottleneck_table(data: dict, tiers: tuple[int, ...]) -> str:
    header = ["Класс · тир", "Синих на золото", "Синих на сгустки", "Золото свободнее в"]
    rows = []
    for klass in CLASSES:
        for tier in tiers:
            phase = data[klass.key][tier]
            by_gold = net(phase) / service(TO_BLUE_GOLD, tier)
            rows.append([
                f"{klass.name} · т{tier}", f"{by_gold:.1f}", f"{phase['clots']:.1f}",
                f"×{by_gold / phase['clots']:.1f}",
            ])
    return markdown_table(header, rows)


def progress_table(data: dict, drops: dict) -> str:
    header = ["Класс · тир", "Спусков до базы тира", "Спусков до полного", "Часов на тир"]
    rows = []
    for klass in CLASSES:
        for tier in MVP_TIERS:
            phase = data[klass.key][tier]
            rows.append([
                f"{klass.name} · т{tier}",
                f"{phase['to_base']:.1f}",
                f"{phase['runs']:.1f} ({top_rarity(drops, tier).lower()})",
                f"{hours(phase):.1f}",
            ])
    return markdown_table(header, rows)


def bag_table(data: dict, drops: dict) -> str:
    header = ["Класс · тир", "Мест в сумке", "Добыча спуска, мест", "Лишних", "Вещей прошлого тира", "Выручка, пачек золота"]
    rows = []
    for klass in CLASSES:
        for tier in MVP_TIERS:
            phase = data[klass.key][tier]
            room = bag(drops, tier)
            rows.append([
                f"{klass.name} · т{tier}", f"{room}", f"{phase['places']:.0f}",
                f"{phase['places'] - room:+.0f}", f"{phase['older']:.1f}", f"{phase['revenue_stacks']:.1f}",
            ])
    return markdown_table(header, rows)


def set_table(data: dict) -> str:
    header = ["Комплект", "Тир 1", "Тир 2", "Тир 3"]
    worth = {(t, r): sum(price(Item(t, r), s) for s in WARRIOR.slots) for t in MVP_TIERS for r in RARITIES}
    sold = {t: sum(sale(Item(t, BLUE), s) for s in WARRIOR.slots) for t in MVP_TIERS}
    rows = [[f"{r}, цена", *[f"{worth[(t, r)]} з" for t in MVP_TIERS]] for r in RARITIES]
    rows.append(["Синий, скупщик даёт", *[f"{sold[t]} з" for t in MVP_TIERS]])
    rows.append(["Синий, в спусках дохода", *[f"{sold[t] / net(data[WARRIOR.key][t]):.1f}" for t in MVP_TIERS]])
    return markdown_table(header, rows)


def each(data: dict, value, tiers: tuple[int, ...] = MVP_TIERS) -> tuple[float, ...]:
    return tuple(value(data[k.key][t], k, t) for k in CLASSES for t in tiers)


def targets(data: dict, drops: dict) -> list[Target]:
    blue = blue_tiers(drops)
    green = tuple(t for t in MVP_TIERS if t not in blue)
    overflow = {t: data[WARRIOR.key][t]["places"] - bag(drops, t) for t in MVP_TIERS}
    return [
        Target("Расходники: 8–30% дохода", *CONSUMABLE_SHARE, each(data, lambda p, k, t: round(p["spend"] / p["income"], 2))),
        Target("Перековок на чистый доход за спуск: 6–16", *REFORGES_PER_RUN,
               each(data, lambda p, k, t: round(net(p) / service(REFORGE_GOLD, t), 1))),
        Target("Золото свободнее сгустков в ×1–3", *GOLD_HEADROOM,
               each(data, lambda p, k, t: round(net(p) / service(TO_BLUE_GOLD, t) / p["clots"], 1), blue)),
        Target("Искр за спуск: 0.8–4", *SPARKS_PER_RUN, each(data, lambda p, k, t: round(p["sparks"], 1))),
        Target("Сгустков за спуск: ровно 1", *CLOTS_PER_RUN, each(data, lambda p, k, t: round(p["clots"], 1))),
        Target("Базовых хватает на 1.5–12 поднятий", *MATERIAL_HEADROOM,
               each(data, lambda p, k, t: round(p["materials"][k.line[ARMOR_SLOTS[0]]] / TO_BLUE_MATERIALS, 1))),
        Target("Спусков до базы своего тира: 1–3", *RUNS_TO_BASE, each(data, lambda p, k, t: round(p["to_base"], 1))),
        Target("Спусков до полного зелёного без синего: 2–3", *RUNS_TO_GREEN,
               each(data, lambda p, k, t: round(p["runs"], 1), green)),
        Target("Спусков до полного синего: 2.5–7", *RUNS_TO_BLUE, each(data, lambda p, k, t: round(p["runs"], 1), blue)),
        Target("Чистый доход в час растёт за тир ×1.5–2.8", *HOURLY_GROWTH,
               each(data, lambda p, k, t: round(hourly(data[k.key][t + 1]) / hourly(p), 2), MVP_TIERS[:-1])),
        Target("Цена синего к доходу за спуск: 0.3–1", *BLUE_PRICE_SHARE,
               each(data, lambda p, k, t: round(service(TO_BLUE_GOLD, t) / net(p), 2), blue)),
        Target("Подношение: 0.2–0.7 дохода за спуск", *OFFERING_SHARE,
               each(data, lambda p, k, t: round(service(OFFERING_VALUE, t) / net(p), 2))),
        Target("Стрелы лучника: не больше 12% дохода", 0.0, ARROW_SHARE,
               tuple(round(data[ARCHER.key][t]["arrows"] / data[ARCHER.key][t]["income"], 2) for t in MVP_TIERS)),
        Target("Часов на полный синий тира: 1.5–3.5", *HOURS_PER_TIER, each(data, lambda p, k, t: round(hours(p), 1), blue)),
        Target("Глубже тир — дольше тир", 0.1, float("inf"),
               each(data, lambda p, k, t: round(hours(data[k.key][t + 1]) - hours(p), 1), MVP_TIERS[:-1])),
        Target("Выручка спуска помещается в сумку пачками золота", 0.0, float("inf"),
               each(data, lambda p, k, t: round(bag(drops, t) - p["revenue_stacks"], 1))),
        Target("Добыча спуска на тирах 2–3 не помещается в сумку", 0.1, float("inf"),
               each(data, lambda p, k, t: round(p["places"] - bag(drops, t), 1), (2, 3))),
        Target("Переполнение сумки растёт с тиром", 0.1, float("inf"),
               (round(overflow[3] - overflow[2], 1), round(overflow[2] - overflow[1], 1))),
    ]


def targets_table(checked: list[Target]) -> str:
    rows = [[t.label, t.shown(), "да" if t.met() else "**НЕТ**"] for t in checked]
    return markdown_table(["Цель", "Результат", "Попадает"], rows)


def main(data: dict, drops: dict) -> int:
    checked = targets(data, drops)
    sections = [
        ("Цены услуг", price_table()),
        ("Стоимость предметов", value_table()),
        ("Доход со спуска", income_table(data)),
        ("Материалы за спуск", material_table(data)),
        ("Что ограничивает синий", bottleneck_table(data, blue_tiers(drops))),
        ("Сколько спусков на тир", progress_table(data, drops)),
        ("Сумка за спуск", bag_table(data, drops)),
        ("Цена комплекта воина", set_table(data)),
        ("Сверка с целями", targets_table(checked)),
    ]
    for title, table in sections:
        print(f"**{title}:**\n\n{table}\n")
    return 0 if all(t.met() for t in checked) else 1


if __name__ == "__main__":
    gen, drops = dungeon.load(), loot.load()
    sys.exit(main(averaged(gen, drops), drops))
