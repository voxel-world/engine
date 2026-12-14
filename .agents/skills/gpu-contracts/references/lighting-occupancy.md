## Набор источников и пятен

Одна раскладка на четыре привязки
(`renderer::create_point_lights_descriptor_set_layout`): в `lighting.comp` и
`light_candidates.comp` это `set = 3` (объявления источников — `shaders/include/light_pool.glsl`
под `LIGHT_POOL_SET`, пятен — `world_lighting.glsl`), в `light_cull.comp` — `set = 1`.
Наборы на кадр в полёте выделяет `light_source_pool`.

| Привязка | GLSL | Пишет C++ |
|---|---|---|
| 0 | `LightSources` | `light_source_pool::record_uploads` (буфер постоянный, дескриптор пишется при создании) |
| 1 | `Blobs` | `blob_buffer::write_binding_` |
| 2, 3 | `BlobCounts`, `BlobIndices` | `light_grid::rebuild_frame_` (`blob_counts_binding`, `blob_indices_binding`) |

Списков источников по кластерам нет: точечные источники попадают в прямой свет
через кандидатов страниц (раздел «Кандидаты страниц»), а кластерный отсев остался
только для пятен.

- `gpu_light_source` (`resource/light_source_pool.cppm`) ↔ `LightSource` в
  `light_pool.glsl`: std430, 64 байта, все координаты — абсолютные воксели мира.
  Записи — только точечные источники сущностей (`light_component`), не больше
  `dynamic_capacity` (256); статические излучатели живут в дереве (раздел «Дерево
  излучателей»).
  - `low`, `high` — коробка; у точки оба равны точке.
  - `kind` — `light_source_kind::point` (1) ↔ `LIGHT_KIND_POINT`; `cluster` (0) ↔
    `LIGHT_KIND_CLUSTER` пока остаётся в перечислении и шейдерах.
  - `reach` — `range` сущности в вокселях; `reach <= 0` — пустая запись.
  - `centre` — сама точка; `power` — 1; `radiance` — 1 (путь сравнения: у
    `light_component` нет ни цвета, ни яркости).
- Радиус влияния — `reach` плюс половина диагонали коробки вокруг её середины
  (`light_source_centre`, `light_source_reach` ↔ `lightSourceCentre`,
  `lightSourceCullRadius`); вес источника для страницы кандидатов нулевой, только если
  страница дальше этого радиуса. Вклад в точку — `lightSourceAt`:
  `power · cos · (1 − (d/reach)²)² / max(d², 1)`, ноль при `d ≥ reach`.
  `ubo.point_lights_count` — число записей (`light_source_pool::span`).
- `blob_data` ↔ `BlobData` в `world_lighting.glsl`: `position_radius` (xyz ноги,
  w радиус пятна), `params` (x fall, y strength, z height, w reach), `cull_a` (xyz верх
  колонки, w радиус капсулы), `cull_b` (xyz низ). Пишет `blob_buffer::update`;
  `cull_a`/`cull_b` читают `light_cull.comp` и эталон в `light_grid::dispatch`,
  остальное — `blobShadow`.
- `light_cull_ubo` (`light_buffer.cppm`, пишет `light_grid::write_params_`) ↔
  `CullParams` в `light_cull.comp`, поля с теми же именами; отсев только для тел
  (`shape_count` — число пятен).
- **Сторож:** `static_assert` на смещения и размер: `gpu_light_source` (`low` 0,
  `kind` 12, `high` 16, `reach` 28, `centre` 32, `power` 44, `radiance` 48, `voxels` 60,
  `sizeof == 64`), `light_cull_ubo`
  (`z_scale` 64, `near_depth` 80, `screen_width` 96, `cap` 112, `orthographic` 124,
  `sizeof == 128`) и `blob_data`
  (`position_radius` 0, `params` 16, `cull_a` 32, `cull_b` 48, `sizeof == 64`).
  Центр и радиус отсева точки проверяют тесты `[lights][pool]`;
  отсев пятен — `--verify-lights=N`, чтение источников — вид `light candidates`.
- **Если разошлись:** свет не там или его нет, тени от источника падают не туда,
  пятна не под телами; сдвинутый `reach` теряет источник у края страницы.
- Записи выгружает `mirrored_array` (`resource/mirrored_array.cppm`): зеркало на CPU,
  копируются только изменённые элементы, рост — копией старого буфера на GPU.


## Дерево излучателей

Статические излучатели целиком — дерево на GPU; выборку по нему делает прямой свет.

- `emitter_tree` (`resource/emitter_tree.cppm/.cpp`) — кластеры открытых граней
  излучающих вокселей чанка 64³ на четырёх уровнях: страницы 8³ (512 ячеек), 16³ (64),
  32³ (8) и весь чанк; слияние ячеек нижнего уровня 2×2×2. Излучающий воксель — цвет
  не пуст, уровень излучения материала больше нуля. Грань открыта, если соседний
  воксель пуст, а за гранью чанка — нет бита в `face_occupancy` соседа или граница
  неизвестна. У `emitter_cluster` — коробка граней, `power` по шести направлениям
  (сумма уровней граней, делённых на `full_emission` = 16), число граней и вокселей, ярчайший уровень.
  Страница хранит список своих граней (`emitter_tree::faces`).
- `rebuild` пересчитывает только страницы из маски и собирает верхние уровни. Слот чанка
  с излучателями держит снимок последней сборки: `emitter_changed_pages` сравнивает
  хранилище страниц цвета и материала старого и нового снимка и отмечает изменённую
  страницу с шестью соседними; новая ревизия границы добавляет оболочку
  (`emitter_border_pages`). Сборка — на рабочем потоке.
- `static_emitter_set` (`resource/static_emitter_set.cppm/.cpp`) держит деревья чанков
  в кубе `radius_chunks` (4) вокруг чанка глаза и выгружает их в три буфера своего набора
  (раскладка `get_layout`, наборы на кадр `get_set`; в `lighting.comp` — `set = 4`).
