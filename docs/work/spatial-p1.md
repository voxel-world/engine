# P1: каталог и числовая фильтрация

Этап [плана единой физики](../plans/spatial-implementation.md#p1-каталог-категорий-профилей-и-фильтрация).
Основание — [схема P0](spatial-p0-schema.md).
Статус: выполнен, независимые ревью и приёмка пройдены.

## Реализованные контракты

`vw.physics:collision` содержит только числа: `collision_filter`,
`collision_mode`, `collision_response`, проверку инвариантов и чистые helpers.
Категория — один бит; masks block/overlap не пересекаются. `resolve_pair`
разрешает реакции симметрично: ignore выигрывает, затем overlap, block требует
block с обеих сторон. `blocks_physics` дополнительно требует physics-enabled
у обеих сторон. Подписки на события не дают разрешения на взаимодействие.

`matches_query_mask(target, mask)` — направленная фильтрация query-enabled
целей, без встречного разрешения. Ноль означает пустой набор.
`matches_query_profile(source, target, accepted)` требует query-enabled обеих
сторон и проверяет pair response по accepted overlap/block bits. Эти функции
не выполняют поиск геометрии; единый query API появится в P6.

`vw.world:spatial.collision_catalog` читает schema_version 1. Разбор отклоняет
неизвестные поля, повторные JSON keys (включая эквивалентные escaped names),
неверные типы, неполные profiles, неверные имена, неизвестные ссылки, пересечение
masks и конфликт событий с mode. Каталог содержит от 1 до 32 категорий;
единственное зарезервированное назначение — terrain для поля.

`resolve(profile, overrides, collision_target)` компилирует effective filter.
Пустая override mask заменяет прежнюю пустой, `false` остаётся явным override.
Профиль проверяется даже при полном наборе overrides. Collider не может получить
terrain; field обязан получить terrain; виртуальный query source может его
использовать. Номер terrain определяется порядком данных и не закреплён в physics.
`profile`/`resolve`/разбор и remap по именам — холодные операции; будущие
кадровые потребители используют готовые числовые фильтры.

## Подключение и переход

Новый overload `world(voxel_types, collision_catalog)` получает уже валидный
каталог по значению. World хранит его как приватный const member, доступен
только `collisions() const`. Он инициализирован до `add_engine_systems_`;
generic mutable resource API его не открывает. Каталог не меняется при spawn.
Старый overload конструктора получает минимальный каталог: только terrain,
пустой profiles object. Явное назначение профиля активному voxel field будет
подключено вместе с физическими потребителями в P5.

```cpp
auto catalog = ecs::collision_catalog::load(staging_layers_file);
if (!catalog) {
    return std::unexpected{catalog.error()};
}
ecs::world world{voxel_types, std::move(*catalog)};
auto actor = world.collisions().resolve("actor");
```

Этот пример предполагает каталог со schema_version 1, например fixture P0.
Штатный `assets/data/layers.json` пока остаётся старым; новое API не выбирается
по пути файла автоматически. Загрузка старого каталога новым parser даёт
ошибку, а не скрытый fallback.

До P12 прежние systems, приложения, codec и `.vox` 4.3 продолжают использовать
legacy `layer_table` с прежними builtin bits. Новая таблица не подменяет её,
и новые filters пока не управляют старым solver. Это граница миграции:
P4 подключает collider registration, P5 — pair/terrain policy, P6 — queries.
`remap_legacy_layers(mask, source, target)` переводит каждое старое имя явно;
неизвестный source bit или отсутствующая target category возвращают ошибку.
`collision_catalog::remap_mask` делает такой же перевод между новыми каталогами.
Raw integers между каталогами не копируются. Старое query mask=0 field-only
не переносится этой функцией: его адаптер относится к P5/P11.

## Проверки

Изменения собраны в существующей конфигурации `build/release`: Ninja,
MSVC 14.44.35207, vcvars64, AVX2 ON. Команды:

```text
cmake --build build/release --target arena sculptor testbed core_tests asset_tests net_tests physics_tests ecs_tests world_tests game_tests ui_tests gfx_tests -j 12
ctest --test-dir build/release --output-on-failure -j 4
```

Сборка успешна, включая все три приложения. При регенерации потребовался
доступ к существующему cache vcpkg вне workspace. Остались предупреждения
C4127 в неизменённом `lod_system.cpp` и C4456 в неизменённых `outfit.cpp`
и `game/hud/views.cpp`;
новые единицы собраны без предупреждений. `scripts/lint_modules.py` —
0 violations. Новые C++ файлы отформатированы clang-format.

Добавлено 26 test cases: 7 числовой политики, 13 каталога, 6 bootstrap.
Включены 3×3 реакции и симметрия, 16 сочетаний mode, направленные запросы,
строгие JSON типы/version/duplicate keys, ASCII имена, 32/33 категории,
пустые/false overrides, field/collider restrictions, remap и bit31,
неизменяемое владение catalog и отсутствие регистрации новых имён при spawn.

Независимое статическое ревью разделено по авторам: числовую политику и
bootstrap проверил отдельный агент; каталог и его tests — автор числовой
политики, не писавший каталог. Найден и исправлен один compile blocker в
тестовом observer: добавлены `system_name` и `update`, необходимые scheduler.
Проверяющий подтвердил исправление. Других существенных замечаний не осталось.

Артефакты: `out/spatial-implementation/p1-20261031-234248/`,
`release-build.log` и `release-ctest.log`. Полный прогон:
**1421/1421 tests passed, 0 failures, 87.57 s**, включая все 26 новых cases.
Приёмщик независимо сверил 1421 отдельных Passed records и нашёл каждый из
26 новых cases ровно один раз в полном логе. Проверены границы legacy,
версия `.vox` 4.3, API, отсутствие новых hot string lookups и все критерии P1.
Существенных дефектов и незакрытых проверок не осталось.
`verified-sources.json` фиксирует SHA256 изменённых исходников и CMake,
`metadata.json` — конфигурацию и результат прогона.

Ручные проверки приложения не требуются для новых чистых фильтров и parser;
графика и штатные collision consumers в этом этапе не переключаются.
Повторный GPU benchmark не выполнялся: новые функции ещё не включены в
кадровые consumers, порядок и поведение прежних queries/solver не менялись.
