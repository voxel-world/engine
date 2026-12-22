## Набор пятен

Одна раскладка на привязки 1–3 (`renderer::create_point_lights_descriptor_set_layout`):
в `lighting.comp` это `set = 3` (объявления пятен — `world_lighting.glsl`, номер кластера —
`blob_clusters.glsl`), в `light_cull.comp` — `set = 1`. Наборы на кадр в полёте выделяет
рендерер (`renderer::light_sets_`). Привязки 0 нет: записей точечных источников в этом
наборе больше нет, огни сущностей читает только `point_light_set` (раздел «Точечные огни»).

| Привязка | GLSL | Пишет C++ |
|---|---|---|
| 1 | `Blobs` | `blob_buffer::write_binding_` |
| 2, 3 | `BlobCounts`, `BlobIndices` | `light_grid::rebuild_frame_` (`blob_counts_binding`, `blob_indices_binding`) |

Кластерный отсев остался только для пятен.

- `blob_data` ↔ `BlobData` в `world_lighting.glsl`: `position_radius` (xyz ноги,
  w радиус пятна), `params` (x fall, y strength, z height, w reach), `cull_a` (xyz верх
  колонки, w радиус капсулы), `cull_b` (xyz низ). Пишет `blob_buffer::update`;
  `cull_a`/`cull_b` читают `light_cull.comp` и эталон в `light_grid::dispatch`,
  остальное — `blobShadow`.
- `light_cull_ubo` (`light_buffer.cppm`, пишет `light_grid::write_params_`) ↔
  `CullParams` в `light_cull.comp`, поля с теми же именами; отсев только для тел
  (`shape_count` — число пятен).
- **Сторож:** `static_assert` на смещения и размер: `light_cull_ubo`
  (`z_scale` 64, `near_depth` 80, `screen_width` 96, `cap` 112, `orthographic` 124,
  `sizeof == 128`) и `blob_data`
  (`position_radius` 0, `params` 16, `cull_a` 32, `cull_b` 48, `sizeof == 64`);
  отсев пятен — `--verify-lights=N`.
- **Если разошлись:** пятна не под телами или пропадают у края кластера.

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
  `asset::pack_occupancy_bricks`, маска качания — `asset::pack_grown_occupancy_bricks`;
  `occupancy_params` и запись текстур —
  `resource/occupancy_clipmap.cppm/.cpp`; `occupancy_view_push` —
  `render/occupancy_view.cppm`.
- **GLSL:** `shaders/include/occupancy.glsl` — `OccupancyParams`,
  `occupancyBricks[3]`, `occupancySway`, `occupancyKnows`, `occupancyAt`,
  `occupancyBrickBit`, `occupancySwayAt`, `marchOccupancy`; `OccupancyViewPush` в `occupancy_view.frag`. Включающий файл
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
  - маска качания `occupancySway` (привязка 3, `R8_UINT`, раскладка уровня 2: тексель на 8³
    вокселей, бит на клетку 4³ в порядке блока): бит стоит, если в клетке или в соседней
    по 26 направлениям внутри того же чанка есть вокселы качающихся материалов
    (`material_catalog::swaying`). Пишется вместе с уровнем 0 тем же слотом и верна там, где
    чанк известен на уровне 0; у сплошного и пустого чанка она нулевая;
  - `occupancy_view_push` (112 байт): `eye` — точка в вокселях от угла
    `base_chunk`, `w` — дальность; `corners` — направления в углы кадра в порядке
    верх-лево, верх-право, низ-право, низ-лево; `tonemap`; `base_chunk`.
- **Наборы:** у вида занятости `set = 0`: 0 — `OccupancyParams`, 1 — три
  `usampler3D`, 2 — `ModelOccupancy`, 3 — `occupancySway`; пул дескрипторов считает
  `occupancy_clipmap::sampled_images` (4) на кадр. Набор на кадр в полёте: параметры у каждого кадра свои, текстуры
  общие.
