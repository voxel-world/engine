## Набор источников и пятен

Одна раскладка на шесть привязок
(`renderer::create_point_lights_descriptor_set_layout`): в `lighting.comp` (объявления в
`shaders/include/world_lighting.glsl`) это `set = 3`, в `light_cull.comp` — `set = 1`.

| Привязка | GLSL | Пишет C++ |
|---|---|---|
| 0 | `PointLights` | `light_buffer::update_descriptor_set_` |
| 1, 2 | `ClusterCounts`, `ClusterIndices` | `light_grid::rebuild_list_` через `counts_binding_of` / `indices_binding_of` для `cull_list::sources` |
| 3 | `Blobs` | `blob_buffer::write_binding_` |
| 4, 5 | `BlobCounts`, `BlobIndices` | то же для `cull_list::blobs` |

- `point_light_data` (`resource/light_buffer.cppm`) ↔ `PointLightData` в
  `world_lighting.glsl` и `light_cull.comp`: std430, 48 байт с хвостовым выравниванием.
- `blob_data` ↔ `BlobData` там же: `position_radius` (xyz ноги, w радиус пятна),
  `params` (x fall, y strength, z height, w reach), `cull_a` (xyz верх колонки,
  w радиус капсулы), `cull_b` (xyz низ). Пишет `blob_buffer::update`;
  `cull_a`/`cull_b` читают `light_cull.comp` и эталон в `light_grid::dispatch`,
  остальное — `blobShadow` в `world_lighting.glsl`.
- `light_cull_ubo` (`light_buffer.cppm`, пишет `light_grid::write_params_`) ↔
  `CullParams` в `light_cull.comp`, поля с теми же именами; `list` — значение
  `cull_list` (там же: 0 источники, 1 тела), шейдер сравнивает его с
  `cull_list_sources`.
- **Сторож:** `static_assert` на смещения и размер у всех трёх структур:
  `light_cull_ubo` (`z_scale` 64, `near_depth` 80, `screen_width` 96, `cap` 112,
  `list` 124, `orthographic` 128, `sizeof == 144`), `point_light_data` (`position` 0, `color` 16,
  `intensity` 32, `range` 36, `sizeof == 48`) и `blob_data` (`position_radius`
  0, `params` 16, `cull_a` 32, `cull_b` 48, `sizeof == 64`). Сдвиг только в
  шейдере не ловит ничто: позицию, `range` и `cull_*` косвенно сверяет
  `--verify-lights=N`; цвет, силу и `params` — только картинка.
- **Если разошлись:** свет не там или его нет, пятна не под телами; сдвинутый
  `range` даёт пустые или переполненные списки кластеров.
- Буферы растут по кадру в полёте, и дескриптор переписывается только у
  записываемого кадра — `docs/architecture/rendering.md`.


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
  - числа раскладки: окно 16 × 8 × 16, 16³ и 16³ чанков
    (`window_chunks_at`), сдвиг чанка 6, маска текселя `(511, 255, 511)`, 255 и
    127 (`OCCUPANCY_FINE_MASK`, `OCCUPANCY_TEXTURE_MASK`,
    `OCCUPANCY_COARSE_MASK`), первый бит известности уровня (0, 2048, 6144),
    80 слов `uvec4` — в шейдере это литералы; окно уровня 0 не куб, и номер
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
- **Сторож:** `static_assert` на `occupancy_params` (`valid` 48, размер 1328) и на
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
  - зона лучей `(416, 224, 416)` с краем `(32, 16, 32)` вокселей от глаза — та же
    граница, что `CORNER_REACH`: дальше начинается LOD, грань которого не лежит на
    тонкой занятости. Вне зоны тень берётся из кеша (`sunReach`), AO — 1;
  - луч начинает обход с уровня 0, за окном уровня 0 продолжает по грубым уровням;
    неизвестный чанк пуст (правило обхода), за последним уровнем — свет;
  - выборки: диск — равномерно по сферической шапке с косинусом радиуса
    `push.light.w`; AO — по косинусу полусферы; базис `voxelRayBasis` ↔
    `voxel_ray_turned`.
- **Сторож:** тесты `[rays]` (`tests/gfx/voxel_rays.test.cpp`) — acne на ровной
  земле и ступенях, стены, потолок пещеры, переход на грубые уровни, неизвестный
  чанк, качание, прижим к сетке, выборки, зона. Только C++: GLSL сверяют виды
  `sun shadow` и `ray occlusion`.
