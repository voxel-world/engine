## Набор источников и пятен

Одна раскладка на шесть привязок
(`renderer::create_point_lights_descriptor_set_layout`): в `lighting.comp` это `set = 3` (объявления источников — `shaders/include/light_pool.glsl`
под `LIGHT_POOL_SET`, пятен — `world_lighting.glsl`), в `light_cull.comp` — `set = 1`.
Наборы на кадр в полёте выделяет `light_source_pool`.

| Привязка | GLSL | Пишет C++ |
|---|---|---|
| 0 | `LightSources` | `light_source_pool::record_uploads` (переписывает дескриптор записываемого кадра) |
| 1, 2 | `ClusterCounts`, `ClusterIndices` | `light_grid::rebuild_list_` через `counts_binding_of` / `indices_binding_of` для `cull_list::sources` |
| 3 | `Blobs` | `blob_buffer::write_binding_` |
| 4, 5 | `BlobCounts`, `BlobIndices` | то же для `cull_list::blobs` |

- `gpu_light_source` (`resource/light_source_pool.cppm`) ↔ `LightSource` в
  `light_pool.glsl`: std430, 64 байта, все координаты — абсолютные воксели мира.
  - `low`, `high` — коробка; у кластера излучающих вокселей это их охват
    (`high` — исключающая граница), у точки оба равны точке.
  - `kind` — `light_source_kind::cluster` (0) ↔ `LIGHT_KIND_CLUSTER`,
    `light_source_kind::point` (1) ↔ `LIGHT_KIND_POINT`.
  - `reach` — дальность в вокселях: у кластера ярчайший уровень, делённый на
    затухание поля (`light_column::block_falloff`), у точки — `range` сущности.
    `reach <= 0` — пустая запись, её пропускают отсев и лучи.
  - `centre` — точка излучения, начало лучей атласа теней: у кластера
    `emitter_cluster::emission_point`, у точки — сама точка; `power` — сумма уровней излучения, делённых на 255
    (у точки — `intensity`); `voxels` — число излучающих вокселей (плотность —
    `voxels` на объём коробки).
  - `radiance` — цвет на яркость точечного источника; у кластера ноль: цвет
    статического света один и берётся из `block_light_settings`, яркость — из поля.
- Отсев берёт сферу вокруг середины коробки радиусом `reach` плюс половина диагонали
  (`light_source_centre`, `light_source_reach` ↔ `lightSourceCentre`,
  `lightSourceCullRadius`).
- Шейдеры переводят абсолютные воксели в отсчёт от базового чанка: `light_cull.comp`
  делит центр на `voxel_grid.w`. Префикс `[0, dynamic_capacity)` — точечные источники сущностей,
  дальше — кластеры излучателей по чанкам окна `light_window_chunks`
  (равно окну занятости уровня 0, `static_assert`). Чанк отдаёт кластеры одного уровня
  своего `emitter_tree` (раздел «Кластеры излучателей»).
- `blob_data` ↔ `BlobData` в `world_lighting.glsl`: `position_radius` (xyz ноги,
  w радиус пятна), `params` (x fall, y strength, z height, w reach), `cull_a` (xyz верх
  колонки, w радиус капсулы), `cull_b` (xyz низ). Пишет `blob_buffer::update`;
  `cull_a`/`cull_b` читают `light_cull.comp` и эталон в `light_grid::dispatch`,
  остальное — `blobShadow`.
- `light_cull_ubo` (`light_buffer.cppm`, пишет `light_grid::write_params_`) ↔
  `CullParams` в `light_cull.comp`, поля с теми же именами; `list` — значение
  `cull_list` (0 источники, 1 тела), шейдер сравнивает его с `cull_list_sources`;
  `voxel_grid` (144) — тот же `grid_push_`, что `light_grid` кадрового uniform.
- **Сторож:** `static_assert` на смещения и размер: `gpu_light_source` (`low` 0,
  `kind` 12, `high` 16, `reach` 28, `centre` 32, `power` 44, `radiance` 48, `voxels` 60,
  `sizeof == 64`), `light_cull_ubo`
  (`z_scale` 64, `near_depth` 80, `screen_width` 96, `cap` 112, `list` 124,
  `orthographic` 128, `voxel_grid` 144, `sizeof == 160`) и `blob_data`
  (`position_radius` 0, `params` 16, `cull_a` 32, `cull_b` 48, `sizeof == 64`).
  Запись кластера в абсолютных вокселях проверяют тесты `[lights][pool]`;
  чтение в шейдере — `--verify-lights=N` (отсев) и вид `source light`.
- **Если разошлись:** свет не там или его нет, тени от источника падают не туда,
  пятна не под телами; сдвинутый `reach` даёт пустые или переполненные списки кластеров.