- **GLSL:** `shaders/include/light_tree.glsl` под `LIGHT_TREE_SET`; эталон —
  `resource/light_tree.cppm/.cpp`.
- **Менять вместе:**
  - привязка 0 — `ivec4 window` (чанк глаза xyz, радиус) и `uint roots[16³]`: ячейка
    `light_tree_cell` ↔ `lightTreeCell` (координаты чанка по модулю 16), значение —
    индекс корня + 1, 0 — пусто; корень ищут только у чанков куба;
  - привязка 1 — `gpu_emitter_node` ↔ `EmitterNode`, std430, 64 байта: `low`, `first`,
    `high`, `count`, `power[6]` (+x, −x, +y, −y, +z, −z — порядок `spatial::cube::face`),
    `reach` (ярчайший уровень / `block_falloff`), `faces`. Координаты — абсолютные
    воксели. Бит 31 `count` (`emitter_node_leaf`) — лист: грани `[first, first + count)`;
    иначе дети `[first, first + count)` лежат подряд, не больше 8;
  - привязка 2 — грани `uint`: `pack_emitter_face` ↔ `unpackEmitterFace`: биты 0–17 —
    x, y, z в чанке по 6 бит, 18–20 — направление, 21–28 — уровень;
  - `emitter_face_light` ↔ `emitterFaceLight`: центр грани, `reach` = уровень /
    `block_falloff`, вклад = уровень/16 · cos выхода · cos входа · (1 − (d/reach)²)² /
    max(d², 1); `FULL_EMISSION` = 16 ↔ `full_emission` (`light_range_max`),
    `LIGHT_TREE_FALLOFF` = 1 ↔ `light_column::block_falloff`
    (`light_level_step`)
    (`static_assert` в `static_emitter_set.cpp`);
  - `emitter_node_importance` ↔ `emitterNodeImportance`: ноль, если коробка дальше
    `reach`, целиком позади нормали приёмника или все её направления смотрят от точки,
    иначе мощность видимых направлений / max(d² до середины, (диагональ/2)², 1). Оценка
    консервативна: узел с хотя бы одной освещающей гранью получает вес больше нуля;
  - выборка `sample_light_tree` ↔ `sampleLightTree`: корни 27 чанков вокруг точки, спуск
    пропорционально весу, грань листа — пропорционально вкладу; `pdf` — произведение
    долей. Генератор PCG `light_random` ↔ `lightRandomNext`, `lightRandomSeed`.
- **Сторож:** `[lights][emitters]` (`tests/gfx/emitter_tree.test.cpp`): факел — шесть
  граней на каждом уровне, шахматный чанк, мощность по направлениям, лампа вровень со
  стеной, закрытые грани, правки по снимкам; `[lights][tree]`
  (`tests/gfx/light_tree.test.cpp`): раскладка дерева, таблица, вклад грани,
  отсечение без потерь, несмещённость выборки и `E[1/pdf]` = число освещающих граней.
  GLSL сверяется видами `emitter estimate` (16 выборок) и `emitter exact` (перебор) в
  `lit-corridor`: средние должны совпадать.
- **Если разошлись:** свет не от тех граней (упаковка, направления), пятна и полосы в
  `emitter estimate` при гладком `emitter exact` (веса, `pdf`), пустые чанки (таблица).

## Кандидаты страниц

Прямой свет выбирает источники не на пиксель, а на страницу 8³ вокселей вокруг
приёмника: `light_candidates` (`render/light_candidates.cppm/.cpp`) каждый кадр
отмечает страницы, которые видны на экране, и тянет для каждой 16 кандидатов.

- **Приёмник** — `light_candidate_point` ↔ `lightCandidatePoint`: абсолютный воксель
  поверхности плюс нормаль · 0,01 (`candidate_receiver_lift`), тот же, что в
  `lighting.comp`. Страница — `floor(точка / 8)` (`light_candidate_page` ↔
  `lightCandidatePage`), угол страницы — `light_candidate_anchor` ↔ `lightCandidateAnchor`.
- **Таблица** — тороидальная 64³ `uint` (`candidate_table_side`,
  `light_candidate_cell` ↔ `lightCandidateCell`), очищается `fillBuffer` каждый кадр.
  Значения: 0 — страница не отмечена; `slot + 1` — номер в списке страниц;
  `0xFFFFFFFE` — переполнение (`candidate_page_limit` = 16384 страниц), её пиксели
  берут свет без кандидатов; `0xFFFFFFFF` — страницу занимает другой поток.
  Отмечаются только страницы не дальше `direct_radius_chunks` (3) чанков по
  Чебышёву от глаза `EmitterTable.window` (`light_candidate_in_reach` ↔
  `lightCandidateInReach`); 7 чанков × 8 страниц ≤ 64, поэтому в радиусе ячейки не
  делятся — это проверяет `static_assert` и тест `[lights][candidates]`.
- **Отметка** — `light_candidates_mark.comp`, один поток на блок 2×2 пикселей
  (`dispatch` по половинному разрешению): `atomicCompSwap` ячейки, `atomicAdd` на
  `gpu_candidate_args::pages`, который служит и `x` для `dispatchIndirect`
  (`one_y = one_z = 1`).
- **Заполнение** — `light_candidates.comp`, рабочая группа из 16 потоков на страницу.
  Приёмник — коробка страницы (`light_receiver_over` ↔ `lightReceiverOver`):
  важность узла и вклад грани для коробки нулевые, только если нулевые для любой
  точки и нормали внутри неё; тест «a page receives every face…» это проверяет, а
  «draws made for a page…» — что выборки страницы несмещённо оценивают свет в её точках.
  Статика выбирается с долей `S/(S+D)`, где `S` — `lightTreeRootWeight`, `D` — сумма
  весов точечных источников (`dynamicWeight`), иначе источник с долей `w/(S+D)`.
