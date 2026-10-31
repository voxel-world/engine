# P0: статическая оценка точности пространственных запросов

Дата: 31.10.2026. Основание — [план реализации](../plans/spatial-implementation.md)
и [архитектурный контракт](../plans/spatial-interactions.md).

Это чтение исходников и вычисления по файлам ассетов, не замер исполнения игры.
Сборки, GUI и инструментирование движения не запускались. Числа характеризуют
нынешние данные и явно указанные условия; публичные настройки, импульсы,
телепортация и замена контента не ограничены найденными максимумами.

## Вывод для лимитов первого среза

Лимиты 256 pose segments и 65 536 narrowphase tests задают ограниченную работу,
но не гарантируют полный ответ для любого запроса. Даже консервативная оценка
текущего меча с процедурным смещением рук выходит на 261 segment при выбранной
пространственной детализации. Достижение лимита возвращает явную неполноту,
а не обычный miss. Решение сохранять эти лимиты не требует утверждать, что
261 segments действительно встречаются в Arena: это верхняя оценка, а не
наблюдённый случай.

## Стрелы

Источники:

- [bow_tuning](../../engine/game/src/moves/bow.cppm), строки 39–40: стартовая
  скорость обычной стрелы 220–900 world units/s.
- [Запуски из лука](../../engine/game/src/moves/bow.cpp), строки 23–25,
  208–214, 397–414: обычный выстрел интерполирует эти скорости, способность
  использует full speed. Скорость владельца к стартовой не прибавляется.
- [projectile_tuning](../../engine/game/src/combat/projectile.cppm), строки
  18–19: gravity scale 0.4, flight lifetime 6 s.
- [physics_system](../../engine/world/src/systems/physics_system.cppm),
  строка 130: default gravity −300 world units/s².
- [Интеграция полёта](../../engine/game/src/combat/projectile.cpp), строки
  178–205: сначала проверяется возраст, затем скорость получает gravity,
  позиция переносится на velocity × dt. Ray дополнительно продлён на tip.
- [Часы](../../engine/physics/src/clock/clock.cppm), строка 12: dt = 1/60 s.

Для default tuning ускорение по модулю 120 world units/s². По неравенству
треугольника для произвольного направления начальной скорости:

```text
|v(t)| ≤ 900 + 120 × 6 = 1620 world units/s
translation_per_tick ≤ 1620 / 60 = 27 world units
first_full_speed_tick ≤ (900 + 120/60) / 60 = 15.033334
first_quick_speed_tick ≤ (220 + 120/60) / 60 = 3.700001
```

Это номинальная математическая оценка; для численной проверки с float32
следует сравнивать с округлённым вверх пределом 27.1, а не с точным равенством
27. Повторение float32-накопления возраста с default dt даёт 359 тиков
интеграции до проверки `age > 6`, но сокращение этого срока не используется
как требование игрового контракта.

У [модели стрелы](../../assets/models/p_arrow/m_root.voxm) depth=16,
pivot.z=1.5, единица модели по умолчанию 1. Поэтому tip=14.5 и длина
существующего ray может достигать номинально 41.5 world units за тик,
хотя перенос самой формы остаётся не более 27. Head collider имеет размер
3×3×4 и центр z=12.5 в [p_arrow](../../assets/prefabs/p_arrow.vox).

`projectile_system::launch` принимает произвольную velocity, а tuning доступен
снаружи. Значение 27 не является глобальным ограничением API; изменение
gravity/lifetime/speed меняет оценку. Линейный cast должен проверять тонкую
цель без предположения, что длина шага меньше её толщины.

## Минимальные authored colliders

Просмотрены все `.vox` внутри `assets/`: найдено 10 явных collider records.
Это не подсчёт derived-model форм, геометрии terrain или runtime-форм тестов.

