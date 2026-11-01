# P0: исходное состояние и карта реализации физики

Подготовка к [P1–P13](../plans/spatial-implementation.md) на 31.10.2026.
Архитектурное основание — [пространственные взаимодействия](../plans/spatial-interactions.md).
Здесь будущая раскладка явно отделена от проверенного текущего состояния.
Код движка, приложений, тесты и штатные ассеты в P0 не меняются.

Материалы подготовки:

- [Источники геометрии, потребители запросов и граф событий](spatial-p0-inventory.md).
- [Точная схема каталога, overrides, ключей и plainvox 5.0](spatial-p0-schema.md).
- [Статические оценки скорости, толщины и пределов sweep](spatial-p0-precision.md).
- Карта файлов, числовые ограничения и результаты проверки ниже.

## Карта новых файлов и владельцев

Это планируемые пути; перечисление не означает, что файлы уже существуют.
Интерфейсы добавляются в `FILE_SET CXX_MODULES` соответствующего target,
implementation units — в `PRIVATE`. Внешние пользователи импортируют первичный
модуль, а не его партиции.

| Шаг | Новый путь относительно репозитория | Партиция и ответственность |
|---|---|---|
| P1 | `engine/physics/src/collision/collision.cppm`, `collision.cpp` | `vw.physics:collision`: числовые `collision_filter`, `collision_response`, чистая pair-policy. |
| P1 | `engine/world/src/spatial/collision_catalog.cppm`, `collision_catalog.cpp` | `vw.world:spatial.collision_catalog`: каталог профилей и overrides, компиляция имён в фильтры. |
| P2 | `engine/world/src/components/model_component.cppm` | `:components.model`: объявление `model_bounds_component` рядом с моделью; local/tick/shown bounds, выходная revision; пишет `model_system`. Первоначально планировалась отдельная партиция. |
| P3 | `engine/world/src/model_query/model_query.cppm`, `model_query.cpp` | `vw.world:model_query`: тяжёлый модельный ray picking без физического тела. |
| P4 | `engine/physics/src/body/body.cppm` | `:body`: `body_id`, motion, matter, описание тела без неявной коробки. |
| P4 | `engine/physics/src/collider/collider.cppm` | `:collider`: `collider_id`, числовое описание коллайдера; импортирует body/collision/geometry. |
| P6 | `engine/physics/src/query/query.cppm`, `query.cpp` | `:query`: `physics::query_hit`, геометрические ray/overlap/sweep/pose-cast helpers. Не импортирует `:space`. |
| P6 | `engine/world/src/spatial/spatial_query.cppm`, `spatial_query.cpp` | `:spatial.spatial_query`: `ecs::spatial_query`, результат и enriched `ecs::query_hit`; операции предоставляет `physics_system`. |
| P8 | `engine/world/src/spatial/physics_events.cppm` | `:spatial.physics_events`: overlap/contact события, phase/reason. |
| P8 | `engine/world/src/systems/physics_interactions.cpp` | Implementation unit `vw.world`, tracker и публикация существующей `physics_system`, без новой системы. |
| P9 | `engine/world/src/scene/collider_codec.cpp` | Implementation unit существующего scene codec: чтение, запись, preflight. |
| P9 | `tools/migrate_vox_colliders.py` | Явный importer и dry-run до переключения; отдельный output root, проверка новым C++ reader. Штатный cutover — P12. |

`field_id` добавляется в существующую `physics:voxels`. Collider stores,
плотные массивы, slot/generation mapping и body→colliders adjacency остаются
приватными данными `space`; отдельных публичных store-типов пока не нужно.
`collider_description` и его ID принадлежат world: это холодные authored/COW
данные, а не числовое представление для solver. Форму имени каталога можно
выбрать при P1, не создавая второго параллельного реестра категорий.

`physics.cppm` экспортирует новые collision/body/collider/query партиции.
`components.cppm` экспортирует model_bounds; `world.cppm` — model_query,
collision_catalog, spatial_query, physics_events. `:space` импортирует `:query`,
обратного импорта нет. `vw.asset` хранит нейтральные records/tags и не начинает
зависеть от ECS или physics. Игровой owner и зоны повреждений остаются в game.

Существующая `vw.world:spatial` временно содержит layer table/mask/camera pose;
это не сохранение второго пространственного индекса. Финально удаляются
`:components.spatial`, `:systems.spatial`, их файлы и CMake entries.

## Карта изменений существующего кода