- **Если разошлись:** полосы и пила на ступенях (acne), тень отстаёт от заслона на
  долю вокселя или свет протекает по линии контакта, листва в чёрных точках.


## Кеш освещённости

- **C++:** `light_cache` (`resource/light_cache.cppm/.cpp`): `shapes` — сторона,
  сдвиг клетки и число проходов на каскад, блок 8 текселей, `light_cache_push`,
  `wrap_of`; хвост кадрового uniform `light_grid` (464) и `light_wrap[4]` (480),
  пишет `update_uniform_buffer`.
- **GLSL:** `shaders/include/light_cascades.glsl` — `LightPush`, три хранимых
  образа, `CELL_SHIFT`, `SIDE_MASK`; `shaders/light_cache.comp` — `LightBricks`,
  `BRICK_TEXELS`; `shaders/light_sources.comp` — `LightSources`; `world_lighting.glsl` —
  `lightCascades[3]` и `lightTints[3]` (`set = 6`, привязки 0 и 1),
  `cascadeLight`, `cascadeTint`, `cachedLight`, `LIGHT_CELL`, `LIGHT_SPAN`,
  `LIGHT_EDGE`.
- **Менять вместе:**
  - число каскадов, сторона и клетка: `cascade_count`/`shapes` ↔
    `CELL_SHIFT`/`SIDE_MASK`/`LAST_CASCADE` в compute ↔
    `LIGHT_CELL`/`LIGHT_SPAN`/`LIGHT_EDGE` во фрагменте. Массив `light_wrap` в
    uniform длиной 4, занято три;
  - каскад `k` читает занятость уровня `k`: клетка каскада равна блоку этого
    уровня, а правило «сплошная» считает его биты. Сменил клетку — смени уровень;
  - луч к небу каскада `k` идёт по уровням от `max(k − 1, 0)` и грубее
    (`columnSeesSky`) ↔ `light_cache::ray_levels`: по нему кеш решает, какой
    каскад будит дозаливка уровня занятости
    (`docs/architecture/rendering.md`). Разошлись — каскад не
    пересчитывается, когда занятость, которую читает его луч, изменилась;
  - запись очереди `ivec4`: xyz — блок в единицах блоков своего каскада, w —
    каскад в младших трёх битах и флаги: 8 — проход засевает небо, 16 —
    последний проход блока, 32 — обнулить `R` (слот отдан новому блоку), 64 —
    рядом есть излучатели. В C++ это `seeds_from_sky`, `last_pass`,
    `wipes_sources`, `near_sources`, в compute — те же имена заглавными; одна
    рабочая группа на запись (`dispatch(блоков, 1, 1)`, `local_size` 8³);
  - запись списка излучателей `ivec4` для `light_sources.comp`: xyz — клетка в
    текселях своего каскада, w — каскад в младших трёх битах, уровень 0–15 в
    битах 11:8 (`source_level_shift` ↔ `LEVEL_SHIFT`, `LEVEL_MASK`), цвет
    БЛОКА 3:3:2 в битах 19:12 (`source_tint_shift` ↔ `TINT_AT`, `TINT_MASK`;
    упаковка `packed_tint_of` ↔ `sourceColour` в `light_cache.comp`). Цвет
    у всех записей одного блока 2³ обязан совпадать — они пишут одну клетку
    без порядка; рабочая группа — 64 записи, число записей едет в
    `base_chunk.w`;
  - оттенок: текстура `rgba8` на каскад со стороной вдвое меньше
    (`light_cache::tint_shift` ↔ `TINT_SHIFT`), клетка — блок 2³ клеток света.
    `rgb` — три уровня света по компонентам, пишет только `settleTint` в
    `light_cache.comp`, одно вызывающее на блок (чётные локальные координаты;
    `local_size` обязан оставаться кратным блоку). `a` — цвет источника блока
    3:3:2 как `байт / 255`, пишет только `light_sources.comp` (и обнуляет флаг
    32). Очистка — нули. Фрагмент читает `.rgb` теми же координатами, что
    уровень, и делит на большую компоненту;
  - `lamp_params` кадрового uniform: `x` — яркость света ламп, `y` —
    насыщенность оттенка, `z` свободна, `w` — степень кривой
    (`update_uniform_buffer` ↔ `cachedLight` в `world_lighting.glsl` и `lightPixel` в `lighting.comp`);
  - пул дескрипторов рендерера (`renderer.cpp`) считает хранимые и выбираемые
    образы кеша поштучно: по два на каскад. Добавил текстуру — подними счёт,
    иначе Release молча работает, а валидация в Debug ругается на пул;
  - `light_cache_push` (64 байта): `base_chunk` — чанк камеры, `window[k]` —
    угол окна каскада в его текселях. Блок объявлен один раз, в
    `include/light_cascades.glsl`, вместе с образами, `CELL_SHIFT`, `SIDE_MASK`
    и `FULL_LEVEL`;
  - каналы: `A` — уровень неба, `B` — доля клетки под небом, `G` — уровень
    излучателей, `R` — излучение клетки; `R` пишет только `light_sources.comp`
    и обнуляет флаг 32, остальное пишет `light_cache.comp`, читает
    `cachedLight` (`.a` и `.g`). Очистка и «открыто» за последним каскадом —
    `(0, 0, 0, 1)`: `make_ready` ↔ `LIGHT_OPEN_SKY` ↔ `OPEN_SKY`;
  - `SOURCE_STRIDE` (1,25) в compute — тот же множитель, что `round_reach`
    (0,8) у динамических источников, записанный обратным числом;
  - шаг заливки `клетка / 15` в compute и запас пометки `flood_reach_voxels`
    (16) в C++: свет уходит на пятнадцать вокселей, и блок дальше запаса от
    правки не пересчитывается;
  - `light_wrap[k].xyz` — доля охвата каскада, на которую сдвинут угол чанка
    камеры: без неё тороидальная выборка читает чужой тексель. `w` свободны;
  - `LIGHT_EDGE` (96, 192, 480 вокселей) обязан быть меньше гарантированной
    половины окна: окно — половина охвата вокруг угла блока, камера не дальше
    четырёх текселей от него;
  - образы живут в раскладке `eGeneral` всегда: и хранимый, и выбираемый
    дескриптор объявлены с ней.