- **Кандидат** `gpu_light_candidate` ↔ `LightCandidate`: 12 байт, std430.
  Грань: `where` — x | y << 16 смещений клетки от угла страницы плюс 32768,
  `what` — z | грань << 16 | уровень << 19; источник: `where` — номер записи в
  `LightSources`, `what` — `candidate_dynamic` (бит 31). `pdf` — полная вероятность
  выбора; 0 — пустой кандидат (вклада нет). Упаковку проверяет
  `tests/gfx/light_candidates.test.cpp`.
- **Наборы:** запись — `set = 1` проходов (0 глубина, 1 нормаль, 2 таблица, 3
  `gpu_candidate_args`, 4 страницы `ivec4`, 5 кандидаты), `set = 0` кадровый uniform,
  3 источники, 4 дерево излучателей. Чтение — `light_candidates::get_read_set`
  (0 таблица, 1 кандидаты) под `LIGHT_CANDIDATES_SET`, в `lighting.comp` это `set = 5`.
- **Синхронизация:** проход сам ставит барьеры: чтение прошлого кадра → очистка,
  отметка → `dispatchIndirect`, заполнение → чтение в compute/fragment и копия
  счётчика в readback (`light_candidate_stats`: страницы и сверх предела).
- **Сторож:** тесты `[lights][candidates]`, `[lights][tree]`; вид `light candidates`
  показывает оценку прямого света по 16 кандидатам без теней (синим — страница без
  кандидатов). Среднее по кадрам должно совпадать с `emitter exact` в радиусе.
- **Если разошлись:** свет пятнами со страницу и ярче или темнее точного вида
  (`pdf`, веса коробки), чёрные страницы у края радиуса (адрес, таблица), свет
  точечных источников теряется у края страницы (`dynamicWeight`).

## Прямой свет

`direct_rays` (`render/direct_rays.cppm/.cpp`) считает прямой свет от граней излучателей и
точечных источников с одной тенью на ячейку 2×2 пикселей; четыре прохода после лучей солнца.

- **Ячейка** — `direct_cells_of` ↔ `directCells`: половина кадра с округлением вверх.
  Пиксель ячейки чередуется по кадрам, как у AO (`directPixelOf`, порядок
  (0,0), (1,1), (1,0), (0,1)). Приёмник — `directPointOf`: абсолютный воксель плюс
  нормаль · 0,01, тот же, что у кандидатов.
- **Источник в резервуаре** — `uvec4`: грань — абсолютная клетка xyz и
  `грань | уровень << 3` в w; источник сущности — номер записи в x и бит 31 в w;
  `0x40000000` в w — пусто (`reservoir.glsl`).
- **Резервуар** `gpu_light_reservoir` ↔ `Reservoir`: 32 байта std430, `light` и
  `state` = (W, M, отмеченная глубина ячейки, нормаль `packSnorm4x8`). Буферы: два
  итоговых (чередуются, `reservoirsBefore`/`reservoirsOut`) и один временный.
- **`direct_sample.comp`:** `direct_initial_draws` (8) равновероятных кандидатов страницы
  (для страницы сверх предела — выборки дерева), вес `p̂/pdf`, где `p̂` — яркость
  вклада без тени (`directTarget`). Затем резервуар прошлого кадра по движению, если
  глубина в пределах 4 % и нормали сходятся (> 0,9), а источник жив: грань ещё твёрдая и
  открыта (`directLightAlive` по занятости), запись сущности в пределах
  `point_lights_count`. `M` прошлого зажат 20 · начальных.
- **`direct_shade.comp`:** соседи по диску радиусом `direct_spatial_cells` (6 ячеек),
  `direct_spatial_taps` (4, не больше 8) с той же проверкой глубины (10 %) и нормали.
  Нормировка 1/Z: в знаменатель `W` идут `M` своей ячейки и тех соседей, у чьей точки
  выбранный источник даёт ненулевой `p̂` (точку соседа восстанавливает
  `directPixelOf` того же кадра). Затем один луч тени по занятости и моделям
  (`direct_shadow.glsl`) в случайную точку грани (±0,45) или в центр источника.
  Резервуар хранится без учёта тени: обнуление `W` у заслонённых выборок занижало свет
  в полутени на 10–20 % (сверка `--verify-direct`). Сырое — `rgba16f`: rgb свет,
  a отмеченная глубина.
- **`direct_denoise.comp`:** накопление на полном разрешении из четырёх ячеек
  (гаусс и плоскость, как у AO) с историей до `direct_history_frames` (16) кадров и
  затем фильтр по диску. Флаг `raw` (вид `direct raw`) пропускает историю и фильтр.
- **Зона** — `direct_zone` ↔ `directZone`: 1 до `direct_radius_chunks` · 64 −
  `direct_fade_voxels` (32) вокселей от камеры по наибольшей оси, 0 на
  `direct_radius_chunks` · 64. Страницы покрывают зону при любом положении камеры в
  чанке. `lighting.comp`: источники = прямой · зона + поле блоков · `mix(1, bounce,
  зона)`; `bounce` — `lighting_push.rays.y` (`direct_bounce`).
- **Эталон** — `direct_reference.comp`, только по запросу
  (`renderer::request_direct_verify`, `--verify-direct=N`): пиксель в центре клетки
  `direct_probe_stride` (16) — `direct_probes_of`; перебор всех граней 27 чанков вокруг
  приёмника (как `lightTreeExact`) с 2×2 лучами на грань и всех точечных источников с
  лучом в центр. `gpu_direct_probe` ↔ `DirectProbe` (32 байта): `reference` = (rgb,
  зона, −1 — небо), `traced` = накопленная история (rgb, кадры). Буфер — привязка 15
  своего набора, копия в память хоста кадра в полёте.
- **Сторож:** `static_assert` раскладок, тесты `[lights][direct]` и
  `[lights][candidates]` (зона внутри страниц); виды `direct light` и `direct raw`;
  `--verify-direct` в `testbed`.