| Форма | Размер до world transform | Минимальная полная толщина |
|---|---|---|
| [Щит plate](../../assets/prefabs/p_shield.vox), строка 9 | 2×16×10 | 2 |
| [Меч blade](../../assets/prefabs/p_sword.vox), строка 9 | 3×19×5 | 3 |
| Меч pommel, строка 14 того же файла | 4×4×4 | 4 |
| [Стрела head](../../assets/prefabs/p_arrow.vox), строка 9 | 3×3×4 | 3 |
| Кулаки humanoid/skeleton | 6×8×6 | 6 |
| Сундук body | 15×11×11 | 11 |
| Алтарь body | 17×14×11 | 11 |

У сокетов рук [p_humanoid](../../assets/prefabs/p_humanoid.vox), строки
38–42 и 52–56, scale=0.99. Для щита в этой конфигурации толщина 1.98,
для blade — 2.97. Дополнительный scale предков может уменьшить их ещё;
поэтому preflight проверяет фактический transform, а query использует
фактическую толщину, не глобальную константу 1.98.

Текущий default terrain cell size равен 16:
[terrain_generator.cppm](../../engine/world/src/grid/terrain_generator.cppm),
строка 10. В unit-тестах и через API допустимы поля с unit=1. Их детализация
не должна автоматически считаться равной размеру клеток Arena.

## Статические оценки движения меча

Просмотрены position/rotation channels обеих рук во всех `assets/animations/*.voxa`.
Для этих каналов найдены только linear/ease_in/ease_out/ease_in_out с контролями
0/1, scale channels рук отсутствуют. Из
[math.cpp](../../engine/core/src/math/math.cpp), строки 362–384 и 414–436:
производная easing не больше 1 для linear и 2 для остальных найденных easing.

Для соседних position keys берётся `factor × |p1−p0| / Δt`. Для rotation keys
кватернионы нормализуются, кратчайший угол равен
`2 acos(clamp(abs(dot(q0,q1)), 0, 1))`; его делят на Δt и умножают на factor.
Так получаются верхние границы скорости внутри key interval, а не среднее
перемещение между двумя кадрами. Максимумы позиции и вращения могут относиться
к разным клипам, поэтому их сумма заведомо консервативна.

| Величина | Верхняя оценка | Источник |
|---|---|---|
| Position speed руки, clip time | 655.320109 units/s | `a_humanoid_sword_pommel.voxa:14–15`, interval 0.10→0.16, ease_in |
| Angular speed руки, clip time | 83.305980 rad/s | `a_humanoid_enemy_attack_1.voxa:31–32`, interval 0.54→0.60, ease_in_out |
| Радиус position key руки от root | 29.393877 | `a_humanoid_enemy_heavy.voxa:17–18`, position (8,28,−4) |

От центра руки до самого далёкого угла sword blade с учётом socket scale:

```text
r_blade = 0.99 × sqrt(1.5² + 23² + 2.5²) = 22.952206
r_half = 0.99 × sqrt(1.5² + 9.5² + 2.5²) = 9.837931
```

23 — расстояние вдоль blade до дальнего угла: center.y=13.5 плюс half.y=9.5.
Постоянный поворот сокета не меняет этот радиус.

При неподвижном root, без переходов между клипами и процедурных поправок:

```text
D_authored ≤ (655.320109 + 22.952206 × 83.305980) × playback_rate / 60
rate=0.75: D_authored ≤ 32.092202 units/tick; angle ≤ 59.663513°/tick
rate=1.00: D_authored ≤ 42.789602 units/tick; angle ≤ 79.551351°/tick
```

Default `attack_playback_rate=0.75` —
[sword.cppm](../../engine/game/src/moves/sword.cppm), строка 41.
Код также выставляет action rate=1, поэтому в общей оценке использована 1.
Произвольная runtime смена playback rate не ограничена этими числами.

Для отдельной условной оценки добавим default lunge и поворот root:

- Максимальный sword lunge: distance=40, effective seconds=0.15/0.75=0.2;
  функция `2 distance/seconds × (1−progress)` даёт 400 units/s. Источники:
  `sword.cppm:37–41`, [sword.cpp](../../engine/game/src/moves/sword.cpp):19–52.
- Root attack turn=800°/s:
  [drive_tuning](../../engine/game/src/humanoid/body.cppm), строка 56.
