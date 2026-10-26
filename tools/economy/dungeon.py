import json
import random
from dataclasses import dataclass, field
from pathlib import Path

DATA = Path(__file__).resolve().parents[2] / "assets" / "data"
BANDS = ("easy", "moderate", "deadly")
ATTEMPTS = 10000


def load() -> dict:
    return json.loads((DATA / "dungeons.json").read_text(encoding="utf-8"))


@dataclass
class Room:
    role: str
    band: str | None = None
    size: str | None = None
    enemies: list[str] = field(default_factory=list)
    elites: int = 0
    bosses: int = 0
    chest: bool = False
    capped: bool = False


@dataclass
class Floor:
    depth: int
    rooms: list[Room]
    dead_ends: int


def weighted(rng: random.Random, weights: dict) -> str:
    names = [k for k, w in weights.items() if w > 0]
    return rng.choices(names, weights=[weights[k] for k in names])[0]


def band_of(data: dict, threat: float) -> str:
    for band in BANDS:
        if threat < data["bands"][band]:
            return band
    return BANDS[-1]


def band_range(data: dict, band: str) -> tuple[float, float]:
    index = BANDS.index(band)
    low = data["bands"][BANDS[index - 1]] if index else 0.0
    return low, data["bands"][band]


def threat(data: dict, enemies: list[str]) -> float:
    return sum(data["kinds"][k]["threat"] for k in enemies)


def sizes_for(data: dict, tier: int, band: str) -> list[str]:
    mix = data["tiers"][str(tier)]["mix"]
    present = [data["kinds"][k]["threat"] for k, w in mix.items() if w > 0]
    low, high = band_range(data, band)
    out = []
    for name, room in data["rooms"].items():
        if tier < room.get("from_tier", 1):
            continue
        least, most = room["enemies"]
        if least * min(present) < high and most * max(present) >= low:
            out.append(name)
    return out


def compose(data: dict, tier: int, band: str, rng: random.Random) -> tuple[str, list[str]]:
    mix = data["tiers"][str(tier)]["mix"]
    sizes = sizes_for(data, tier, band)
    if not sizes:
        raise SystemExit(f"тир {tier}: ни одна комната не даёт угрозу «{band}»")
    low, high = band_range(data, band)
    for _ in range(ATTEMPTS):
        size = rng.choice(sizes)
        enemies = [weighted(rng, mix) for _ in range(rng.randint(*data["rooms"][size]["enemies"]))]
        if low <= threat(data, enemies) < high:
            return size, enemies
    raise SystemExit(f"тир {tier}: состав с угрозой «{band}» не собрался за {ATTEMPTS} попыток")


def party_factor(data: dict, players: int) -> float:
    steps = data["party"]["enemies"]
    return steps[min(players, len(steps)) - 1]


def populate(data: dict, tier: int, solo: list[str], points: int, players: int, rng: random.Random) -> tuple[list[str], bool]:
    party = data["party"]
    mix = data["tiers"][str(tier)]["mix"]
    wanted = round(len(solo) * party_factor(data, players))
    count = min(wanted, max(points, len(solo)))
    enemies = (solo + [weighted(rng, mix) for _ in range(max(0, count - len(solo)))])[:count]
    for _ in range(max(0, players - party["upgrade_from"] + 1)):
        enemies = [
            data["kinds"][k].get("upgrade", k) if rng.random() < party["upgrade_chance"] else k
            for k in enemies
        ]
    return enemies, wanted > count


def guards(
    data: dict, tier: int, spec: dict, players: int, rng: random.Random, crowd: random.Random
) -> tuple[list[str], bool]:
    mix = data["tiers"][str(tier)]["mix"]
    solo = [weighted(rng, mix) for _ in range(rng.randint(*spec["guards"]))]
    return populate(data, tier, solo, spec["points"], players, crowd)


def floor_bands(data: dict, tier: int, fights: int, owed: list[str], rng: random.Random) -> list[str]:
    spec = data["tiers"][str(tier)]
    bands = [b for b, n in spec["floor_min"].items() for _ in range(n)] + owed
    cap = spec["floor_max"]
    weights = dict(spec["weights"])
    while len(bands) < fights:
        open_bands = {b: w for b, w in weights.items() if bands.count(b) < cap.get(b, fights)}
        if not any(open_bands.values()):
            break
        bands.append(weighted(rng, open_bands))
    return bands