- **Наборы:** compute — `set = 0` занятость, `set = 1`: 0–2 каскады, 3 очередь
  блоков, 4 список излучателей, 5–7 оттенки (`light_cache::tint_binding`; на
  кадр в полёте); раскладка у обоих конвейеров одна. Фрагмент — `set = 6`:
  привязка 0 — уровни, 1 — оттенки, один набор на все кадры.
- **Сторож:** `static_assert` на `light_cache_push` (16, размер 64) и на
  смещения 464, 480, размер 560 кадрового uniform. Шейдеры не сверяет ничто:
  правку заливки проверяет глаз по режимам просмотра `sky light` и `block light`.
- **Если разошлись:** свет сдвинут на долю каскада или повторяется плиткой
  (`light_wrap`), блоки 8³ пятнами не на своих местах (очередь), свет обрезан
  квадратом вокруг камеры (`LIGHT_EDGE`), тени не досчитываются до края (число
  проходов меньше, чем клеток в пятнадцати шагах).


## Углы из занятости

- **C++:** `uniform_buffer_object::occupancy_eye` (848: xyz — глаз в вокселях от
  угла чанка камеры, w свободна) и `occupancy_base` (864: чанк камеры);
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
    (`occupancy_window_origin`): 480 по горизонтали и 224 по высоте; сейчас
    `CORNER_REACH` — `(416, 224, 416)`, по горизонтали он ещё и не заходит за
    начало LOD.
- **Сторож:** `static_assert` на смещения 432 и 448 и размер 768 у кадрового
  uniform, 16 и размер 48 у `world_push_constant_data`; раскладку объёма модели
  держит тест `bit rows of a model of any size say which voxels are there`. Ядро
  во фрагменте не сверяет ничто: запечённых углов, с которыми его сравнивали,
  больше нет. Правку проверяет глаз по видам `ambient occlusion` и `convexity`.
- **Если разошлись:** AO на чужой стороне грани или сдвинут на клетку; персонаж
  без AO либо с полосами от рельефа под ним; тёмные точки на кронах в ветер.


Контроль кластеров находится в `gfx_tests` (`tests/gfx/cluster_grid.test.cpp`), не в world/core. Сверка GPU через `--verify-lights=N` — отдельная диагностическая серия; не смешивай её с измерением стоимости. Динамические point lights текущего пути не получают отсечение стенами автоматически от depth buffer: наличие SSBO/кластеров само по себе тень не создаёт.