- **Если разошлись:** свет мерцает или ползёт за камерой (ячейка, движение), горит
  убранная лампа (`directLightAlive`), свет сквозь стены (луч тени, точка грани).

## Кластерная сетка

Эталон — `gfx::cluster_grid`, `scatter_slice` и `cluster_lights` в
`engine/gfx/src/resource/clusters.cppm`. `clusterOf` в `world_lighting.glsl` и `main` в
`light_cull.comp` — их переводы; при расхождении прав C++.

- **Номер кластера** `((slice * tiles_y) + tile_y) * tiles_x + tile_x`:
  `cluster_grid::cluster_index`, `clusterOf`, `main` в `light_cull.comp`.
- **Срез:** `z_scale`, `z_bias`, `tile_size`, `slices` пишутся дважды — в
  `clusters` кадрового uniform (`update_uniform_buffer`) и в одноимённые поля
  `light_cull_ubo` (`write_params_`); `slice_of` ↔ `clusterOf`, `z_range_of` ↔
  `slab_near`/`slab_far` в `light_cull.comp`.
- **Проекция размаха:** `projected_span` в `spatial.cpp` и в `light_cull.comp`
  — четыре деления на глубину, а при `cluster_grid::orthographic`
  (`params.orthographic`) размах возвращается как есть. Флаг пишет
  `renderer::get_cluster_grid` из `camera::is_orthographic`. Ветка только в
  одной из сторон — и списки расходятся с эталоном на всей сетке; ловит
  `--verify-lights=N --orthographic=ВЫСОТА`.
- **Глубина вида положительна перед камерой:** `viewDepth = -(view * p).z` в
  `voxel.vert`, `to_view_depth` в `light_cull.comp` и в `light_grid::dispatch`.
- **Список кластера** — `indices[cluster * cap + n]`, только тела. `cap` пишется
  дважды: `blob_dims.x` кадрового uniform и `cap` параметров отсева — оба из
  `cluster_settings::blob_cap` одного кадра. Разойдутся — фрагмент читает чужие ячейки.
- **Счётчиков `cluster_count + 1`** (`light_grid::counts_size_`): последний —
  счёт переполнений. `light_cull.comp` пишет его в `counts[overflow_slot]`, где
  `overflow_slot` = `params.cluster_count`, а `light_grid::harvest_` при вычитке
  делит буфер на `cluster_readback::cluster_counts` и `overflow_count`. О
  хвостовом слоте знают только эти трое: `spatial::check_clusters` и
  `cluster_probe::account_` в testbed получают две части порознь. Счётчик за
  пределом не зажимается, поэтому фрагмент берёт `min(count, cap)` — не убирай.
- **Диспетчеризация:** `dispatch(shape_count, slices, 1)` в
  `light_grid::dispatch` ↔ `gl_WorkGroupID.x` — тело, `.y` — срез.
- **`clusters.enabled`** (`cluster_settings::enabled`): 0 — фрагмент без сетки
  обходит все `blob_dims.y` тел. Оба пути
  держатся, чтобы картинку можно было сверить (`--no-clusters`).
- **Сторож:** тесты `[cluster]` в `tests/gfx/cluster_grid.test.cpp` — только
  эталон; `--verify-lights=N` сверяет списки GPU с эталоном. Чтение во фрагменте
  не сверяет никто: режим отладки `blob_complexity` показывает занятость, белым —
  переполнение.
- **Если разошлись:** свет обрезан по границам тайлов или срезов, пятна
  пропадают с расстоянием, чтение за концом буфера индексов.


## Адрес углов и вспышка в нормальной матрице

- **C++:** `normal_matrix_of` в `resource/combined_buffer.cpp` — столбец 3
  нормальной матрицы (`normal[row, 3]`, float 12…15 в памяти) равен
  `(flash, 0, packed_size, word_offset)`: адрес — из `instance_corners`
  (`resource/model_occupancy.cppm`), `flash` — `flash_component::packed()`
  (`vw.world`, `components/model_component.cppm`), номер цвета палитры в целой
  части и сила в 256-х долях в дробной. Собирает столбец `instance_shading`.
  Трава кладёт два числа адреса в `grass_instance::light.xy`.
- **GLSL:** `normalMatrix[3]` → `fragInstanceLight` (location 8) в `voxel.vert`;
  `grass.vert` собирает `vec4(0, 0, inst.light.xy)`. `voxel.frag` читает `.z` и
  `.w`: `z > 0.5` — свой объём (`modelVolumeOf`), `z > −0.5` — мировая сетка,
  иначе углов нет. `.x` — вспышка: `voxel.vert` берёт `palette[floor(x)]` и
  подмешивает к цвету вокселя, `voxel.frag` пишет долю `fract(x) * 256 / 255` в
  альфу albedo G-buffer, а `lighting.comp` подмешивает albedo к итогу на эту долю.
- **Менять вместе:** смысл `z` и `w` с обеих сторон и у травы; номер location в
  трёх шейдерах; упаковку `x` — в `flash_component::packed`, `voxel.vert` и
  `voxel.frag` разом (`lighting.comp` получает уже долю). `y` свободен и нулевой: света инстанса больше нет, его
  читает фрагмент из кеша. Нормаль берёт из матрицы только `mat3` — столбец 3 в
  неё не попадает.
- **Сторож:** нет.
- **Если разошлись:** углы модели читаются из чужого объёма (рябь по
  поверхности) или из мира (затенение не там, где грани); модель залита чужим
  цветом палитры или вспыхивает не тем.


## Занятость

- **C++:** раскладка — `gfx::occupancy_clipmap_layout`, адресация —
  `occupancy_window_origin`, `occupancy_slot_of`, `occupancy_slot_index`,
  `occupancy_brick_bit`, обход — `march_occupancy`
  (`engine/gfx/src/resource/occupancy_layout.cppm`); упаковка блока —
  `asset::pack_occupancy_bricks`; `occupancy_params` и запись текстур —
  `resource/occupancy_clipmap.cppm/.cpp`; `occupancy_view_push` —
  `render/occupancy_view.cppm`.