- **Сторож:** `static_assert` на `occupancy_params` (`valid` 48, размер 1584) и на
  `occupancy_view_push` (16, 80, 96, размер 112); тесты `[occupancy]` в
  `tests/gfx/occupancy_march.test.cpp`, `tests/gfx/occupancy_bricks.test.cpp` (в том числе
  расширенная маска) и `tests/core/model/occupancy_bricks.test.cpp`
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
    сетки, если она ближе `0,04`; у качающейся поверхности (`RAY_SWAYS`) начало сначала
    возвращается в положение покоя: из точки вычитается `leafSwayInGrid` — `leafSway`
    `voxel.vert` с решёткой в вокселях сетки (`light_grid`) и ветром кадра `ubo.wind`;
    решётка 8 вокселей совпадает с решёткой меша, пока чанки выровнены по 8 вокселей;
    такой луч идёт по неподвижной занятости (`VoxelRay.still` бесконечно);
  - луч от неподвижной поверхности идёт `marchSwayingOccupancy`: после `VOXEL_RAY_STILL`
    (1,5 вокселя) в клетке 4³ с битом маски качания он проверяет занятость уровня 0 в точке,
    сдвинутой на `−leafSwayNear` центра клетки (`windAt · wind.z` — то же смещение, что
    `leafSway`, без решётки), и шагает по вокселю; в клетке без бита с ненулевым текселем
    маски шаг не длиннее клетки, пустой грубый блок 8³ маску не читает. Тень качающейся
    листвы на земле и стенах поэтому идёт вместе с листвой. Эталона на C++ у этого обхода нет;
  - `pointVisibility` (`point_shadow.glsl`) идёт тем же обходом;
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
  `lights.y`, `lights.z` и `lights.w` не заняты (0), `tune.x` —
  порог вклада (ниже него огонь светит, но без луча и с общей видимостью), `tune.y`, `tune.z` и `tune.w` не заняты (0), `shadow.z` — доля света `bounce` за моделью (за рельефом 0) в тысячных (`POINT_BOUNCE_STEP`); `light_tile_most_words` ↔ `LIGHT_TILE_MOST_WORDS`
  задаёт и общие массивы плитки (`groupLights` хранит `vec4` положение и дальность,
  `groupWeight` — вес огня,
  `groupLightIndex` — индекс огня в младших 8 битах и полуразмер коробки по осям в трёх
  старших байтах шагом 1/64 вокселя, `tileLightPacked` / `tileLightIndexOf` /
  `tileLightHalfOf`; индекс меньше 256 = `light_tile_most_words` · 32). Тест `[lights][tiles]`.
- **Менять вместе:** `gpu_point_light` ↔ `PointLight` (48 байт std430): `position` 0,
  `range` 12, `half_size` 16 (полуразмер коробки в вокселях, у одиночного огня
  `point_light_half_voxel` ↔ `POINT_LIGHT_HALF_VOXEL` = 0,5), `skip_model` 28 (читает только
  CPU для деревьев моделей), `weight` 32 (множитель света `pointLightGeometry`: 1 у одиночного огня,
  у слитого — сумма весов огней на квадрат отношения их дальности к общей; хвост до 48 —
  выравнивание `vec3`); цвет огня — общий `lamp_params`, своего у записи нет;
  `point_light_reach_gain` ↔ `pointLightReachGain` — запас к дальности при отборе по сфере
  от точки грани: длина `pointLightInner` плюс подъём к воздушной клетке
  `point_light_field_lift` ↔ `POINT_FIELD_LIFT` (0,5); этим запасом растут сфера отбора,
  сфера плитки и радиус дерева моделей.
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
    есть. На грани сетки (`lightOnGridFace`) поле — ядро `lightKernel` (`light_kernel.glsl`, общее с `pointFieldAt`) по слою 4×4
    перед гранью, занятость слоя — `occupancyWindow`: записи таблицы берутся для не больше чем 2×2 страниц слоя, шестнадцать
    вокселей читаются `texelFetch` без аппаратной фильтрации, веса ядра умножаются на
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
  736 кадрового uniform; `[light_column]`, `[light_field]` и тесты стриминга проверяют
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
