import random
from dataclasses import dataclass

from economy import arrows, combat, dungeon, loot, variety

TRIALS = 1000
SEED = 11
PLAYERS = (1, 2, 3, 4)
CLASSES = {"warrior": "Воин", "archer": "Лучник"}
KINDS = {"unarmed": "безоружный", "sword": "меч", "sword_shield": "меч и щит", "archer": "лучник"}
BAND_NAMES = {"easy": "лёгкие", "moderate": "средние", "deadly": "грозные"}
DROPS = {
    "gear_common": "белых",
    "gear_uncommon": "зелёных",
    "gear_rare": "синих",
    "gear_older": "прошлого тира",
    "leather": "кожа",
    "iron": "железо",
    "wood": "дерево",
    "spark": "искр",
    "clot": "сгустков",
    "arrows": "стрел",
    "gold": "золота",
}
METRICS = {
    "floors": "этажей",
    "rooms": "комнат",
    "fights": "боевых комнат",
    "dead_ends": "тупиков",
    "caches": "тайников",
    "chests": "сундуков",
    "elites": "элит",
    "bosses": "боссов",
    "enemies": "врагов",
    "capped": "комнат упёрлось в точки",
    "populated": "комнат с врагами",
    "per_player": "врагов на игрока",
    "minutes": "минут спуска",
    "fight_minutes": "минут боя",
    "hits": "попаданий",
    "shots": "выстрелов",
    "in_body": "стрел в тело",
    "in_shield": "стрел в щит",
    "in_wall": "стрел в стену",
    "recovered": "стрел подобрано",
    "short": "стрел не хватило",
    "restock": "спусков с закупкой пачки",
    **DROPS,
    **BAND_NAMES,
    **KINDS,
}


@dataclass(frozen=True)
class Stat:
    mean: float
    low: float
    high: float


def stat(values: list[float]) -> Stat:
    ordered = sorted(values)
    return Stat(
        sum(ordered) / len(ordered),
        ordered[int(0.1 * (len(ordered) - 1))],
        ordered[int(0.9 * (len(ordered) - 1))],
    )


def measure(gen: dict, drops: dict, tier: int, players: int) -> dict[str, Stat]:
    rng = random.Random(f"{SEED}:{tier}:{players}")
    stack = arrows.stack_of(drops)
    rows: dict[str, list[float]] = {}
    for _ in range(TRIALS):
        tally = dungeon.tally(gen, dungeon.descent(gen, tier, players, rng))
        sample = dict(tally)
        sample["per_player"] = tally["enemies"] / players
        for klass in CLASSES:
            work = combat.descent_work(gen, tally, klass, players)
            sample[f"{klass}.minutes"] = combat.minutes(tally, work, players)
            sample[f"{klass}.fight_minutes"] = work.seconds / players / 60
            sample[f"{klass}.hits"] = work.hits / players
            for name in ("shots", "in_body", "in_shield", "in_wall"):
                sample[f"{klass}.{name}"] = getattr(work, name) / players
            for key, value in loot.descent_loot(gen, drops, tally, klass, tier, players).items():
                sample[f"{klass}.{key}"] = value / players
            if work.shots:
                back = arrows.recovered(work) / players
                short = sample[f"{klass}.shots"] - back - sample.get(f"{klass}.arrows", 0.0)
                sample[f"{klass}.recovered"] = back
                sample[f"{klass}.short"] = short
                sample[f"{klass}.restock"] = float(short >= stack)
        for key, value in sample.items():
            rows.setdefault(key, []).append(value)
    return {key: stat(values) for key, values in rows.items()}


def run(gen: dict, drops: dict, tiers: list[int]) -> dict[tuple[int, int], dict[str, Stat]]:
    players = [p for p in PLAYERS if p <= gen["party"]["max"]]
    return {(t, p): measure(gen, drops, t, p) for t in tiers for p in players}


def label(metric: str) -> str:
    klass, _, key = metric.rpartition(".")
    name = METRICS.get(key, key)
    return f"{CLASSES[klass]}: {name}" if klass else name