- **GLSL:** `shaders/include/occupancy.glsl` — `OccupancyParams`,
  `occupancyBricks[3]`, `occupancyKnows`, `occupancyAt`, `occupancyBrickBit`,
  `marchOccupancy`; `OccupancyViewPush` в `occupancy_view.frag`. Включающий файл
  обязан до `#include` задать `OCCUPANCY_SET`.
- **Менять вместе:**
  - числа раскладки: окна 16³ чанков на всех трёх уровнях
    (`window_chunks_at`, `FINE_WINDOW` в `occluders.comp`), сдвиг чанка 6, маска
    текселя `(511, 511, 511)`, 255 и 127 (`OCCUPANCY_FINE_MASK`,
    `OCCUPANCY_TEXTURE_MASK`, `OCCUPANCY_COARSE_MASK`), первый бит известности
    уровня (0, 4096, 8192), 96 слов `uvec4` — в шейдере это литералы; номер
    слота — `x + ширина · (y + высота · z)` с обеих сторон;
  - порядок битов в блоке `x | y << 1 | z << 2` — упаковщик, эталон и шейдер;
  - порядок текселей при записи: `x` быстрее всех, затем `y`, затем `z` — так
    пишет `pack_occupancy_bricks` и так читает `copyBufferToImage`;
  - слово известности: бит `n` лежит в `valid[n >> 7][(n >> 5) & 3]`, разряд
    `n & 31` (`write_params_` ↔ `occupancyKnows`);
    бит стоит у слота, чьи блоки записаны **и не все нулевые**: чанк из воздуха
    шейдеру неизвестен, чтобы луч шагал через него разом
    (`docs/architecture/rendering.md`);
  - обход: размеры шага (64, нулевой блок грубого уровня, две клетки, клетка),
    порядок проверки грубых уровней от самого грубого, нижняя граница уровня
    (`finestLevel`), сдвиг `1e-3`, предел в 192 шага и правило «неизвестный чанк
    пуст». `marchOccupancy` — построчный перевод
    `march_occupancy`; при расхождении прав C++;
  - `occupancy_view_push` (112 байт): `eye` — точка в вокселях от угла
    `base_chunk`, `w` — дальность; `corners` — направления в углы кадра в порядке
    верх-лево, верх-право, низ-право, низ-лево; `tonemap`; `base_chunk`.
- **Наборы:** у вида занятости `set = 0`: 0 — `OccupancyParams`, 1 — три
  `usampler3D`. Набор на кадр в полёте: параметры у каждого кадра свои, текстуры
  общие.
- **Сторож:** `static_assert` на `occupancy_params` (`valid` 48, размер 1584) и на
  `occupancy_view_push` (16, 80, 96, размер 112); тесты `[occupancy]` в
  `tests/gfx/occupancy_march.test.cpp` и `tests/core/model/occupancy_bricks.test.cpp`
  — только C++. Шейдер не сверяет ничто, кроме глаза: `--debug-view=occupancy`
  обязан дать те же силуэты, что обычный кадр.
- **Если разошлись:** в виде занятости мир зеркален или собран из перемешанных
  кубов 64³ (адресация слотов), изрыт дырами по сетке 2 × 2 × 2 (порядок битов),
  либо чанки пропадают целиком (слово известности).


## Лучи по занятости

- **C++ (эталон):** `voxel_ray_surface`, `voxel_ray_from`, `voxel_ray_zone`,
  `disc_direction`, `cosine_direction`, `trace_voxel_ray` и константы `voxel_ray_*`
  в `engine/gfx/src/resource/occupancy_layout.cppm`; обход внутри — тот же
  `march_occupancy`.
- **GLSL:** `shaders/include/voxel_rays.glsl` (`VoxelRay`, `VoxelHit`,
  `voxelRayFrom`, `traceVoxelRay`, `discDirection`, `rayNoise`) и
  `shaders/include/voxel_ray_zone.glsl` (`voxelsFromWorld`, `voxelRayZone`,
  `VOXEL_RAY_REACH`, `VOXEL_RAY_FADE`). Включающий `voxel_rays.glsl` до него включает
  `frame_uniform.glsl`, `gbuffer.glsl` и `occupancy.glsl`; `voxel_ray_zone.glsl` нужен
  только uniform. Их включают `sun_rays.comp`, `ray_denoise.comp` и `lighting.comp`.
- **Менять вместе:**
  - старт луча: подъём `0,02 + 2·10⁻⁴ · расстояние до глаза` вокселя вдоль нормали;
    у поверхности на сетке (`RAY_OFF_GRID` не стоит) и почти осевой нормали
    (`> 0,999`) координата по оси нормали прижимается к ближайшей плоскости
    сетки, если она ближе `0,04`; качающаяся поверхность (`RAY_SWAYS`) пропускает
    первые `1,5` вокселя пути — без этого лист затеняет сам себя;
  - зона лучей `(416, 480, 416)` с краем `(32, 16, 32)` вокселей от глаза — та же
    граница, что `CORNER_REACH`: дальше начинается LOD, грань которого не лежит на
    тонкой занятости. Вне зоны тень берётся из кеша (`sunReach`);
  - луч начинает обход с уровня 0, за окном уровня 0 продолжает по грубым уровням;
    неизвестный чанк пуст (правило обхода), за последним уровнем — свет;
  - выборки: диск — равномерно по сферической шапке с косинусом радиуса
    `push.light.w`; базис `voxelRayBasis` ↔
    `voxel_ray_turned`.
- **Модели:** с `VOXEL_RAYS_MODELS` (`sun_rays.comp`) `traceVoxelRay` после марша по
  миру ищет модели до точки попадания в мир (`traceModelRays`, раздел «Модели в
  лучах»); попадание в модель даёт `level` 0.