def make_floor(data: dict, tier: int, depth: int, last: bool, owed: list[str], players: int, rng: random.Random) -> Floor:
    spec = data["tiers"][str(tier)]
    special = data["special"]
    crowd = random.Random(rng.getrandbits(64))
    rooms: list[Room] = [Room("entrance"), Room("boss" if last else "stairs")]
    for _ in range(special["treasury"]["per_floor"]):
        enemies, capped = guards(data, tier, special["treasury"], players, rng, crowd)
        rooms.append(Room("treasury", enemies=enemies, chest=True, capped=capped))
    if special["elite"]["last_floor"] or not last:
        rooms += [Room("elite", elites=1) for _ in range(special["elite"]["per_floor"])]
    if last:
        boss = rooms[1]
        boss.bosses = 1
        retinue = special["boss"]
        if players >= retinue["retinue_from"]:
            mix = spec["mix"]
            boss.enemies = [weighted(crowd, mix) for _ in range(retinue["retinue"])]

    total = rng.randint(*spec["rooms"]) + depth * data["depth"]["rooms"]
    dead_ends = rng.randint(*spec["dead_ends"]) + int(depth * data["depth"]["dead_ends"])
    for _ in range(dead_ends):
        if rng.random() < special["cache"]["chance"]:
            enemies, capped = guards(data, tier, special["cache"], players, rng, crowd)
            rooms.append(Room("cache", enemies=enemies, chest=True, capped=capped))
        else:
            rooms.append(Room("dead_end"))

    free = max(0, total - len(rooms))
    fights = sum(rng.random() >= data["empty_share"] for _ in range(free))
    bands = floor_bands(data, tier, fights, owed, rng)
    for band in bands:
        size, solo = compose(data, tier, band, rng)
        enemies, capped = populate(data, tier, solo, data["rooms"][size]["points"], players, crowd)
        rooms.append(Room("fight", band=band, size=size, enemies=enemies, capped=capped))
    rooms += [Room("empty") for _ in range(max(0, free - len(bands)))]

    extra_elites = max(0, players - data["party"]["elites_from"] + 1)
    fighting = [r for r in rooms if r.role == "fight"]
    for _ in range(extra_elites):
        if fighting:
            crowd.choice(fighting).elites += 1
    return Floor(depth, rooms, dead_ends)


def tally(data: dict, floors: list[Floor]) -> dict[str, float]:
    out = {name: 0.0 for name in (
        "floors", "rooms", "fights", "dead_ends", "caches", "chests", "elites", "bosses",
        "enemies", "capped", "populated",
    )}
    out.update({band: 0.0 for band in BANDS})
    out.update({kind: 0.0 for kind in data["kinds"]})
    out["floors"] = len(floors)
    for floor in floors:
        out["dead_ends"] += floor.dead_ends
        for room in floor.rooms:
            out["rooms"] += 1
            out["chests"] += room.chest
            out["caches"] += room.role == "cache"
            out["elites"] += room.elites
            out["bosses"] += room.bosses
            out["enemies"] += len(room.enemies)
            out["populated"] += bool(room.enemies)
            out["capped"] += room.capped
            if room.role == "fight":
                out["fights"] += 1
                out[room.band] += 1
            for kind in room.enemies:
                out[kind] += 1
    return out


def descent(data: dict, tier: int, players: int, rng: random.Random) -> list[Floor]:
    spec = data["tiers"][str(tier)]
    floors = spec["floors"]
    owed = {b: n for b, n in spec["dungeon_min"].items()}
    out = []
    for depth in range(floors):
        last = depth == floors - 1
        here = []
        for band, left in owed.items():
            share = left if last else sum(rng.random() < 1 / (floors - depth) for _ in range(left))
            here += [band] * share
            owed[band] -= share
        out.append(make_floor(data, tier, depth, last, here, players, rng))
    return out
