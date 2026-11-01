# Связь сущности с мировой сеткой

Задача: вынести сведения о чанке из `model_component` в отдельный
`world_grid_component`. Имя отражает связь с мировой сеткой и не смешивает
общие модели с terrain-специфичным источником мешинга.

## План и критерии

1. Добавить экспортируемый компонент с `shared_ptr<asset::chunk_volume> volume`.
   Удалить поле chunk и set_chunk из model component и его tracking.
2. Создание чанков и LOD probe явно назначают модель и связь с сеткой.
3. Рендер и мешер читают новый компонент. Same-mesh fast path обновляет
   освещение при переходе grid ↔ обычная модель, освобождая старые ресурсы.
4. Add/edit/remove уведомления адресны и переживают clear_changed до
   публикации, включая поздние изменения перед renderer track.
5. Release-сборка, тесты, независимое ревью и приёмка; парные кадровые замеры
   относительно уже реализованного P2 и native capture ландшафта.

## Контракт

`model_component` содержит модель, asset source и visibility.
`world_grid_component` хранит данные чанка для мешинга и указывает рендеру
на использование мировой сетки освещения при непустом volume. Модельные
границы и физика не требуют этой связи. Автоматического изменения model pointer
при редактировании grid component нет: вызывающий код назначает оба источника
согласованно. Для обычной модели связь снимается явно.

Mesh cache identity не расширяется этим переносом. Смена boundary context
при той же model identity требует инвалидации generation; смена самого
volume обычно сопровождается назначением его shared_voxels. Нулевой volume
использует обычный модельный режим. Компонент создаётся в runtime;
сериализация сцены и форматы voxel assets не меняются.

## Проверки

Статус: реализация, независимое ревью, сборка, тесты, runtime probe и
визуальная проверка выполнены. Performance gate не пройден;
пользовательская приёмка остаётся открытой.
Материалы: `out/world-grid-component/20261101-012628/`.
Замороженный `before-bin/testbed` соответствует текущему P2 перед переносом.
Его сравнение с этой правкой не закрывает прежние открытые performance и
ручные проверки P2 относительно P1.

`build-ctest.log`: Release-сборка Arena, Sculptor, testbed и всех тестовых
целей; 1462/1462 тестов, 0 ошибок, 87.14 s. Добавлены 5 integration cases:
реальный чанк с общей моделью, обычная модель без связи, поздние
add/edit/null/remove после clear_changed, независимое назначение модели,
создание grid component до model component.

После устранения временной копии shared_ptr в mesh request финальный
`final-gfx-build-test.log` подтверждает повторную сборку трёх приложений и
71 gfx case / 64163 assertions. В запрос передаётся const reference;
пустой источник тоже const lvalue, atomic refcount на каждого читателя не
копируется. `lint_modules.py` — 0 violations, `git diff --check` пройден.

При финальном просмотре лога обнаружены новые MSVC C4702 в специализациях
model hooks для grid. Общая ветка перенесена в compile-time `else`, убрав
недостижимый хвост. `final-build-ctest.log` подтверждает повторную сборку
приложений/тестов без новых предупреждений и 1462/1462 тестов за 86.98 s.

`source-manifest.json`: 33 исходных файла, before/after manifests: по 27
runtime-файлов (exe, DLL, SPIR-V). Проверяющий сверил все SHA256.
Служебные shader dependency `.d` не входят в runtime manifests.
Финальные исходники и бинарник после warning fix сохранены отдельно:
`final-source-manifest.json` (33 файла), `final-manifest.json` (27 файлов),
`final-bin/testbed`. Первоначальные manifests не перезаписаны.

Замеры, probe и снимки получены на after-bin до warning-only исправления.
`compare-sections.py` и `warning-fix-sections.json` сверяют PE секции с
окончательным бинарником: layout и payload `.text`, `.data`, `.pdata`,
`.rsrc`, `.reloc` идентичны. В `.rdata` отличаются только 2 байта внутри
PE DebugDirectory; за пределами mapped debug ranges различий нет.
После исключения только DebugDirectory и его payload все section hashes
совпадают. Это подтверждает неизменность исполняемого кода и runtime данных;
warning fix не требует повторной performance серии или визуальных снимков.

Кадровая проверка: Ryzen 9 9950X / RTX 3070, Release, 1280×720, mailbox,
MSAA 4, два кадра в полёте, medium, view-distance 8, parked camera.
Terrain проверяет мировую сетку; crowd — обычные модели (200 bodies,
30 bones, blend 120). На каждую сцену/сторону отброшен отдельный
прогревочный процесс, затем выполнены три чередующиеся пары с 200 warmup
и 2000 measured frames. Скрипт и точные команды сохранены рядом с отчётами.

Диагностическая сцена: `visual-bounds --grid-binding-probe --bounds-angle=0`.
Она оставляет model identity неизменной и переключает только компонент:
local → grid → null volume → grid → remove. Снимки счётчика модельных
occupancy volumes после 30 кадров на settle должны дать B, B−1, B, B−1, B.
В JSON разделе `grid-binding-probe` должны быть 4 transitions, 0 errors,
identity_unchanged и complete. Это проверка владения GPU-ресурсами,
её длительности не используются как performance benchmark.

Фактический `probe/visual-bounds-parked.json`: 77 → 76 → 77 → 76 → 77,
identity_unchanged=true, transitions_checked=4, errors=0, complete=true.
Проверка прошла на after-bin: 600 measured frames и 200 warmup.
Его runtime-эквивалентность final-bin подтверждена PE-сверкой выше.
`shots/before-terrain.png`, `after-terrain.png`, `after-grid-probe.png`
сняты штатным renderer capture; ландшафт и обе модели видны, новых швов или
пропадания геометрии не обнаружено. Фазы sway не синхронизированы для
попиксельного сравнения. CSM sampling этим переносом не проверялся.

`comparison.json` содержит медианы всех stages/systems по 12 отчётам.
Число квадов совпадает: terrain 2217406, crowd 2219547.

| Сцена | Frame p50 до → после, ms | Δ | Frame p99 до → после, ms | Δ |
|---|---|---|---|---|
| Terrain | 0.543 → 0.544 | +0.18% | 0.928 → 0.917 | −1.19% |
| Animated crowd | 2.725 → 2.713 | −0.44% | 4.265 → 4.515 | +5.86% |

Медианный кадр внутри порогов, но полная performance-приёмка не пройдена:
crowd frame p99 превышает 5%, world_update p99 3.132→3.454 ms (+10.28%),
terrain gpu_world_geometry p99 0.387→0.582 ms. В полном JSON сохранены также
остальные превышения стадий, включая light_cache и buffer_pool_update.
Причина p99 изменений не установлена; объявлять их шумом или доказанной
стоимостью именно нового компонента оснований нет. Изменение нельзя
объявлять прошедшим performance gate на основании одного p50.

Независимый source review новых дефектов не обнаружил. Пользовательская
проверка ландшафта и модели остаётся в [ручных сценариях](manual-checks.md#связь-модели-с-мировой-сеткой).