- **Сторож:** тесты `[rays]` (`tests/gfx/voxel_rays.test.cpp`) — acne на ровной
  земле и ступенях, стены, потолок пещеры, переход на грубые уровни, неизвестный
  чанк, качание, прижим к сетке, выборки, зона. Только C++: GLSL сверяет вид
  `sun shadow`.
- **Если разошлись:** полосы и пила на ступенях (acne), тень отстаёт от заслона на
  долю вокселя или свет протекает по линии контакта, листва в чёрных точках.


## Модели в лучах

Двухуровневая структура: верхний уровень — BVH по коробкам моделей, нижний —
объём занятости модели в `model_occupancy_buffer`.

- **C++:** `model_ray_set` (`render/model_ray_set.cppm/.cpp`). Каждый кадр после
  `combined_buffer_pool::update` рендерер берёт `collect_model_volumes` (экземпляры с
  объёмом: `model_volume_instance` — матрица модели и `instance_corners`), отбрасывает
  коробки дальше `reach_voxels` (половина окна занятости уровня 0) от глаза и строит
  дерево `build_model_ray_scene`: деление по медиане центров вдоль самой широкой оси,
  в листе не больше `model_ray_leaf_models` (2) моделей, дети узла лежат подряд.
  Числа моделей не ограничено: буферы кадра растут удвоением, старые уходят в
  `deletion_queue`. Эталон обхода — `trace_model_volume`, `trace_model_scene`.
- **GLSL:** `shaders/include/model_rays.glsl` (`ModelRayNode`, `ModelRay`,
  `traceModelVolume`, `traceModelRays`, `MODEL_RAY_STACK`); перед ним включается
  `occupancy.glsl` (`ModelVolume`, `modelSolid`).
- **Менять вместе:**
  - привязка 0 — `uvec4` заголовок (узлы, модели, глубина) и узлы `gpu_model_node`
    ↔ `ModelRayNode`, std430, 32 байта: `low`, `first`, `high`, `count`; `count` 0 —
    внутренний узел, дети `first` и `first + 1`, иначе лист с моделями
    `[first, first + count)`;
  - привязка 1 — `gpu_model_ray` ↔ `ModelRay`, 80 байт: `to_model` переводит
    воксели сетки лучей (отсчёт от базового чанка, `light_grid`) в ячейки модели,
    `volume.x` — размер по 8 бит на ось (`pack_model_volume`), `volume.y` — смещение
    слов объёма; строки объёма — как у `modelSolid`;
  - привязки 2 и 3 (только с `MODEL_RAYS_LIGHTS`, `point_lights.comp`) — деревья моделей
    огней `build_model_ray_light_lists`: `uvec2` (корень, число узлов) на огонь в порядке
    `point_light_set::mirror` и узлы `gpu_model_node` ↔ `ModelRayNode` без стека, как у
    общего дерева: `count` — число моделей (0 у внутреннего узла, 1 у листа) и `skip` в
    старших битах, абсолютный индекс узла привязки 3 или `MODEL_RAY_SKIP_END`; у
    внутреннего узла `first` — первый ребёнок, второй следом, у листа — индекс модели в
    привязке 1; `n` моделей дают `2n − 1` узлов; в дерево огня попадают модели, чья
    коробка задевает сферу радиуса огня с запасом `model_ray_light_margin`, кроме
    модели с меткой `skip_model`; `modelLightBlocked` ↔ `trace_model_light_list`;
  - расстояния в обоих уровнях — в вокселях сетки: направление луча переводится той же
    матрицей без нормировки, поэтому параметр `t` общий;
  - нулевая составляющая направления — `±1e30` вместо обратной величины
    (`modelRayInverse` ↔ `safe_inverse`), шаг по оси 0;
  - глубина дерева меньше `model_ray_stack` (32), стек обхода — того же размера.

Плитки точечных огней (`point_lights.comp`, `light_tiles.glsl`):

- **Менять вместе:** `light_tiles_push` ↔ `LightTilesPush` (`light_tiles_push_of`):
  `extent` (размер кадра, плиток по x, слов маски), `lights.x` — число огней,
  `lights.y` — предел огней на плитку `tile_keep` (0 — без предела), зажатый
  `light_tile_keep_most` ↔ `LIGHT_TILE_KEEP_MOST` (32: размер `groupPicked`), `tune.x` —
  порог вклада, `tune.y` — форма поля, `tune.z` — сложение огней вместо максимума (`point_light_settings::summed`), `tune.w` — предел сложения `sum_most` (до `POINT_SUM_KNEE` = 1 свет как есть, выше плавно к пределу, `pointSumSoft`), `shadow.z` — доля отражённого света `bounce` в тысячных (`POINT_BOUNCE_STEP`); `light_tile_most_words` ↔ `LIGHT_TILE_MOST_WORDS`
  задаёт и общие массивы плитки (`groupLights` хранит `vec4` положение и дальность,
  `groupLightIndex` — индекс огня в младших 8 битах и полуразмер коробки по осям в трёх
  старших байтах шагом 1/64 вокселя, `tileLightPacked` / `tileLightIndexOf` /
  `tileLightHalfOf`; индекс меньше 256 = `light_tile_most_words` · 32). Тест `[lights][tiles]`.
- **Менять вместе:** `gpu_point_light` ↔ `PointLight` (32 байта std430): `position` 0,
  `range` 12, `half_size` 16 (полуразмер коробки в вокселях, у одиночного огня
  `point_light_half_voxel` ↔ `POINT_LIGHT_HALF_VOXEL` = 0,5), `skip_model` 28 (читает только
  CPU для деревьев моделей); цвет огня — общий `lamp_params`, своего у записи нет;
  `point_light_reach_gain` ↔ `pointLightReachGain` — на сколько слитый огонь достаёт дальше
  одиночного, этим запасом растут сфера отбора, сфера плитки и радиус дерева моделей.
  Тест `[lights][points]`.