def table(header: list[str], rows: list[list[str]]) -> str:
    lines = ["| " + " | ".join(header) + " |", "|" + "---|" * len(header)]
    lines += ["| " + " | ".join(row) + " |" for row in rows]
    return "\n".join(lines)


def spread(s: Stat) -> str:
    return f"{s.low:.0f}–{s.high:.0f}"


def number(value: float) -> str:
    return f"{value:.0f}" if abs(value) >= 10 else f"{value:.1f}"


def dungeon_table(results: dict, tiers: list[int]) -> str:
    solo = [results[(t, 1)] for t in tiers]

    def per_floor(key: str) -> list[str]:
        return [f"{r[key].mean / r['floors'].mean:.1f}" for r in solo]

    def share(keys: dict, of: str) -> list[str]:
        return [" / ".join(f"{100 * r[k].mean / r[of].mean:.0f}" for k in keys) for r in solo]

    rows = [
        ["Этажей", *[f"{r['floors'].mean:.0f}" for r in solo]],
        ["Комнат на этаже", *per_floor("rooms")],
        ["Боевых комнат на этаже", *per_floor("fights")],
        ["Тайников на этаже", *per_floor("caches")],
        ["Врагов на этаже", *per_floor("enemies")],
        ["Врагов за спуск, 10–90 %", *[spread(r["enemies"]) for r in solo]],
        ["Комнаты: " + " / ".join(BAND_NAMES.values()) + ", %", *share(BAND_NAMES, "fights")],
        ["Враги: " + " / ".join(KINDS.values()) + ", %", *share(KINDS, "enemies")],
        ["Элит за спуск", *[f"{r['elites'].mean:.1f}" for r in solo]],
        ["Сундуков за спуск", *[f"{r['chests'].mean:.1f}" for r in solo]],
    ]
    return table(["Один игрок", *[f"Т{t}" for t in tiers]], rows)


def party_table(gen: dict, results: dict, tiers: list[int]) -> str:
    rows = []
    for (tier, players), r in results.items():
        if tier not in tiers:
            continue
        rows.append([
            f"т{tier} · {players}",
            spread(r["enemies"]),
            f"{r['per_player'].mean:.0f}",
            f"{100 * r['capped'].mean / max(r['populated'].mean, 1e-9):.0f} %",
            f"{r['elites'].mean:.1f}",
            f"×{combat.health_scale(gen, players):.1f}",
            f"{r['warrior.minutes'].mean:.0f} / {r['archer.minutes'].mean:.0f}",
        ])
    header = [
        "Тир · игроков", "Врагов за спуск", "На игрока", "Комнат упёрлось в точки",
        "Элит", "Здоровье элиты и босса", "Минут спуска: воин / лучник",
    ]
    return table(header, rows)


def fight_table(results: dict, tiers: list[int]) -> str:
    rows = []
    for klass, name in CLASSES.items():
        for tier in tiers:
            r = results[(tier, 1)]
            shoots = r[f"{klass}.shots"].mean > 0
            rows.append([
                f"{name} · т{tier}",
                number(r[f"{klass}.hits"].mean),
                number(r[f"{klass}.shots"].mean) if shoots else "—",
                " / ".join(number(r[f"{klass}.{k}"].mean) for k in ("in_body", "in_shield", "in_wall"))
                if shoots else "—",
                f"{r[f'{klass}.fight_minutes'].mean:.0f}",
                f"{r[f'{klass}.minutes'].mean:.0f}",
            ])
    header = ["Класс · тир", "Попаданий", "Выстрелов", "Стрел в тело / щит / стену", "Минут боя", "Минут спуска"]
    return table(header, rows)


def loot_table(results: dict, tiers: list[int], klass: str) -> str:
    rows = []
    for (tier, players), r in results.items():
        if tier not in tiers:
            continue
        rows.append([f"т{tier} · {players}", *[number(r[f"{klass}.{k}"].mean) if f"{klass}.{k}" in r else "—" for k in DROPS]])
    return table(["Тир · игроков", *DROPS.values()], rows)