| Шаг | Область существующих файлов |
|---|---|
| P1 | `world/spatial/spatial.cppm`, `layers.cpp`, bootstrap `world.cppm/.cpp`, `game/layers`, загрузка каталога приложениями. |
| P2 | `world/systems/model_system.*`, `transform_system.cpp`, `gfx/resource/combined_buffer_pool.cpp`, `blob_buffer.cpp`. Tight mesh AABB в `combined_buffer.cpp` сохраняется. |
| P3 | Извлечение picking из `world/systems/spatial_system.*`, перевод ray tools и selection Sculptor. |
| P4 | `physics/space`, `solver/{solver,touches,bundles}`, `world/components/{collider_component,physics_components}.cppm`, `physics_system.*`, `grid/{chunk,world_grid}`. |
| P5 | `physics/{walker,voxels,contact,space,solver}`, `world/grid/grid_voxels.*`, support/freezing/wake, crowd correction. |
| P6 | Physics/world query contracts, существующий `physics_system.*`, collider-aware raw inspection. |
| P7 | `world/tick_events/*`, `systems/scheduler.*`, `world.*`; расширяется существующая шина. |
| P8 | `physics_system.*`, scheduler barriers и `game/game.cpp`. |
| P9 | `asset/serial/{vox_format,serial}.*`, world scene codecs/serial/instantiate/variants, file service Sculptor. |
| P10 | Sculptor services, `set_colliders_operation.cpp`, `collider_panel.cpp`, component drawers, MCP node read/write/description. Существующих партиций редактора достаточно. |
| P11 | Game strike/projectile/push/rules, camera, senses, interaction; particles, Arena/testbed/debug. |
| P12–P13 | Aggregators, CMake, assets/schema cutover, tests, docs/skills и удаление legacy adapters. |

Особые зависимости: P4 переводит raw inspection на collider IDs одновременно
с разделением тела и геометрии. Warm-start/contact keys включают поколения
коллайдеров и features. Нельзя оставить `box_of(body)` с неявным выбором первой
коробки. Щит не регистрируется дважды; четыре independently posed driven slots
physics-pile требуют явных bindings, а не превращения walker в compound dynamic.
Подробности и источники — в инвентаризации.

Для будущего проектного mapping фиксируются следующие имена профилей
(это данные проекта, не engine-reserved имена и не новые C++-типы):

| Источник из инвентаризации | Профиль при миграции |
|---|---|
| Terrain provider | `terrain` |
| Walker/корень бойца; root animated-crowd | `fighter_body` |
| Derived torso/head/limbs, независимые driven части physics-pile | `fighter_part` |
| Authored fist, blade/pommel надетого оружия | `weapon` |
| Единая plate щита с принимающей и атакующей игровой привязкой | `shield` |
| Loose drop, pile things | `loose_item` |
| Flying/nocked arrow query geometry | `projectile` |
| Стрела после фиксации в земле | `fixed_item` |
| Мебель, chest/altar, crate particle-storm | `fixture` |
| Camera virtual query source | `camera` |

Model-only decoration не получает профиль/коллайдер. Scratch загрузка boxes
стрелы заменяется чтением description без регистрации. Shown-child dropped
предмета не наследует активный `weapon`: геометрия входит в описание одного
loose body с профилем `loose_item`, отдельная визуальная entity остаётся моделью.
Collider, одновременно ударяющий и принимающий удар, имеет один профиль и ID;
игровые зоны/окна не кодируются дублированием collider.

Полные masks этих проектных профилей и game bindings реализуются и проверяются
в P1/P9/P11 по таблице существующих реакций. Пример JSON схемы — небольшой
самодостаточный fixture, а не уже включённый полный проектный каталог.

Планируемые новые tests: `tests/physics/{collision_filter,collider,query}.test.cpp`,
`tests/world/{collision_catalog,model_bounds,model_query,physics_events}.test.cpp`.
Расширяются существующие space/solver/walker/tick_events/collider/scene/fixture/
shown/game suites. Отдельный Sculptor test target пока не вводится: чистая
семантика проверяется world/asset tests; UI/MCP/undo — staging smoke P10 и
ручная проверка. Выделение editor logic в тестируемую библиотеку требует
отдельного обоснования, а не входит скрыто в P0.

## Bootstrap и безопасные границы

World получает полностью проверенный каталог и явное назначение профиля поля
до регистрации коллайдеров и установки потребителей. Пустой headless world
допускает только reserved terrain и пустой profiles object; создание контента
требует явного профиля. Неизвестные имена не создаются через auto-ensure.