- **Сторож:** `[model_rays]` (`tests/gfx/model_ray_set.test.cpp`): упаковка объёма,
  сдвиг, масштаб, поворот и база сетки, старт внутри коробки, дерево против перебора
  на случайных лучах, списки огней против перебора по сфере и по отрезкам к огню. GLSL сверяется видом `sun shadow` в сцене `turning-model`.
- **Если разошлись:** тень модели сдвинута или повёрнута (`to_model`, база сетки),
  модель не отбрасывает тени (заголовок, привязки, отбор по `reach_voxels`), часть
  моделей пропадает (обход дерева, стек), полосы на самой модели (старт луча).

## Поле света

- **C++:** `light_map` (`resource/light_map.cppm/.cpp`): окно `window_chunks`
  (16³ чанков, равно окну занятости уровня 0, `static_assert`); на канал
  `light_channel` (`sky`, `block`) своя таблица страниц `table_side`³ (`R16_UINT`,
  тексель — страница 8³ вокселей) и свой атлас `atlas_pages_x/y/z` страниц
  (`R8_UNORM`) со своим запасом страниц; коды `unknown_entry` (256) и `first_page`
  (512); кадровый uniform `sky_window` (480, xyz — угол окна в чанках), пишет
  `update_uniform_buffer` из `window_origin()`. Источник — два `light_field` на
  `chunk_volume` (`world.md`, «Свет мира»), ревизия поля глобально уникальна.
- **GLSL:** `shaders/include/light_field.glsl` — `skyTable`, `skyAtlas`, `blockTable`,
  `blockAtlas` (`set = 6`, привязки 0–3), `LIGHT_UNKNOWN`, `LIGHT_FIRST_PAGE`,
  `LIGHT_WINDOW`, `LIGHT_TABLE_MASK`, `LIGHT_ATLAS_X`, `LIGHT_ATLAS_Y`, `LIGHT_OPEN`,
  `lightLevelsAt`, `lightField` (возвращает `vec2(небо, источники)`); подключает
  `world_lighting.glsl`, читает `lightPixel` в `lighting.comp`.
- **Менять вместе:**
  - запись таблицы: меньше 256 — равномерный уровень страницы 0–16, шейдер делит его на
    `LIGHT_LEVELS` = 16 (`light_field::max_level`); 256 —
    неизвестно (чанк не загружен или ещё не освещён: небо 1, источники 0); от 512 —
    страница атласа `запись − 512`. Значения между 257 и 511 не пишутся. Открытый
    чанк над вершиной колонки — уровень `light_map::open_level` (небо 16, источники 0);
  - адрес таблицы тороидальный: `(воксель >> 3) & (table_side − 1)` в шейдере ↔
    `(чанк & 15) * 8 + страница` в `upload_channel_`. После сдвига окна слот ещё хранит
    чанк, вышедший из окна, а шейдер читает его как новый; поэтому `update` в кадр
    сдвига сначала переписывает все такие слоты (`displaced_`) и продолжает в
    следующем кадре, если не хватило staging;
  - страница атласа `p` лежит в углу `(p % X, (p / X) % Y, p / (X·Y)) * 8`:
    `atlas_corner` ↔ `lightAtlasCorner`. Атлас — `R8Unorm`, один байт на воксель
    (`atlas_texel_bytes` = 1), признака воздуха в нём нет. Байт — уровень, растянутый на байт
    (`to_byte` в `light_map.cpp`: уровень · 255 / 16), поэтому `unorm` сразу даёт
    `уровень / 16`, а фильтрация сохраняет точность байта; порядок байтов страницы `x + 8·y + 64·z` совпадает с `light_field`;
  - `atlas_pages + first_page` обязано помещаться в 16 бит, `max_level` — быть
    меньше `unknown_entry` (`static_assert`);
  - `lightField` переводит точку в абсолютные воксели через `occupancy_base.xyz * 64`
    и делает трилинейную выборку по восьми вокселям вокруг точки, сдвинутой на
    полвокселя по нормали. С `LIGHT_FIELD_AIR_ONLY` твёрдые по `lightFieldSolid`
    воксели выпадают, а из воздуха остаются только связанные с вокселем перед гранью
    через грани внутри куба 2×2×2 (если он сам твёрдый из-за точности на ребре —
    весь воздух куба); веса нормируются; ничего не осталось — берётся воксель перед
    гранью. Аппаратную выборку атласа он берёт, только когда все воксели с ненулевым
    весом — воздух по `lightFieldSolid`; иначе связность проверяет ручной путь. Уровень
    твёрдого вокселя в атласе поэтому ни на что не влияет, и страница выгружается как
    есть. На грани сетки (`lightOnGridFace`) поле — квадратичный B-сплайн по слою 3×3
    перед гранью: записи таблицы берутся для не больше чем 2×2 страниц слоя, девять
    вокселей читаются `texelFetch` без аппаратной фильтрации, веса сплайна умножаются на
    маску связного воздуха и нормируются. Массивы с индексом во время выполнения в этом
    пути не используются: они уходят в локальную память и заметно удорожают освещение.
    `lighting.comp` определяет `lightFieldSolid` по кирпичам занятости
    уровня 0 (`set = 2`), незнакомый чанк считается воздухом;
  - свет источников в `lighting.comp`: `lamp_params.rgb · уровень^lamp_params.w`
    (`block_light_settings`: цвет на яркость и кривая), один цвет для всех;
  - пул дескрипторов рендерера считает `light_map::sampled_bindings` (4).
- **Выгрузка:** после переписанных при сдвиге слотов `update` за кадр проверяет
  `checks_per_frame` слотов окна (первый кадр — все) и сравнивает чанк, вид и ревизии
  полей; изменившийся канал слота целиком переписывает свои 8³ записей таблицы и
  смешанные страницы через staging кадра (`staged_size`, 1 МБ). За кадр берётся
  не больше `upload_budget` (256 КБ), но первый слот проходит всегда, даже крупный:
  иначе сдвиг окна отдаёт сразу тысячи копий и кадр проседает. Не хватило места —
  обход продолжается со следующего кадра. `record_uploads` переводит образы в
  `eTransferDstOptimal` и обратно в `eShaderReadOnlyOptimal` барьерами против
  фрагментного и вычислительного чтения; первый кадр очищает таблицы кодом 256.
