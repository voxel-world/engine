# Сцены, workload и камера

| Изменение | Сцена | Метрики и контроль |
|---|---|---|
| Установившийся terrain/render | terrain:parked | frame, затронутая стадия; meshing.chunks/quads, пустые очереди |
| Culling/поворот | terrain:spin или orbit | gpu_compute_cull, world_pass_geometry, gpu_frame; одинаковая фактическая дуга |
| Стриминг | terrain:walk | frame, grid_stage/integrate, terrain, очереди; readiness=active |
| Редактирование геометрии | voxel-edits:parked | meshing, frame, очереди; редактируемый объём внутри кадра |
| Запись излучателей | lamp-edits:parked | gpu_light_cache, frame; контроль --inert с той же геометрией |
| Установившийся свет | standing-lights | gpu_light_cull, gpu_world_geometry, gpu_frame; фактические источники |
| Распределение по глубине | clustered-lights | те же стадии; clustered против --cluster-slices=1 |
| Пятна | blob-shadows | blob_grid, gpu_world_geometry; --bodies, геометрия и свет неизменны |
| Физика | physics-pile:parked | systems.physics, frame; things/tossed/walkers/zones/standing, frozen=0 |
| Анимация/ECS | animated-crowd:parked | systems.animation/transform/physics, frame; bodies, bones, entities, grounded, drift |
| Отсев и свет в подземелье | corridors:parked, corridors:spin | gpu_frame, gpu_world_geometry, gpu_compute_cull; `-WorkloadPaths corridors.voxels_written,corridors.lamps`, `corridors.built=true` |
| Точечная интеграция | model-dormancy | отдельные фазы resident/parked/resumed и идентичность ресурсов; не подменяет общую сцену |

Нужные счётчики ищи в JSON текущей сцены, не выводи их из CLI. Подробности
текущего стенда — `apps/testbed/src/scenes/`, список ключей — [опции](options.md).
`-WorkloadPaths` сравнивает стабильные поля фактического содержимого. Для physics-pile
frozen должно быть 0, иначе ускорение может означать, что физика не работает.
Для crowd требуется grounded=bodies и drift=0, если выбран штатный standing сценарий.

`--bones=M` создаёт настоящую глубокую иерархию с M анимируемыми целями на тело;
`--blend=N` включает переходы клипов. Без них результат не покрывает эти ветки.
`--tossed` и `--walkers` меняют работу физики; сравнение только числа things неполно.
Лавовые поверхности и число статических эмиттеров проверяются отдельно от сотни
подвижных источников: эти нагрузки не взаимозаменяемы.

`corridors` строит под рельефом подземелье 8×8 комнат по 24 вокселя: стены
толщиной 1–7 вокселей, проёмы по оси обзора, в каждой комнате лампа, в каждой
четвёртой — огонь. Камера стоит в первой комнате четвёртого ряда и смотрит вдоль
цепочки проёмов; `spin` вращает её на месте. Сцена готова, когда подземелье
построено и его меши собраны; `built=false` в отчёте означает, что рельеф не загрузился.

Радиус источника в standing-lights — `14 × round_reach`. В clustered-lights
источники удерживаются в своих хуторах, поэтому кластеризация по глубине имеет
работу; равномерный редкий свет этого не доказывает. `--no-clusters` — визуальный
контроль правильности и отдельный алгоритмический контроль, а не обычный baseline.

## Камера и readiness

`parked` даёт устойчивый кадр; `spin` вращает, `walk` стримит, `orbit` облетает
цель. `cave` ищет действительную подземную полость, `nod` попеременно смотрит
на сцену/небо. `fly` использует реальные часы и диагностический прибор дыр;
`free` зависит от пользователя. Они не подходят для парного bench comparator.
В bench движущиеся источники шагают по номеру кадра; вне bench — по времени.

Готовность ждёт исходного наполнения и очередей мешей, защёлкивается один раз.
Дальнейшие правки/стриминг не перезапускают прогрев, иначе из измерения исчезла бы
их цена. Отчёт ready_frames нужен для контроля точки старта; ready_ms зависит
от времени загрузки и не обязан быть одинаковым. Одинаковое ready_frames не
заменяет совпадение workload и камеры.

Проверяй JSON `camera pose`: текущие x/y/z, pitch/yaw, far и bounds frustum.
Для предметных сцен все восемь углов bounds должны быть в пирамиде. Pose относится
к концу прогона, а не к кадру PNG; shot имеет свой checkpoint после scene tick.
На parked поза воспроизводима; на движущемся пути comparator дополнительно требует
одинакового ready_frames и конечной позы. При отказе не ослабляй сравнение без
эквивалентного контроля траектории. Снимок пустого неба не подтверждает нагрузку.