- Default whirl: 3 turns, turn_seconds=0.3, rate=0.75; plateau pace=2.5
  turns/s=900°/s. Формула ramp/cruise — `sword.cpp:188–219`.
- Радиус руки с мечом `R=29.393877+22.952206=52.346083`.

Складывая даже несовпадающие максимумы:

```text
D_conditional ≤ 42.789602 + R × radians(800+900)/60 + 400/60
              ≤ 75.341928 units/tick
angle_conditional ≤ 79.551351 + (800+900)/60 = 107.884685°/tick
h = min(2.97, 1.98, 16) / 4 = 0.495
segments ≥ max(ceil(D_conditional/h), ceil(angle_conditional/1°)) = 153
```

Это не гарантированный максимум всей игры. Переходы/fades добавляют изменение
веса смешивания, `body_pose_system` добавляет translation рук, импульсы могут
менять root motion. Доказательства недостаточно, чтобы объявить 153 верхним
runtime пределом.

## Консервативный endpoint envelope и превышение 256

Для query, интерполирующего центр OBB линейно и её ориентацию по кратчайшей
дуге, можно оценить движение без производных отдельного клипа. При root scale=1,
socket scale=0.99 и позициях рук внутри указанной оболочки:

```text
R_center = 29.393877 + 0.99×13.5 = 42.758877
D_endpoint ≤ 2×R_center + π×r_half + Δroot
           ≤ 116.424524 + Δroot
```

Это верхняя граница длины выбранной query-интерполяции между позами. Она не
восстанавливает неизвестный реальный путь между ними и не описывает обороты
свыше 180° без дополнительных входных данных.

При `Δroot≤400/60` получаем 123.091191 units, то есть 249 segments по 0.495.
Но [pose_tuning](../../engine/game/src/humanoid/body.cppm), строка 97, задаёт
`stride_arm_swing_voxels=3`; [body.cpp](../../engine/game/src/humanoid/body.cpp),
строки 752–781, добавляет смещение руки. При разнице этих поправок между концами
до 6 units уже получается:

```text
D_with_adjustment ≤ 116.424524 + 400/60 + 6 = 129.091191
ceil(D_with_adjustment / 0.495) = 261 > 256
```

Это достижение conservative envelope, не доказательство фактической позы,
достигающей всех границ одновременно. Условие на root motion по-прежнему явное;
из кода нельзя вывести универсальный cap для внешних импульсов/teleport.

При voxel unit=1 шаг детализации не больше 0.25. Уже условная оценка 75.341928
потребовала бы 302 segments. Уменьшение scale или добавление более тонкой формы
также может превысить лимит. Поднимать выбранный cap молча нельзя: query
сообщает, какая требуемая точность не достигнута.

## Что означает лимит 65 536 tests

Segment cap сам по себе не ограничивает стоимость всех пар. Для консервативного
расчёта на каждого кандидата резервируем начальный overlap, N segment tests и
до 12 refinement tests:

```text
cost_per_candidate ≤ 1 + N + 12
N=153: floor(65536/166) = 394 кандидата, остаток 132 tests
N=256: floor(65536/269) = 243 кандидата, остаток 169 tests
```

Это предел для изолированного body-candidate пути при таком распределении
бюджета, не обещание поддержать 394 или 243 collider в любом запросе. Terrain
cell tests используют тот же счётчик; дополнительные narrowphase evaluations
тоже расходуют его. Число SAT axes внутри одного pair test фиксируется как
деталь метрики, не считается новым кандидатом. Удвоение числа коллайдеров
на тело не должно исчезать из accounting под группировкой по body.

Реальные candidate counts и их пространственное распределение не измерены.
Нельзя объявить 65 536 достаточным по одному числу тел в сцене. При истечении
бюджета известные hits можно вернуть, но статус не должен доказывать miss или
closest в ещё не проверенной части.

## Воспроизводимый расчёт ключей

Из корня репозитория выполнить следующим Python 3 кодом без зависимостей.
Он только читает ассеты, выводит минимальные размеры, extrema position keys
и верхние оценки скоростей hand channels. Строки кода не являются игровой
инструментацией или заменой runtime замера.