Открытие, instantiate, variant и editor services сначала проверяют полную
конфигурацию, затем атомарно меняют document/world. Изменение структуры,
профилей, геометрии и active state выполняется на безопасной границе между
physics/query/publication проходами; никаких сохранённых pointers в событиях.
Во время solve/tracker и чтения borrowed query buffers структурная мутация
запрещена. Владение COW, key lifecycle, staging reader/writer/catalog и MCP
asset-root guard конкретизированы в схеме.

## Начальные бюджеты

Это выбранные конфигурационные потолки первой реализации, **не измеренные
high-water текущего движка**. Новые tracker/retention ещё отсутствуют, поэтому
P0 не может измерить их occupancy. P4/P7/P8 обязаны записывать фактическое
потребление и проверить потолки на целевой нагрузке до финальной приёмки.
Частота fixed step сейчас 60 Hz; до пяти owed steps за кадр.
Исходные нагрузки — 200 бойцов/7000 entities в crowd, heap 100/300 и 16 384
частиц в CPU bench. Число entities/частиц не равно числу tracked collider pairs.
Уже 300 полностью попарно пересекающихся коллайдеров дают 44 850 пар,
превышая выбранный cap: это необходимый overflow-тест, а не обещанная
поддерживаемая конфигурация. Лимиты задают контролируемый отказ и ограниченную
память; достаточность для игрового сценария проверяется будущим high-water.

| Область | Стартовое ограничение |
|---|---|
| История событий | До 60 fixed ticks; count/bytes cap может вытеснить раньше, observer получает gap. |
| Каналы | 64/world, до 16 384 retained records/channel, суммарно 65 536/world. |
| Новые события | До 8 192 records/tick/world; пять тиков — до 40 960, публикация на каждом tick. |
| Event slot | До 256 bytes с payload/header/alignment; retained 16 MiB + pending 2 MiB, descriptors/index ceiling 64 KiB. Heap payload не обходит accounting. |
| Активные tracked pairs | 32 768; slot до 64 bytes; current+previous до 4 MiB. Подписчики не дублируют пару. |
| Candidate pair scratch | 262 144 пары из двух 8-byte generational IDs, до 4 MiB. |
| Query candidates/output | 65 536 collider IDs / 4 096 hits; до 0.5 MiB каждый при hit ceiling 128 bytes. |
| Voxel block | До 262 144 occupancy cells за одно пакетное чтение; длинный cast не материализует весь swept AABB. |
| Work scratch | 32 MiB/world суммарно, включая contact preparation; не на каждый vector. |

Persistent contact/warm-start caches учитываются отдельно по record size/cap,
а не прячутся в overlap budget. Размеры проверяются перед реализацией;
неподходящий event type отклоняется конфигурацией.

Обычный query при исчерпании возвращает incomplete/truncated с причиной.
Movement не трактует это как свободный проход. Переполнение simulation/pair
scratch или critical batch, вытеснение обязательных gameplay facts переводит
world в faulted: дальнейшая симуляция запрещена. Это fail-stop ошибочного
тика, не обещание rollback уже выполненного solve. Observer history допускает
явный gap/resync; snapshot не восстанавливает transient damage.

## Точность запросов движения

Линейный cast OBB против snapshot OBB/voxel cell — continuous SAT по интервалам
разделяющих осей; гарантия не зависит от толщины sampling step. Это требование
нового P6, а не характеристика текущего sweep.

Pose cast с вращением имеет явно обозначенную ограниченную аппроксимацию:
не более 1°/segment и перемещение любого угла не более четверти минимальной
полной толщины source/target либо voxel cell size, до 256 segments, до 12
уточнений hit interval, линейный порог 0.01 world unit и 65 536 narrowphase
pair/cell tests/query. Pure rotation, zero path и начальный overlap имеют
явные результаты. Если resolution не достигается в бюджете — incomplete,
а не miss. Гарантия относится к snapshot целей; CCD двух движущихся сторон
не входит в первый срез. Проверка самого быстрого оружия и тонкой геометрии
остаётся обязательным P6 acceptance case, даже если средний benchmark быстрый.