- **Сторож:** `static_assert` на смещения 272 (`lamp_params`), 464, 480, 496 и размер
  720 кадрового uniform; `[light_column]`, `[light_field]` и тесты стриминга проверяют
  поле на CPU. Шейдер сверяет только глаз: вид `sky light` (белое под открытым небом,
  чёрное в закрытом подземелье, мягкие переходы у входов) и `source light` (тёплое
  пятно вокруг излучателей без тёмной кромки у самого излучателя).
- **Если разошлись:** свет повторяется плиткой или сдвинут на чанк (адрес таблицы или
  `sky_window`), пятна 8³ не на своих местах (угол атласа), подземелье светится как
  поверхность (код 256 вместо уровня), источники светят там, где их нет (перепутаны
  привязки каналов), у излучателя тёмная кромка (нет занятости в `lightFieldSolid`).


## Углы из занятости

- **C++:** `uniform_buffer_object::occupancy_eye` (432: xyz — глаз в вокселях от
  угла чанка камеры, w свободна) и `occupancy_base` (448: чанк камеры);
  `world_push_constant_data::grid` (16: xyz — тот же угол в мировых единицах,
  w — единица на размер вокселя), пишет `renderer::grid_push_`;
  `instance_corners` (`resource/model_occupancy.cppm`) и `normal_matrix_of` в
  `resource/combined_buffer.cpp`;
  `model_occupancy_buffer` и `model::build_bit_rows`.
- **GLSL:** `WorldPush.grid` и выход `fragGridPos` (location 9, `centroid`) в
  `voxel.vert`; `fragInstanceLight` — `vec4` (location 8); `FLAT_ONLY`
  (бит 8 маски выпуклости) и `FACE_SHIFT` (номер грани в битах 9–11) в
  `voxel.vert` и `voxel.frag`; `ModelOccupancy` (привязка 2 набора занятости),
  `modelVolumeOf`, `modelSolid`, `modelPatch` в `occupancy.glsl`; хвост
  `UniformBufferObject` в `frame_uniform.glsl`; `cornersFromOccupancy`, `occludedAcross`
  (затенение), `cornersAcross` и `cornerLevel` (выпуклость) в `voxel.frag` — углы считает проход геометрии и кладёт в каналы r и g
  shading G-buffer; `occupancyBricksAround`, `occupancyLayerBits`,
  `occupancyLayerCells` и `occupancyPatch` в `occupancy.glsl`. Три последние
  знают раскладку байта блока — бит клетки `x | y << 1 | z << 2` — и порядок
  склейки четырёх блоков в слово; поменял запись блока в `occupancy_clipmap` —
  правь все три, сторожа у них нет, поломка — затенение не с той стороны
  ступени.
  `voxel.vert` и `grass.vert` отдают location 7 (`fragConvexMask`), 8 и 9;
  location 4 и 5 — клип-позиции для векторов движения, 0, 3 и 6 свободны. Трава кладёт адрес объёма пучка
  (`model_occupancy_buffer::keep_copy`) и позицию в вокселях пучка.
- **Менять вместе:**
  - `fragGridPos` считается **до** `leafSway`; перенос ниже сдвигает клетку у
    качающейся листвы;
  - правило угла живёт только в `cornerLevel` (два занятых ребра дают 3);
    порядок битов слоя — бит `j * 3 + i`, `i` вдоль `u`, `j` вдоль
    `v`, оси `u = (ось + 1) % 3`, `v = (ось + 2) % 3`;
  - склейка блоков: байт `(вдоль u) + 2 · (вдоль v)` слова `packed`, внутри байта —
    порядок битов блока из раздела «Занятость»;
  - световой столбец: `z = 0` — занятость мира, `z > 0` — свой объём с размерами
    `w | h << 8 | d << 16`, `z < 0` — углов нет; `w` — смещение объёма в
    словах. Пишут `allocate` и `write_transform`;
  - `fragGridPos` у инстанса со своим объёмом — локальная позиция вершины, у
    остальных — мировая в сетке; ветка в `voxel.vert` и чтение в `voxel.frag`
    смотрят на один и тот же знак `z`;
  - раскладка объёма: слов в строке `(ширина + 31) >> 5`, слово
    `смещение + (y + высота · z) · слов_в_строке + (x >> 5)` — `build_bit_rows` ↔
    `modelSolid`;
  - за краем модели: 0 для AO, 1 для выпуклости (`beyond` в `modelPatch`);
  - `CORNER_REACH` обязан не превышать гарантированную половину окна уровня 0
    (`occupancy_window_origin`): 480 по каждой оси; сейчас `CORNER_REACH` —
    `(416, 480, 416)`, по горизонтали он ещё и не заходит за начало LOD.
- **Сторож:** `static_assert` на смещения 432 и 448 и размер 768 у кадрового
  uniform, 16 и размер 48 у `world_push_constant_data`; раскладку объёма модели
  держит тест `bit rows of a model of any size say which voxels are there`. Ядро
  во фрагменте не сверяет ничто: запечённых углов, с которыми его сравнивали,
  больше нет. Правку проверяет глаз по видам `ambient occlusion` и `convexity`.
- **Если разошлись:** AO на чужой стороне грани или сдвинут на клетку; персонаж
  без AO либо с полосами от рельефа под ним; тёмные точки на кронах в ветер.


Контроль кластеров находится в `gfx_tests` (`tests/gfx/cluster_grid.test.cpp`), не в world/core. Сверка GPU через `--verify-lights=N` — отдельная диагностическая серия; не смешивай её с измерением стоимости. Динамические point lights текущего пути не получают отсечение стенами автоматически от depth buffer: наличие SSBO/кластеров само по себе тень не создаёт.