```python
import math
import pathlib

def length(values):
    return math.sqrt(sum(value * value for value in values))

colliders = []
for file in pathlib.Path("assets").rglob("*.vox"):
    collider = None
    for line_number, line in enumerate(file.read_text().splitlines(), 1):
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "entity":
            collider = None
        elif parts[0] == "collider":
            collider = parts[1]
        elif parts[0] == "size" and collider is not None:
            size = list(map(float, parts[1:4]))
            colliders.append((min(size), str(file), line_number, collider, size))
print("colliders", len(colliders), "minimum", sorted(colliders)[:4])

rates = []
positions = []
for file in pathlib.Path("assets/animations").glob("*.voxa"):
    track = channel = None
    groups = {}
    for line_number, line in enumerate(file.read_text().splitlines(), 1):
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "track":
            track = parts[1]
        elif parts[0] == "channel":
            channel = parts[1]
        elif parts[0] == "k" and track in ("hand_right", "hand_left"):
            if channel not in ("position", "rotation"):
                raise ValueError((file, line_number, channel))
            width = 3 if channel == "position" else 4
            values = list(map(float, parts[2:2 + width]))
            easing = parts[2 + width]
            if easing not in ("linear", "ease_in", "ease_out", "ease_in_out"):
                raise ValueError((file, line_number, easing))
            groups.setdefault((track, channel), []).append(
                (float(parts[1]), values, easing, line_number)
            )
            if channel == "position":
                positions.append((length(values), str(file), line_number))
    for (track, channel), keys in groups.items():
        for first, second in zip(keys, keys[1:]):
            elapsed = second[0] - first[0]
            if elapsed <= 0:
                raise ValueError((file, first[3], "non-increasing time"))
            if channel == "position":
                distance = length([a - b for a, b in zip(first[1], second[1])])
            else:
                a = [value / length(first[1]) for value in first[1]]
                b = [value / length(second[1]) for value in second[1]]
                distance = 2 * math.acos(min(1, abs(sum(x * y for x, y in zip(a, b)))))
            factor = 1 if first[2] == "linear" else 2
            rates.append((distance * factor / elapsed, channel, str(file), first[3]))
print("position radius", max(positions))
for channel in ("position", "rotation"):
    print(channel, max(record for record in rates if record[1] == channel))
```

## Обязательные P6 cases из этой оценки

- Стрела с default full launch speed: первый шаг и конец default lifetime;
  тонкая OBB 1.98 units и стена толщиной один voxel. Линейный cast не заменяется
  конечным overlap или предположением о маленьком displacement.
- Отдельно проверяется ray tip extension 14.5 и sweep головки со смещённым
  центром; длина ray не выдаётся за перенос collider.
- Authored hand angular interval и pure rotation меча; новый pose cast объявляет
  approximation/достигнутую детализацию, не точное CCD.
- Синтетический endpoint displacement, требующий 261 segments при h=0.495;
  cap=256 возвращает incomplete, а не полный miss.
- Field unit=1 с путём, требующим более 256 segments; уменьшенный scale и
  collider тоньше нынешнего щита. Детализация вычисляется по реальным входам.
- 153 segments с 394/395 кандидатами и 256 segments с 243/244 кандидатами при
  указанной модели accounting в синтетическом тесте budget counter с заданным
  числом evaluations. В геометрическом запросе early-out может сократить работу;
  эти числа не являются универсальными порогами по количеству объектов.
  Добавить terrain tests и подтвердить уменьшение доступного остатка.
  Проверять реальный счётчик, не только итоговый hit count.
- Сохранять различие unsupported/invalid geometry, budget exhaustion и unknown
  streaming data; неполный closest не объявляется подтверждённо ближайшим.
- Смена damage window/формы и teleport сбрасывают историю по игровому контракту;
  огромный прыжок позиции не должен превращаться в неограниченную работу.

Эти cases и runtime high-water предстоит выполнить в P6/P13. Данная запись
закрывает статическую часть исследования и показывает границы выбранных
лимитов; она не подтверждает прохождение будущего алгоритма или Arena.
