import math

from economy.combat import Work

KEEP_WALL = 0.85
KEEP_BODY = 0.85
KEEP_SHIELD = 0.85
PICKUP = 0.9


def recovered(work: Work) -> float:
    kept = work.in_body * KEEP_BODY + work.in_shield * KEEP_SHIELD + work.in_wall * KEEP_WALL
    return kept * PICKUP


def stacks(arrows: float, stack: int) -> int:
    return math.ceil(max(arrows, 0.0) / stack)


def stack_of(drops: dict) -> int:
    return drops["items"]["items"]["arrows"]["stack"]