- Буфер записей растёт копией на GPU, дескриптор переписывается только у
  записываемого кадра — `docs/architecture/rendering.md`.


## Кластеры излучателей

Только CPU, но определяет записи набора источников.

- `emitter_tree` (`resource/emitter_tree.cppm/.cpp`) — кластеры излучающих вокселей
  чанка 64³ на четырёх уровнях: страницы 8³ (512 ячеек), 16³ (64), 32³ (8) и весь чанк.
  Ячейка уровня — `emitter_cluster`, слияние ячеек нижнего уровня 2×2×2. Излучающий
  воксель — цвет не пуст, уровень излучения материала больше нуля и хотя бы одна грань
  открыта: соседний воксель пуст, а за гранью чанка — нет бита в `face_occupancy`
  соседа или граница неизвестна.
- `rebuild` пересчитывает только страницы из маски и затем собирает верхние уровни.
  Перестройку чанка запускает новая ревизия модели или границы (`light_source_pool`).
  Слот чанка с излучателями держит снимок модели последней сборки: его страницы
  закреплены, поэтому `emitter_changed_pages` сравнивает хранилище страниц цвета и
  материала старого и нового снимка и отмечает изменённую страницу с шестью соседними.
  Новая ревизия границы добавляет страницы оболочки (`emitter_border_pages`). Чанк без
  излучателей не хранит ни дерева, ни снимка и при изменении сканируется целиком.
  Сборка идёт на рабочем потоке.
- Уровень чанка выбирает `emitter_level_for` по чебышёвскому расстоянию в чанках от
  чанка глаза: 0–1 — страницы, 2 — 16³, 3–4 — 32³, дальше — чанк. Смена чанка глаза
  переписывает записи слотов, у которых сменился уровень.
- `emission_point` — центр с весом уровня, вынесенный по сумме нормалей открытых граней
  (`facing`, с весом уровня) за коробку на полвокселя. Если сумма короче четверти
  `power` (излучатель открыт со всех сторон), точка остаётся в центре. Так лучи лампы,
  вделанной в стену вровень, не уходят сразу в соседние воксели стены.
- **Сторож:** `[lights][emitters]` (`tests/gfx/emitter_tree.test.cpp`): точка излучения
  вровень со стеной, у бассейна и у висящего вокселя; факел — один
  кластер на каждом уровне, шахматный чанк — 512/64/8/1, центр по весу уровня,
  закрытый излучатель и закрытая гранью соседа сторона, отметки правки по снимкам
  хранилища, перестройка изменённых страниц равна полной; `[lights][pool]` — уровни по расстоянию и запись кластера.

## Атлас теней

- **C++:** `shadow_tiles` (`resource/shadow_tiles.cppm/.cpp`) — планировщик без Vulkan:
  `shadow_tile_allocator` (двоичное деление ячеек 64² сетки 128×64, классы 64/128/256/512),
  `shadow_class_for` (класс по расстоянию глаз → источник, гистерезис 12 %),
  `shadow_tile_planner::plan` (плитки, грязные слои, задания в пределах
  `shadow_settings::texel_budget`). `shadow_atlas` (`resource/shadow_atlas.cppm/.cpp`) —
  изображение, наборы, конвейер и буферы кадра; рендерер вызывает `update` после записей
  источников и `model_rays_`, `record_trace` — до лучей кадра.
- **GLSL:** `shaders/include/shadow_atlas.glsl` (адресация, октаэдр, видимость; набор —
  `SHADOW_ATLAS_SET`), `shaders/shadow_trace.comp`.
- **Менять вместе:**
  - атлас — `R16Unorm`, 2D-массив `shadow_atlas_width`×`shadow_atlas_height` (8192×4096),
    слой `shadow_layer::world` (0) ↔ `SHADOW_LAYER_WORLD`, `objects` (1) ↔
    `SHADOW_LAYER_OBJECTS`; тексель — расстояние до попадания, делённое на `range`
    (1 — свободно);
  - `pack_shadow_place` ↔ `shadowPlace`: биты 0–7 — x в ячейках `shadow_cell` (64),
    8–15 — y, 16–17 — класс; сторона плитки `64 << класс`;
  - `octahedral_encode`/`octahedral_decode` ↔ `octahedralEncode`/`octahedralDecode`
    (складка по −z), тексель `(t + 0.5) / side * 2 − 1`; `shadow_wrap_texel` ↔
    `shadowWrapTexel` — зеркальный переход через край плитки;
  - `gpu_shadow_tile` ↔ `ShadowTile`, std430, 32 байта: `origin`, `range`, `place`,
    `flags`; индекс — индекс записи источника. `flags`: `shadow_tile_flag::world` (1) —
    слой мира готов, без него видимость 1; `objects` (2) — читать и слой моделей;
    `range` 0 — плитки нет;
  - `gpu_shadow_job` ↔ `ShadowJob`, 48 байт: `origin`, `range`, `skip_low`, `place`,
    `skip_high`, `layer`; `gpu_shadow_block` ↔ `uvec2`: задание и блок 8×8 (x | y << 16);
  - координаты плиток и заданий — абсолютные воксели; шейдер вычитает
    `light_grid.xyz * light_grid.w`. Лучи мира начинаются у `centre`; если `centre`
    внутри коробки источника, луч пропускает её до выхода.
