# P2: визуальные границы без коллизий

Этап [плана физики](../plans/spatial-implementation.md#p2-отделить-visual-bounds-от-collision).
P1 зафиксирован коммитом `d10b9e4c`; его бинарник testbed сохранён для сравнения.
Статус: реализация, независимое ревью, сборка и тесты выполнены;
визуальная проверка агентом выполнена. Performance gate не пройден;
пользовательская приёмка открыта. P2 пока не закрыт.

## Границы и порядок обновления

`model_bounds_component` — выход `model_system`, а не описание физической
геометрии. Он содержит raw local bounds `[0,model.size]`, `raw_tick_bounds`, tick/shown bounds,
valid и revision. Полная `model_matrix` учитывает pivot, всю иерархию, поворот,
отрицательный и неравномерный scale. Дополнительного grid voxel scale нет:
он уже задан transform чанка.

Raw tick AABB хранится отдельно от консервативного sway envelope. Вычитание
padding обратно не используется: при scale `(1e8,1e-8,1)` оно теряло бы ось
толщиной `6e-8` из-за округления float. Прежний spatial index читает готовый raw
кэш после model system, сохраняя collider union; hidden-модели используют
прежний fallback. Это исключает повторный покадровый обход восьми углов модели
в двух системах, пока legacy index ещё не удалён.

Очищенный указатель модели считается отсутствием геометрии в legacy index.
Удаление transform ставит spatial request; следующий update удаляет прежний
proxy и обнуляет bounds. Если у очищенной модели остаётся независимый collider,
он продолжает участвовать в запросах. Эти переходы покрыты regression cases.

В логе остаются диагностические read-before-write сообщения между LOD и
transform; такое сообщение было и в исходном P1. В P2 может появиться также
writer=model, поскольку refresh вызывает transform settlement. Реестр
дедуплицирует комбинацию reader/writer на всю жизнь мира, поэтому одно сообщение
не доказывает, что ситуация ограничена запуском. Это не сверка корректности
всех стадий LOD и не заявление об устранении прежних диагностик расписания.

Кэш обновляется по dirty requests модели, tick transform и shown transform;
поклеточного обхода или обхода всех моделей в кадре нет. Модель без spatial
и collider получает визуальные границы; collider-only объект их не получает.
Смена модели, скрытие, очистка и удаление transform инвалидируют кэш.
`valid` учитывает видимость модели: это визуальное состояние. Будущая физическая
геометрия `model_bounds` не должна отключаться из-за этого флага; она разрешает
raw размеры и pivot независимо от визуальной видимости.
Writer transform использует `model_present` в собственных world/moving outputs:
при публикации tick/shown позы ставит bounds request только entity с модельным
компонентом. Бит поддерживают только lifecycle hooks и пути создания transform;
`set_model(nullptr)` и hidden сохраняют component-presence. Проверки sizeof
подтверждают прежние размеры 136/128 байт: использован existing padding.
Две общие зависимости transform/shown→bounds удалены; model→bounds остаётся.
Так кости без моделей не проходят дополнительный поиск в sparse bounds pool.
Raw `registry.notify_changed` после обходной правки output не является
поддержанным способом изменения позы: используются world.edit и transform writer.

Поздние правки приложения выполняются после `world.show`, поэтому
`renderer::track` сначала вызывает `model_system::refresh_bounds`, затем читает
changed sets. Интерполяция повторяется только при pending transform, относящемся
к модели: правка отдельного viewer не запускает второй обход всей moving crowd.
Dirty descendants уже поставлены системой transform при правке предка.

Общая mutable модель может иметь несколько владельцев. Изменение через
`world.edit<model_component>` адресно инвалидирует всех её владельцев через
обратный индекс. Его ключ — указатель модели, независимый от изменяемого asset
identity; entity membership учитывает generation и снимается при удалении/rebind.
Индекс использует приватные плотные buckets, открытый hash slots и reuse свободных
записей. Стабильная entity membership проверяется до hash; подписчики обходятся
один раз за settle через stamp bucket. Смена identity, совпадение numeric ID разных
пулов и rebind с одновременной мутацией не меняют key владельцев.
Прямые записи через внешний shared_ptr без уведомления мира остаются вне
существующего контракта `world.edit`; новый кэш не вводит polling всех моделей.

## Потребители рендера

`combined_buffer_pool` использует model visual bounds для приоритета загрузки,
сохранённых областей и old/new invalidation теней. В `engine/gfx` больше нет
чтений `spatial_component` и `spatial_bounds_component`. Legacy spatial index
пока существует для остальных потребителей и будет удалён последующими этапами.

При очистке/удалении модели и готовом пустом mesh освобождаются прежние
allocation/volume и инвалидируется старая область. Swap удаления проверяет
наличие модели/transform, прежде чем переписывать перемещённый instance.

GPU AABB остаётся плотным AABB готового mesh, преобразованным полной shown
матрицей. Общий CPU envelope не заменяет mesh reach. Layout GPU буферов,
флаги упаковки, descriptors и GLSL не менялись. Выделен чистый
`gfx::mesh_instance_bounds`, используемый production upload и unit tests.

## Запас на процедурное движение

Без cached material-presence в asset безопасный CPU envelope добавляет по
мировым осям `S=length(model_matrix.col0)` ко всем моделям. Это консервативный
резерв; raw local bounds остаются без padding. Renderer ограничивает конечную
амплитуду sway диапазоном −1…1; нечисловая амплитуда отключает sway.
Остальные параметры transform/wind предполагаются конечными.

Шейдер сдвигает вершины по мировым осям; один local voxel padding недостаточен
при неравномерном масштабе. Старый запас GPU mesh reach сохраняется, а для
swaying allocation добавляется недостающий world reserve. CPU-only флаг sways
сохраняется при allocate/write mesh. Для линейной части матрицы B, raw half h:

```text
S = length(B.col0)
L_i = sum_j(abs(B_ij))
old_reach_i = (abs(B) * h)_i + L_i
extra_i = max(0, S - L_i)
new_reach_i = (abs(B) * h)_i + max(L_i, S)
```

`windAt` ограничен по x/z единицей, по y — 0.35; trilinear interpolation
сохраняет эти bounds. При `abs(amplitude)<=1` смещение каждой координаты не
больше S. Формула сохраняет прежний запас и покрывает сдвиг после shear/scale.
Для обычного terrain B=sI выполняется L_i=S: AABB не увеличивается.
Несгибающиеся mesh не получают дополнительный GPU запас.

## Пятна тени

`blob_shadow_component` хранит authored anchor и local height независимо от
collider. Anchor преобразуется полной shown matrix, height — длиной transformed
local Y. Radius/fall остаются в мировых единицах. `use_model_bounds` явно
выбирает bottom-center/height только собственной модели, без агрегации потомков.
При отсутствии пригодной модели helper использует authored fallback.

Старые источники переведены на явные параметры с сохранением прежней формы:

| Источник | Anchor | Height |
|---|---|---|
| Бойцы Arena | `(0,-0.5,0)` | 28 |
| Animated crowd | `(0,0,0)` | 24 |
| Blob-shadows | `(8,0,8)` | 40 |

Это также не позволяет CPU sway padding изменить прежний blob benchmark.
VFX сохраняет и восстанавливает весь компонент; regression проверяет новые поля.

## Проверки и материалы

Артефакты: `out/spatial-implementation/p2-20261031-234845/`.
`before-bin/testbed` и `before-manifest.json` сохраняют P1; after-bin и
`after-manifest.json` — первая P2-итерация. Финальный бинарник —
`compat-after-bin/testbed`, manifest `compat-after-manifest.json`.
В каждом manifest 51 файл, SHA256 сверяются при приёмке.
`release-build.log` подтверждает Release-сборку Arena/Sculptor/testbed и всех
тестовых целей. Финальный `compat-build-ctest.log` содержит повторную проверку
после исправления legacy lifecycle.
Release build успешен; 1457/1457 тестов прошли за 87.00 s, ошибок нет.
Добавлены 36 cases:
26 model bounds/lifecycle/shared owners/legacy raw adapter/writer routing, 7 blob,
3 GPU mesh bounds; существующий VFX case проверяет сохранение новых полей.
`scripts/lint_modules.py` — 0 violations.

В первоначальном прогоне две новых проверки blob имели неверный знак поворота
в ожидаемых числах. Ожидания сверены с `euler_to_quat`, исправлены и проверены
повторной полной suite; production helper не менялся. Исходный лог сохранён
как `release-ctest-initial.log` отдельно от успешного.
Промежуточные успешные прогоны сохранены отдельно; они не подменяют финальный
результат. Дополнительные regressions проверяют потерю уведомления о transform
после конца кадра и повторное использование entity index при незавершённой
правке модели. Fixed-angle probe теперь неподвижен после первого кадра,
поэтому постоянное обновление позы не маскирует invalidation удаления.

Первая парная серия дала на crowd frame p50 2.662→2.838 ms (+6.6%): новый
кэш добавлялся к прежнему повторному расчёту spatial. Исключены промежуточные
4×4 произведения в bounds helper; затем legacy-потребитель переведён на raw
кэш. Эти шаги сохраняют арифметику полной model matrix; reference tests не
заменены на саму production-формулу. Первоначальные отчёты `before/after` и
бинарники сохранены отдельно от финального сравнения `before-presence/after-presence`.
Попытка вынести ECS pool lookup из цикла улучшила model timing, но ухудшила
общий frame; эта микрооптимизация исключена. В выборе реализации учитывается
весь кадр, а не улучшение одной стадии.

Замеры выполнены на Ryzen 9 9950X и RTX 3070, Release, 1280×720,
mailbox, MSAA 4, два кадра в полёте, medium, view-distance 8, parked camera.
Для каждой стороны/сцены сначала отброшен отдельный прогревочный процесс;
затем выполнены три чередующиеся пары, 200 warmup и 2000 measured frames.
Crowd использует 200 bodies, 30 bones, blend 120; blob — 200 bodies.
Число квадов совпадает между сторонами: terrain 2217406, crowd 2219547,
blob 2217412. Бинарники P1 и P2 используют одинаковые ассеты и shaders.

Последняя промежуточная серия `presence-comparison.json` дала crowd frame p50
2.638→2.732 ms (+3.56%), p99 3.442→3.504 ms (+1.80%), GPU geometry
0.505→0.523 ms (+3.56%). Terrain frame p50 0.554→0.555 ms, blob
0.683→0.684 ms. Crowd превышает пороги 2% для p50 и 3% для GPU stage;
вариант нельзя называть perf-neutral. GPU duration зависит также от подачи
кадров CPU: эти числа не доказывают увеличение shader work.
Окончательная серия после legacy lifecycle guard сохраняется отдельно в
`before-compat/after-compat` и `compat-comparison.json`.

Медианы окончательной серии, ms:

| Сцена | Frame p50 до → после | Δ | Frame p99 до → после | GPU geometry p50 до → после |
|---|---|---|---|---|
| Terrain | 0.542 → 0.543 | +0.18% | 0.931 → 0.944 | 0.371 → 0.370 |
| Animated crowd | 2.693 → 2.737 | +1.63% | 4.086 → 3.950 | 0.544 → 0.495 |
| Blob shadows | 0.672 → 0.674 | +0.30% | 1.100 → 1.078 | 0.479 → 0.481 |

В этой серии общие frame p50/p99 укладываются в пороги. Воспроизводимость
crowd между сериями не позволяет заменить предыдущую регрессию заявлением
об устойчивой perf-neutral работе: unchanged P1 p50 изменился с 2.638 до
2.693 ms, а GPU geometry — с 0.505 до 0.544 ms. Обе серии сохранены.
Lifecycle guard не содержит оптимизации steady-state расчёта visual bounds.

Независимый аудит всех stages/systems во всех 18 JSON обнаружил превышения
GPU p99 и в окончательной серии. Для отделения округления малых стадий
проверяющий отдельно выделял абсолютный прирост не меньше 0.02 ms:

| Сцена / стадия | p99 до → после, ms | Δ |
|---|---|---|
| Crowd / gpu_frame | 1.377 → 1.462 | +6.17%, +0.085 ms |
| Crowd / gpu_world_geometry | 0.906 → 0.987 | +8.94%, +0.081 ms |
| Terrain / gpu_world_pass | 0.525 → 0.640 | +21.90%, +0.115 ms |

Таким образом, окончательный performance gate также не пройден, несмотря
на проходящие общие frame p50/p99. Причина разброса GPU durations не
установлена; при неизменных shaders и числе квадов это нельзя автоматически
приписать дополнительной работе шейдеров или исключить из приёмки как шум.
Новая стадия model стоит 0.062 ms p50 / 0.104 ms p99 на crowd;
legacy spatial стал дешевле, эти затраты входят в общий world/frame.

Независимая приёмка проверила исходники, тесты, manifest и native captures;
её вердикт — требуются исправления по performance gate. Пользователь может
отдельно принять измеренную цену архитектурного изменения; такого решения
пока нет. Переход к P3 не означает автоматического закрытия P2.

Финальные native captures находятся в `shots/` с префиксом `compat-`:
angle35, edge, clear, empty,
no-transform, no-models и matched before/after blob-top/crowd-view.
Они подтверждают видимость model-only объектов, независимость от большого
collider и удаление геометрии при lifecycle переходах; фазы анимации не
синхронизированы для попиксельного сравнения.
Проверка `--verify-lights=30` на предыдущем presence-бинарнике в отдельном
600-frame запуске дала 0 расхождений
по наборам и счётчикам sources/bodies (26 проверенных кадров каждого типа,
574080 сравнённых clusters). Это проверка корректности, не замер скорости.
CSM sampling не проверен: `shaders/voxel.frag` содержит `SHADOW_ENABLED 0`.
Runtime-переключатель Shadows не включает скомпилированный sampling;
соответствующий ручной сценарий остаётся условным для диагностической сборки.

Новая сцена `visual-bounds` создаёт платформу и две длинные модели без spatial.
У синей есть огромная authored collider box, не влияющая на её визуальную
границу. Позы меняются в application render после track и применяются к
следующему кадру; сцена не доказывает same-frame применение этих правок.
Для правок application update перед track предусмотрен refresh и unit tests.
Фиксированный угол задаётся
`--bounds-angle=<degrees>`. После 60 кадров опции `--bounds-clear`,
`--bounds-empty`, `--bounds-remove-transform`, `--bounds-remove-models` проверяют
соответствующие lifecycle переходы. `--shot=<absolute.png>` использует штатный
renderer capture и закрывает testbed после сохранения кадра.

Ручная приёмка пользователя остаётся отдельной: сценарии записаны в
[списке проверок](manual-checks.md). Снимки агента и unit tests не являются
подтверждением пользовательской приёмки.