Статическая проверка текущих данных нашла 10 authored collider records;
минимальная толщина — shield plate 2, с socket scale 0.99 — 1.98 world unit.
Номинальный default arrow travel ограничен сверху 27 units/tick, существующий
ray с tip — 41.5; публичный launch/tuning не имеют такого общего speed cap.
Для меча условная оценка без полного blending требует 153 segments, более
консервативная endpoint envelope с процедурными поправками — 261, выше cap256.
Это верхние статические оценки, не наблюдённые максимумы: нет обещания, что
такой кадр действительно возникает. Полные формулы, условия, источники и
P6 cases сохранены в precision-документе. Следовательно, incomplete при
исчерпании — часть обязательного контракта, а достаточность выбранного бюджета
не объявляется доказанной для всех игровых движений.

## Исходная сборка и тесты

Исходный HEAD: `a118269a02a44ab19094e7f7cfd63a4996a2e85c`.
Пользовательские незакоммиченные изменения docs/skills/tools сохранены;
engine/apps/assets/tests не откатывались и в P0 не менялись.

Проверена существующая `build/release`: Ninja, MSVC 14.44.35207,
`CMAKE_BUILD_TYPE=Release`, AVX2/apps/gfx/tests ON, fuzzers и warnings-as-errors
OFF, vcpkg triplet `x64-windows`. Сборка выполнена в `vcvars64.bat`:

```text
cmake --build build/release --target arena sculptor testbed core_tests asset_tests net_tests physics_tests ecs_tests world_tests game_tests ui_tests gfx_tests physics_bench
ctest --test-dir build/release --output-on-failure -j 4
```

Сборка успешна. **1395/1395 tests прошли**, 0 failures, 87.83 s.
Исходных ошибок не найдено. Отдельная headless-конфигурация, sanitizers,
fuzzers и Linux в P0 не запускались; успех full Release не подтверждает их.

Артефакты: `out/spatial-implementation/p0-20261031-232330/`:
`release-build.log`, `release-ctest.log`, `binary-manifest.json`,
`baseline-bin/testbed/` с runtime DLL/shaders и отдельный
`baseline-bin/physics_bench.exe`. SHA256 manifest позволяет отличать эти
сохранённые бинарники от будущей пересборки.
`metadata.json` и `build-options.txt` сохраняют окружение и cache options.
Полные примеры схемы извлечены в `schema-fixtures/example-1.json` и
`example-2.vox`; JSON прошёл синтаксический разбор, `.vox` пока является
входом для будущего reader, а не прошедшим runtime roundtrip fixture.

## Release baseline

Протокол: Ryzen 9 9950X, 16 cores/32 logical; фактически выбранный GPU —
RTX 3070 (в машине также установлена RTX 3090), driver `32.0.16.1088`.
Release, 1280×720,
quality medium, view-distance 8, present unbound (проверяется фактический
mailbox), MSAA 4×, два frames in flight. Камера parked во всех сценах;
фиксированный bench delta 1/60. Seed CLI отсутствует, не используется.

На сцену — отдельный выбрасываемый запуск, затем три measured процесса:
200 warmup frames + 2000 samples каждый. Physics bench запускается отдельно
от GPU серии и CTest; нагрузочные процессы между собой не перекрываются.
Скрипт запускается через `&` с массивом `-Extra` в том же PowerShell процессе.
У `run.ps1` есть `exit`, поэтому внешняя серия изолирует каждый вызов в дочернем
PowerShell через encoded command; массив не передаётся как CLI `-Extra`.

Пример одного измеренного запуска (из корня репозитория; для следующих двух
меняются output run и `Warmups=0`):

```powershell
& .agents/skills/render-bench/run.ps1 -Runs @('animated-crowd:parked') -OutDir 'out/spatial-implementation/p0-20261031-232330/render/run-1' -ExeDir 'out/spatial-implementation/p0-20261031-232330/baseline-bin/testbed' -Frames 2000 -Warmup 200 -Warmups 1 -TimeoutSeconds 300 -Extra @('--present=unbound','--quality=medium','--view-distance=8','--bodies=200','--bones=30','--blend=120')
```

| Сцена | Дополнительные аргументы |
|---|---|
| terrain | `--camera=parked` |
| animated-crowd | `--camera=parked --bodies=200 --bones=30 --blend=120` |
| blob-shadows | `--camera=parked --bodies=200` |
| physics-pile | `--camera=parked --things=100 --tossed=10 --walkers=10` |
| voxel-edits | `--camera=parked --voxels-per-frame=1` |

`things` относится к каждой куче, а не к общему числу тел. Фактическая
конфигурация и scene-ready сверяются с логами/отчётами. Сырые JSON/TXT лежат
в `render/run-{1,2,3}`. Это исходная точка, вывода о регрессии пока нет.