- `range` плитки — `shadow_range_of`: `reach` плюс расстояние от `centre` до дальнего
  угла коробки. Слой мира грязнит изменение занятости уровня 0 (или всех уровней), чья
  коробка задевает сферу `range`; слой моделей — смена суммы хешей поз моделей,
  задевающих сферу. Сдвиг `centre` или коробки источника сбрасывает оба слоя.
- **Сторож:** `[lights][shadows]` (`tests/gfx/shadow_tiles.test.cpp`): октаэдр туда и
  обратно, переход через край, деление и слияние плиток, класс и гистерезис, вытеснение
  дальних, раздельная грязь слоёв, бюджет текселей. Привязки ловят слои валидации,
  смысл — виды `shadow atlas` и `source shadow` в `lit-corridor`.
- **Если разошлись:** тени повёрнуты или зеркальны (октаэдр, адрес плитки), швы на
  рёбрах октаэдра (переход через край), тень от соседнего источника (`place`, индекс
  плитки), нет тени у вделанной лампы (`centre`), тень не обновляется после правки
  (грязь слоя мира).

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
- **Список кластера** — `indices[cluster * cap + n]`. `cap` пишется дважды:
  `clusters.cap`/`blob_dims.x` кадрового uniform и `cap` параметров отсева — оба
  из `cluster_settings` одного кадра. Разойдутся — фрагмент читает чужие ячейки.
- **Счётчиков `cluster_count + 1`** (`light_grid::counts_size_`): последний —
  счёт переполнений. `light_cull.comp` пишет его в `counts[overflow_slot]`, где
  `overflow_slot` = `params.cluster_count`, а `light_grid::harvest_` при вычитке
  делит буфер на `cluster_readback::cluster_counts` и `overflow_count`. О
  хвостовом слоте знают только эти трое: `spatial::check_clusters` и
  `cluster_probe::account_` в testbed получают две части порознь. Счётчик за
  пределом не зажимается, поэтому фрагмент берёт `min(count, cap)` — не убирай.
- **Диспетчеризация:** `dispatch(shape_count, slices, 1)` в
  `light_grid::record_` ↔ `gl_WorkGroupID.x` — фигура, `.y` — срез.
- **`clusters.enabled`** (`cluster_settings::enabled`): 0 — фрагмент без сетки
  обходит все `point_lights_count` источников и `blob_dims.y` тел. Оба пути
  держатся, чтобы картинку можно было сверить (`--no-clusters`).
- **Сторож:** тесты `[cluster]` в `tests/gfx/cluster_grid.test.cpp` — только
  эталон; `--verify-lights=N` сверяет списки GPU с эталоном. Чтение во фрагменте
  не сверяет никто: режимы отладки `light_complexity` и `blob_complexity`
  показывают занятость, белым — переполнение.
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
  `voxelRayFrom`, `traceVoxelRay`, `discDirection`, `cosineDirection`, `rayNoise`) и
  `shaders/include/voxel_ray_zone.glsl` (`voxelsFromWorld`, `voxelRayZone`,
  `VOXEL_RAY_REACH`, `VOXEL_RAY_FADE`). Включающий `voxel_rays.glsl` до него включает
  `frame_uniform.glsl`, `gbuffer.glsl` и `occupancy.glsl`; `voxel_ray_zone.glsl` нужен
  только uniform. Их включают `sun_rays.comp`, `ao_rays.comp`, `ray_denoise.comp`, а
  зону — ещё `lighting.comp`.