def arrows_table(drops: dict, results: dict, tiers: list[int]) -> str:
    stack = arrows.stack_of(drops)
    rows = []
    for (tier, players), r in results.items():
        if tier not in tiers:
            continue
        short = r["archer.short"]
        rows.append([
            f"т{tier} · {players}",
            number(r["archer.shots"].mean),
            number(r["archer.recovered"].mean),
            number(r["archer.arrows"].mean),
            f"{number(short.mean)} ({short.low:.0f}…{short.high:.0f})",
            f"{arrows.stacks(short.mean, stack)}",
            f"{100 * r['archer.restock'].mean:.0f} %",
        ])
    header = [
        "Тир · игроков", "Выстрелов", "Подобрано уцелевших", "Найдено", "Не хватило (10…90 %)",
        f"Пачек по {stack} докупить", "Спусков с закупкой пачки",
    ]
    return table(header, rows)


def slots_table(drops: dict, results: dict, tiers: list[int], runs: dict[str, dict[int, float]]) -> str:
    rows = []
    for klass, name in CLASSES.items():
        for tier in tiers:
            own, other = variety.per_slot(drops, results, klass, tier, runs[klass][tier])
            rows.append([
                f"{name} · т{tier}",
                f"{runs[klass][tier]:.1f}",
                number(own),
                number(other),
                *[f"+{100 * variety.best_found(w, own):.0f} %" for w in variety.WIDTHS],
                number(own + 1),
            ])
    header = [
        "Класс · тир", "Спусков", "Своих вещей на слот", "Чужого атрибута на слот",
        *[f"Лучшая база при ±{100 * w:.0f} %" for w in variety.WIDTHS],
        "Перековок, чтобы обойти лучшую",
    ]
    return table(header, rows)


def hits_cell(shares: dict[int, float]) -> str:
    return ", ".join(f"{hits}: {100 * share:.0f} %" for hits, share in shares.items() if share >= 0.01)


def spread_table(drops: dict) -> str:
    rows = []
    for width in variety.WIDTHS:
        rows.append([
            f"±{100 * width:.0f} %",
            *[hits_cell(variety.hits_shares(drops, roll, bonus)) for bonus in (0, 1) for roll in (-width, width)],
        ])
    header = [
        "Разброс базы", "Белый худший", "Белый лучший", "Зелёный +1, худший", "Зелёный +1, лучший",
    ]
    return table(header, rows)


def print_model(gen: dict, drops: dict, results: dict, tiers: list[int], runs: dict[str, dict[int, float]]) -> None:
    sections = [
        ("Подземелье", dungeon_table(results, tiers)),
        ("Группа", party_table(gen, results, tiers)),
        ("Бой одного игрока за спуск", fight_table(results, tiers)),
        *[(f"Добыча на игрока за спуск, {name.lower()}", loot_table(results, tiers, k)) for k, name in CLASSES.items()],
        ("Стрелы лучника за спуск, на игрока", arrows_table(drops, results, tiers)),
        ("Вещей своего слота за тир, один игрок", slots_table(drops, results, tiers, runs)),
        ("Меч тира против скелета тира: ударов до смерти, доля боёв", spread_table(drops)),
    ]
    for title, body in sections:
        print(f"**{title}:**\n\n{body}\n")


def print_diff(before: dict, after: dict, threshold: float = 0.005) -> None:
    rows = []
    for key in sorted(after):
        if key not in before:
            continue
        for metric, now in after[key].items():
            was = before[key].get(metric)
            if was is None or abs(now.mean - was.mean) <= threshold * max(abs(was.mean), 1e-9):
                continue
            change = f"{100 * (now.mean - was.mean) / was.mean:+.0f} %" if was.mean else "новое"
            rows.append([f"т{key[0]} · {key[1]}", label(metric), number(was.mean), number(now.mean), change])
    if not rows:
        print("Ничего не изменилось.")
        return
    print(table(["Тир · игроков", "Что", "Было", "Стало", "Разница"], rows))