Все 15 measured GPU-процессов завершились успешно; в каждом подтверждены
mailbox, Release, 2000 samples, GPU, stand и параметры нагрузки. Ниже медиана
трёх process-level значений; p99 — медиана трёх p99, не объединённый percentile.

| Сцена | Frame p50, ms | Frame p99, ms | World p50, ms | Physics p50, ms |
|---|---|---|---|---|
| terrain | 0.575 | 1.833 | 0.008 | 0.004 |
| animated-crowd | 2.813 | 3.868 | 2.040 | 0.167 |
| blob-shadows | 0.690 | 1.876 | 0.038 | 0.003 |
| physics-pile | 0.553 | 1.709 | 0.154 | 0.141 |
| voxel-edits | 0.600 | 1.777 | 0.007 | 0.003 |

Frame p50 по процессам: terrain 0.575/0.606/0.552; crowd
2.813/2.864/2.785; blobs 0.690/0.690/0.698; pile 0.555/0.553/0.551;
edits 0.598/0.619/0.600 ms. Ready frames соответственно:
698/655/603, 725/776/764, 643/714/646, 676/622/641, 631/637/582.
Для статических сцен quads совпали между процессами: terrain 2 217 406,
crowd/pile 2 219 547, blobs 2 217 412. У edits совокупный meshing counter
12 864 424/12 864 911/12 863 329: потоковая правка и readiness дают небольшой
разброс. После изменения сравнивать edits вместе с removed/meshes_per_edit,
а не объявлять точное равенство workloads. Parked исключает различие дуг камеры;
вариации timing/готовности всё равно учитываются при парном сравнении.

`physics_bench.exe` не имеет argv: запускается без флагов. Входы зашиты:
6×6 columns, 16 units/voxel, 4096 queries, 7 внутренних repeats, heaps 100/300,
particle storm и edits. Выполнены один discarded процесс (`physics-bench-0.txt`)
и три measured (`physics-bench-{1,2,3}.txt`), все exit 0. Медианы process-level
solver timings: heap100 walked 0.087 ms/step; heap300 settle 0.432 ms/step;
heap300 walked 0.421 ms/step. Particle storm 0.258 ms/step, dug 0.309 ms/step,
edit.dig_and_fill 360.3 ns/op. Полный набор ray/touch/sweep/lookup/solver
результатов, checksums и внутренний min/max сохранён в исходных логах.
У короткого voxel ray третий процесс дал 266.7 против 170.7/170.1 ns/op
при одинаковом checksum: это timing outlier, не изменение геометрии.
Оценка последующих изменений должна учитывать разброс и парное чередование,
а не сравнивать один самый быстрый или самый медленный процесс.

Замеры не включали новый precision алгоритм или будущую шину: они дают
воспроизводимую исходную нагрузку. Управление пользовательскими приложениями
не требовалось; запускались только выделенные benchmark-процессы.

## Ревью и приёмка подготовки

Инвентаризацию независимо сверил агент, не писавший её; замечаний по источникам
геометрии и графу десяти production-каналов не осталось. Схему проверил другой
агент: исправлены два замечания — reconciliation использует полный entity
handle с world scope, а model_bounds использует точную model matrix без
повторного voxel scale.
Исправлены также отставшая строка статуса плана и этап создания importer:
он готовится в P9, а штатный cutover выполняется в P12. Проверяющий подтвердил
исправления и соответствие schema/map критериям P0.

Precision-документ независимо сверен с easing/projectile/tuning/pose исходниками;
пересчитаны радиусы, 153/249/261/302 segments и остатки test budget.
Существенных дефектов не обнаружено. Встроенный read-only Python расчёт также
выполнен из текста документа: extrema совпали. Runtime high-water и прохождение
будущих P6 cases остаются задачами P6/P13, а не незакрытой подготовкой P0.

Сборку, все 1395 отдельных Passed test records, 15 measured JSON, aggregate
timings, CPU medians и 52 SHA256 сохранённых файлов независимо проверил агент,
не выполнявший эти запуски. Сверены фактические CMakeCache options и отсутствие
изменений engine/apps/assets/tests. Дополнительно проверены локальные ссылки,
whitespace новых документов и синтаксис JSON fixture; `git diff --check` прошёл.
Это проверка подготовки, а не приёмка ещё не реализованной физики.
Итог: подготовительный P0 выполнен и прошёл независимое ревью/приёмку.

Дальше — P1: чистая числовая pair-policy и строгий каталог категорий/профилей.
Ручная приёмка Arena/Sculptor в P0 не требовалась: контент и поведение не менялись.
