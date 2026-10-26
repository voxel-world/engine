import math
from dataclasses import dataclass

HEALTH = {"unarmed": 40, "sword": 40, "sword_shield": 40, "archer": 32}
ELITE_HEALTH = 160
BOSS_HEALTH = 1300

SWORD_DAMAGE = 10
SWORD_MULTIPLIER = 1.15
SHIELD_BLOCKED = 0.35
SWING_SECONDS = 0.45
WARRIOR_UPTIME = 0.35

BOW_DAMAGE = 10
BOW_MULTIPLIER = 2.0
SHOT_HITS = 0.7
SHIELD_CATCHES = 0.3
DRAW_SECONDS = 1.0
ARCHER_UPTIME = 0.45

ROOM_SECONDS = 20
CHEST_SECONDS = 5


@dataclass
class Work:
    hits: float = 0.0
    shots: float = 0.0
    in_body: float = 0.0
    in_shield: float = 0.0
    in_wall: float = 0.0
    seconds: float = 0.0

    def add(self, other: "Work", scale: float = 1.0) -> None:
        for name in self.__dataclass_fields__:
            setattr(self, name, getattr(self, name) + getattr(other, name) * scale)


def sword(health: float, shielded: bool) -> Work:
    landed = math.ceil(health / (SWORD_DAMAGE * SWORD_MULTIPLIER))
    hits = landed / (1 - SHIELD_BLOCKED) if shielded else landed
    return Work(hits=hits, seconds=hits * SWING_SECONDS / WARRIOR_UPTIME)


def bow(health: float, shielded: bool) -> Work:
    landed = math.ceil(health / (BOW_DAMAGE * BOW_MULTIPLIER))
    reaching = landed / (1 - SHIELD_CATCHES) if shielded else landed
    shots = reaching / SHOT_HITS
    return Work(
        hits=landed,
        shots=shots,
        in_body=landed,
        in_shield=reaching - landed,
        in_wall=shots - reaching,
        seconds=shots * DRAW_SECONDS / ARCHER_UPTIME,
    )


def kill(klass: str, kind: str) -> Work:
    strike = bow if klass == "archer" else sword
    return strike(HEALTH[kind], kind == "sword_shield")


def health_scale(data: dict, players: int) -> float:
    return 1 + data["party"]["health_per_player"] * (players - 1)


def big(klass: str, health: float) -> Work:
    strike = bow if klass == "archer" else sword
    return strike(health, False)


def descent_work(data: dict, tally: dict, klass: str, players: int) -> Work:
    work = Work()
    for kind in data["kinds"]:
        work.add(kill(klass, kind), tally[kind])
    scale = health_scale(data, players)
    work.add(big(klass, ELITE_HEALTH * scale), tally["elites"])
    work.add(big(klass, BOSS_HEALTH * scale), tally["bosses"])
    return work


def minutes(tally: dict, work: Work, players: int) -> float:
    walk = tally["rooms"] * ROOM_SECONDS + tally["chests"] * CHEST_SECONDS
    return (walk + work.seconds / players) / 60