- **Менять вместе:**
  - старт луча: подъём `0,02 + 2·10⁻⁴ · расстояние до глаза` вокселя вдоль нормали;
    у поверхности на сетке (`RAY_OFF_GRID` не стоит) и почти осевой нормали
    (`> 0,999`) координата по оси нормали прижимается к ближайшей плоскости
    сетки, если она ближе `0,04`; качающаяся поверхность (`RAY_SWAYS`) пропускает
    первые `1,5` вокселя пути — без этого лист затеняет сам себя;
  - зона лучей `(416, 480, 416)` с краем `(32, 16, 32)` вокселей от глаза — та же
    граница, что `CORNER_REACH`: дальше начинается LOD, грань которого не лежит на
    тонкой занятости. Вне зоны тень берётся из кеша (`sunReach`), AO — 1;
  - луч начинает обход с уровня 0, за окном уровня 0 продолжает по грубым уровням;
    неизвестный чанк пуст (правило обхода), за последним уровнем — свет;
  - выборки: диск — равномерно по сферической шапке с косинусом радиуса
    `push.light.w`; AO — по косинусу полусферы; базис `voxelRayBasis` ↔
    `voxel_ray_turned`.
- **Модели:** с `VOXEL_RAYS_MODELS` (`sun_rays.comp`) `traceVoxelRay` после марша по
  миру ищет модели до точки попадания в мир (`traceModelRays`, раздел «Модели в
  лучах»); попадание в модель даёт `level` 0.
- **Сторож:** тесты `[rays]` (`tests/gfx/voxel_rays.test.cpp`) — acne на ровной
  земле и ступенях, стены, потолок пещеры, переход на грубые уровни, неизвестный
  чанк, качание, прижим к сетке, выборки, зона. Только C++: GLSL сверяют виды
  `sun shadow` и `ray occlusion`.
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
  - расстояния в обоих уровнях — в вокселях сетки: направление луча переводится той же
    матрицей без нормировки, поэтому параметр `t` общий;
  - нулевая составляющая направления — `±1e30` вместо обратной величины
    (`modelRayInverse` ↔ `safe_inverse`), шаг по оси 0;
  - глубина дерева меньше `model_ray_stack` (32), стек обхода — того же размера.
- **Сторож:** `[model_rays]` (`tests/gfx/model_ray_set.test.cpp`): упаковка объёма,
  сдвиг, масштаб, поворот и база сетки, старт внутри коробки, дерево против перебора
  на случайных лучах. GLSL сверяется видом `sun shadow` в сцене `turning-model`.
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
  - запись таблицы: меньше 256 — равномерный уровень страницы 0–255; 256 —
    неизвестно (чанк не загружен или ещё не освещён: небо 1, источники 0); от 512 —
    страница атласа `запись − 512`. Значения между 257 и 511 не пишутся. Открытый
    чанк над вершиной колонки — уровень `light_map::open_level` (небо 255, источники 0);
  - адрес таблицы тороидальный: `(воксель >> 3) & (table_side − 1)` в шейдере ↔
    `(чанк & 15) * 8 + страница` в `upload_channel_`. После сдвига окна слот ещё хранит
    чанк, вышедший из окна, а шейдер читает его как новый; поэтому `update` в кадр
    сдвига сначала переписывает все такие слоты (`displaced_`) и продолжает в
    следующем кадре, если не хватило staging;
  - страница атласа `p` лежит в углу `(p % X, (p / X) % Y, p / (X·Y)) * 8`:
    `atlas_corner` ↔ `lightAtlasCorner`. Байт атласа — сам уровень, `unorm` даёт
    `уровень / 255`; порядок байтов страницы `x + 8·y + 64·z` совпадает с `light_field`;
  - `atlas_pages + first_page` обязано помещаться в 16 бит, `max_level` — быть
    меньше `unknown_entry` (`static_assert`);
  - `lightField` переводит точку в абсолютные воксели через `occupancy_base.xyz * 64`
    и делает трилинейную выборку по восьми вокселям вокруг точки, сдвинутой на
    полвокселя по нормали. С `LIGHT_FIELD_AIR_ONLY` твёрдые по `lightFieldSolid`
    воксели выпадают, веса нормируются; все восемь твёрдые — берётся воксель перед
    гранью. `lighting.comp` определяет `lightFieldSolid` по кирпичам занятости
    уровня 0 (`set = 2`), незнакомый чанк считается воздухом;
  - свет источников в `lighting.comp`: `lamp_params.rgb · уровень^lamp_params.w`
    (`block_light_settings`: цвет на яркость и кривая), один цвет для всех;
  - пул дескрипторов рендерера считает `light_map::sampled_bindings` (4).
- **Выгрузка:** после переписанных при сдвиге слотов `update` за кадр проверяет
  `checks_per_frame` слотов окна (первый кадр — все) и сравнивает чанк, вид и ревизии
  полей; изменившийся канал слота целиком переписывает свои 8³ записей таблицы и
  смешанные страницы через staging кадра (`staged_size`, 4 МБ). Не хватило места —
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
  `UniformBufferObject` в `frame_uniform.glsl`; `cornersFromOccupancy`, `cornersAcross`,
  `cornerLevel` в `voxel.frag` — углы считает проход геометрии и кладёт в каналы r и g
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
