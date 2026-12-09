## Кадровый uniform

- **C++:** `uniform_buffer_object`, `directional_light_data`, `fog_data`,
  `corner_shading_data`, `cluster_data` —
  `engine/gfx/src/render/render_uniforms.cppm`; заполняет
  `renderer::update_uniform_buffer` (`render/renderer.cpp`).
- **GLSL:** `UniformBufferObject` с вложенными `CornerShadingData` и
  `ClusterData` в `shaders/include/frame_uniform.glsl` — полная копия; её
  включают `voxel.vert`, `grass.vert`, `particle.vert`, `voxel.frag`,
  `mark.frag` и `lighting.comp`. `debug.vert` объявляет только `view` и `proj`.
- **Менять вместе:** порядок, тип и выравнивание каждого поля, включая поля
  вложенных `corner_shading` и `clusters`; смысл каждой компоненты
  `vec4`-параметров (`sky_params`, `lamp_params`, `glow_params`,
  `tonemap_params`, `blob_dims`) — он виден только там, где пишут, и там, где
  читают.
- **Сторож:** `static_assert(offsetof(...))` на `directional_light` (144) и
  каждое поле от `corner_shading` (224) до `shading_skips` (496), включая
  `cave_ambient` (240), `clusters` (384), `light_grid` (464) и `sky_window` (480), затем
  `inverse_projection` (512) и `inverse_view` (576), `previous_view_projection` (640),
  `jitter` (704), `sizeof == 720` под структурой и размеры
  вложенных `directional_light_data` (48), `corner_shading_data` и `cluster_data`. Шейдер они не видят: сдвинул поле в C++ — сборка встала, это и
  есть момент сдвинуть его в `frame_uniform.glsl`. Сдвиг только в шейдере не ловит ничто.
- `inverse_projection` и `inverse_view` — обратные к `proj` и `view` этого кадра;
  `lighting.comp` восстанавливает по ним и глубине положение пикселя. Перенос
  `inverse_view` не используется: к повороту прибавляется `viewPos`.
- `directional_light` — ключевой свет: солнце или луна (`key_light`). `color` пишется
  уже сформированной яркостью `directional_radiance` (`render_settings.cppm`: дневной
  и сумеречный переход солнца по высоте, подъём луны), `intensity` — 1;
  `calculateDirectionalLight` только умножает её на ламбертов множитель с `wrap`.
- `previous_view_projection` — `proj · view` прошлого кадра, без дрожания; на первом
  кадре равен текущему. Пишет `renderer::render_world_pass` после записи кадра.
- `jitter` — `xy` сдвиг проекции этого кадра в NDC (`halton_jitter` × 2 / размер
  кадра), `zw` пусты. `voxel.vert`, `grass.vert` и `particle.vert` прибавляют
  `jitter.xy · w` к `gl_Position` уже после `fragClipNow`, поэтому векторы движения
  дрожания не содержат; `lighting.comp` вычитает его из NDC пикселя перед
  восстановлением позиции. Вне TAA он нулевой.
- **Если разошлись:** неверные пиксели без единой ошибки; а если на чужое место
  попала граница цикла (`point_lights_count`, `clusters.cap`, `blob_dims`) —
  зависшее устройство.

Правила:

- Новое поле — только в конец, после `jitter`: префикс не сдвигается, и
  урезанные копии остаются верны. Добавь `static_assert` на его смещение и
  поправь `sizeof`.
- `vec3`, `vec4`, матрица, вложенная структура — `alignas(16)`; скаляр —
  `alignas(4)`. Скаляр сразу за `vec3` ложится в последние четыре байта его
  слота (так стоят `color` и `intensity`). Логическое поле — `uint32`, не
  `bool` (`fog.enabled`).
- Шейдер, которому нужно поле кадрового uniform, включает `frame_uniform.glsl`;
  своих урезанных копий блока не заводи (исключение — `debug.vert` с `view`/`proj`).
- Новый режим отладки: значение в конец `enum class debug_view` и имя в
  `debug_view_names` (`render/render_settings.cppm`), ветка
  `ubo.debug_view == N` в `lighting.comp` с тем же числом. Исключения —
  `occupancy` и `overdraw`: они рисуются прямым проходом в сцену мимо G-buffer
  (`renderer::draws_forward_`).
- `shading_skips.x` — битовая маска выключенных частей шейдинга: биты пишет
  `shading_parts::skips()` (`render_settings.cppm`), читают константы `SKIPS_*`
  в `frame_uniform.glsl`: углы гасит `voxel.frag`, остальное — `lighting.comp`. Номера бит записаны дважды и ничем не сверяются; разойдутся —
  ключ `--skip` выключит не ту часть, и разбор цены кадра соврёт молча.
- Вид `overdraw` (`debug_view == 12`) живёт в трёх местах: `overdraw.frag`,
  пишущий единицу, конвейер с аддитивным смешением в цель сцены
  `overdraw_pipeline_` в `renderer::create_graphics_pipeline` и тепловая шкала в
  `composite.frag`, которую включает `params.w` постпрохода — в него
  `post_process::draw_composite` кладёт `overdraw_view_full_scale`, а в обычном
  виде ноль (`docs/architecture/rendering.md`).


## G-buffer

- **C++:** `gbuffer_formats` и `gbuffer` — `engine/gfx/src/render/gbuffer.cppm`;
  `pack_normal`/`unpack_normal` там же повторяют упаковку нормали для тестов
  (`tests/gfx/gbuffer.test.cpp`).
- **GLSL:** `GSurface`, `encodeSurface`, `decodeSurface`, `encodeNormal`,
  `decodeNormal` — `shaders/include/gbuffer.glsl`. Пишут `voxel.frag` (мир, трава,
  частицы) и `mark.frag`, читает `lighting.comp`. Каркас рисует `wireframe.frag`
  прямым проходом в сцену; для прямого прохода у маркера окклюзии свой конвейер
  `marked_forward_pipeline_` с одной целью и шейдером `mark_forward.frag`.

| Цель | Формат | Каналы |
|---|---|---|
| 0 albedo | `R8G8B8A8Srgb` | rgb — цвет вокселя, a — доля вспышки |
| 1 normal | `A2B10G10R10Unorm` | rg — октаэдрическая нормаль 10+10 (ноль в коде 512, шаг 1/511), b — код состояния (`state`, младшие 6 бит) и биты стен перед гранью (`walls`, старшие 4 бита: +u, −u, +v, −v, оси грани `(axis+1)%3`, `(axis+2)%3`; пишет `voxel.frag`, читает `lighting.comp` для карты тени солнца), a — флаги старта луча `rayFlags` в двух битах (`/3`): `RAY_SWAYS` 1 — поверхность качается, `RAY_OFF_GRID` 2 — поверхность не лежит на сетке занятости: модель (`|fragInstanceLight.z| > 0,5` — со своим объёмом или без него), трава, маркер |
| 2 shading | `R8G8B8A8Unorm` | r — затенение углов, g — выпуклость (обе уже в степени `ao_curve`/`convex_curve`), b — свечение (`glow`), a — строка материала |
| 3 motion | `R16G16Sfloat` | смещение пикселя за кадр в долях экрана: текущая позиция минус прошлая (`motionOf` в `shaders/include/motion.glsl`), без дрожания |
| глубина | формат `find_depth_format` | обратный Z, очистка нулём; ноль — небо |

- **Менять вместе:** порядок целей в `gbuffer::targets`, `layout(location = N)`
  выходов `voxel.frag` и `mark.frag`, привязки 0–3 набора 1 в `lighting.comp` и
  `lighting_pass::bind_inputs`; смысл каждого канала в обеих функциях
  `gbuffer.glsl`; упаковка нормали в `gbuffer.glsl` и `gbuffer.cpp`; биты
  `rayFlags` — `gbuffer.glsl` ↔ `voxel_ray_surface` (`resource/occupancy_layout.cppm`),
  их ставят `voxel.frag` (`FLAT_ONLY` → качание, `fragInstanceLight.z > 0.5` → свой
  объём) и `mark.frag`.
- **Если разошлись:** неверный свет без ошибок валидации; число выходов,
  несовпадающее с `color_count`, ловит валидация при создании конвейера.
- Свечение хранится в восьми битах: значения вне [0, 1] обрезаются.

## Проход освещения

| Набор | C++ | GLSL |
|---|---|---|
| 0 | кадровый uniform | `UniformBufferObject` |
| 1 | `lighting_pass::set_`: 0–3 цели G-buffer, 4 глубина, 5 освещённый кадр `lighting_inputs::lit` (`eGeneral`, запись), 6 тень и AO лучей `lighting_inputs::rays` (`eGeneral`, выборка), 7 прямой свет `lighting_inputs::direct` (`eGeneral`, выборка) | `gAlbedo`, `gNormal`, `gShading`, `gMotion`, `gDepth`, `scene`, `rayLight`, `directLight` |
| 2 | `occupancy_clipmap::get_descriptor_set` кадра (`lighting_sets::occupancy`) | `occupancy.glsl` с `OCCUPANCY_SET 2`; `lightFieldSolid` |
| 3 | набор источников и пятен | `world_lighting.glsl`, `light_pool.glsl` |
| 4 | `static_emitter_set::get_set` кадра (`lighting_sets::emitters`) | `light_tree.glsl` с `LIGHT_TREE_SET 4` |
| 5 | `light_candidates::get_read_set` (`lighting_sets::candidates`): 0 таблица страниц, 1 кандидаты | `light_candidates.glsl` с `LIGHT_CANDIDATES_SET 5` |
| 6 | `light_map::get_set` | `skyTable`, `skyAtlas`, `blockTable`, `blockAtlas` (`light_field.glsl`) |
| 7 | `sun_shadow_map::get_set` кадра (`lighting_sets::sun_map`) | `sun_map.glsl` с `SUN_MAP_SET 7` |
| push | `lighting_push` (48 байт): `sky` — цвет неба в сцене, `extent.xy` — размер кадра, `extent.z` — откуда тень и AO в этом кадре (бит 0 лучевое солнце, 1 AO, 2 карта тени солнца — `lighting.comp` сам фильтрует карту в зоне лучей; `trace_rays_` ↔ `LIGHT_SUN_RAYS`/`LIGHT_AO_RAYS`/`LIGHT_SUN_MAP`), `rays.x` — сила лучевого AO, `rays.y` — `bounce` поля блоков внутри зоны прямого света | `LightingPush` |

Раскладки наборов 0, 2, 3, 4 и 6 видимы стадии compute; барьер `light_grid` после
отсева ждёт и фрагментную, и вычислительную стадию.

## Временное сглаживание

| Набор | C++ | GLSL |
|---|---|---|
| 0 | кадровый uniform (`inverse_projection`, `inverse_view`, `viewPos`, `previous_view_projection` — для движения неба) | `UniformBufferObject` |
| 1 | `temporal_aa::bind_inputs`, по набору на слот истории: 0 освещённый кадр, 1 глубина, 2 motion, 3 прошлая история (выборка); 4 изображение сцены, 5 своя история (`eGeneral`, запись) | `lit`, `depthMap`, `motionMap`, `history`, `resolved`, `historyOut` |
| push | `taa_push` (48 байт): `extent.xy` — размер окна, `extent.z` ≠ 0 — кадр копируется без истории (TAA выключен или история пуста); `params.x` — вес истории; `source.xy` — размер рендера (`render_extent_`), `source.z` ≠ 0 — кадр увеличивается до окна | `TaaPush` |

- Истории — `temporal_aa::history_format` (`R16G16B16A16Sfloat`), как у сцены:
  `rgbOf`/`ycocgOf` и альфа (доля свечения для bloom) проходят без потерь. Слоты
  чередует `temporal_aa::advance`; набор слота пишет свою историю и читает другую.
- `renderer::taa_fresh_` поднимается после изменения размера, прямого прохода и
  отладочного вида; первый кадр после него только копирует.
- `halton_jitter` и `halton_phase_count` держат тесты `[taa]`.
- **Если разошлись:** мусор или чёрные пятна в первых кадрах, шлейфы, дрожание
  неподвижной сцены на полпикселя.

## Лучи по занятости

Проходы `sun_rays.comp`, `ao_rays.comp` и `ray_denoise.comp` (`voxel_rays`,
`render/voxel_rays.cppm/.cpp`) делят одну раскладку конвейера; общее объявление —
`shaders/include/ray_frame.glsl`. Набор 3 — модели для лучей (`voxel_rays_sets::models`),
его объявляет только `sun_rays.comp`.

| Набор | C++ | GLSL |
|---|---|---|
| 0 | кадровый uniform | `UniformBufferObject` |
| 1 | `voxel_rays::write_sets_`, по набору на слот истории (`sampled_bindings` 9, `storage_bindings` 5): 0 глубина, 1 нормаль, 2 motion (`eShaderReadOnlyOptimal`); 3 сырая тень, 4 сырое AO, 5 прошлая история, 6 прошлая глубина истории, 7 своя история, 8 своя глубина истории (выборка, `eGeneral`); 9 сырая тень, 10 сырое AO, 11 своя история, 12 своя глубина истории, 13 итог (запись, `eGeneral`) | `depthMap` … `depthNow`, `sunTracedOut` … `denoisedOut` |
| 2 | `occupancy_clipmap::get_descriptor_set` кадра | `occupancy.glsl` с `OCCUPANCY_SET 2` |
| 3 | `model_ray_set::get_set` кадра | `model_rays.glsl` с `MODEL_RAYS_SET 3` (только `sun_rays.comp`) |
| push | `voxel_rays_push` (48 байт): `extent.xy` — размер кадра, `.z` — номер кадра лучей, `.w` — `ray_flags` (1 солнце, 2 AO, 4 без шумоподавления, 8 история пуста, 16 пространственный фильтр, 32 `sun_idle` — ключевой свет тёмный, луч солнца не пускается, история солнца держится, 64 `sun_fresh` — свет повернулся, история солнца заменяется лучом этого кадра); `light.xyz` — направление на ключевой свет, `.w` — косинус радиуса диска; `reach` — дальность луча солнца и AO в вокселях, предел длины истории в кадрах, `2·tan` радиуса диска | `RayPush` |

| Цель | Формат | Каналы |
|---|---|---|
| сырая тень | `R16G16Sfloat`, полный кадр | r — видимость диска (0/1), g — расстояние до заслона в вокселях, 0 — заслона нет; g = −2 (`RAY_SUN_SKIPPED`) — пиксель другой стороны шахматки, луч в этом кадре не пускался, тень восстанавливает накопление по соседям |
| сырое AO | `R16G16Sfloat`, половина по обеим осям | r — доля открытого луча: 1 — свободен, иначе расстояние до заслона / `ao_reach`; g — глубина вида пикселя-источника со знаком (`markedDepth`: минус — поверхность модели), 0 — небо; луч ячейки выходит из пикселя `aoPixelOf` (`ambient_pixel_of`), порядок четырёх пикселей блока 2×2 меняется по номеру кадра |
| история ×2 | `R16G16B16A16Sfloat` | r — тень, g — AO, b — расстояние до заслона, a — длина истории в кадрах |
| глубина истории ×2 | `R16Sfloat` | глубина вида пикселя со знаком (`markedDepth`): минус — поверхность модели (`RAY_OFF_GRID`), 0 — небо. История и фильтр не смешивают модель с миром (`sameKind`), иначе стопа персонажа оставляет на земле затухающий след |
| итог | `R8G8B8A8Unorm` | r — тень, g — AO; читает `lighting.comp` (`rayLight`) |

- **Менять вместе:** номера привязок и форматы целей — `voxel_rays.cppm/.cpp` ↔
  `ray_frame.glsl`; `voxel_rays_push` и `ray_flags` ↔ `RayPush` и `RAYS_*`;
  порядок пикселей блока AO `ambient_order` ↔ `aoPixelOf`; размер сетки AO
  `ambient_extent_of` ↔ `aoExtent`; шахматка тени `sun_pairs_of` и `sun_traced_side` ↔
  сетка пар и `sunTracedSide`.
- **Сторож:** `static_assert` на смещения `voxel_rays_push` (16, 32, размер 48);
  тесты `[rays]` — упаковка push, порядок блока AO, шахматка тени, эталон старта луча и выборок.
  Шейдеры не сверяет ничто, кроме видов `sun shadow` и `ray occlusion`.
- `sun_rays.comp` запускается сеткой пар (`sun_pairs_of`: половина ширины, полная
  высота). Поток пары трассирует пиксель стороны `sun_traced_side` ↔ `sunTracedSide`
  (строка плюс номер кадра, младший бит) и пишет второму `RAY_SUN_SKIPPED` в g, если тот
  смотрит на свет внутри зоны; отвёрнутые и внешние пиксели получают ответ без луча.
  При `RAYS_FRESH`, `RAYS_SUN_FRESH` и `RAYS_RAW` лучи пускают оба пикселя пары.
  `ray_denoise.comp` заполняет пропущенный пиксель по четырём соседям-крестом этого кадра
  (`sunFilled`): если все четыре трассированы и совпали — их значение, иначе среднее
  соседей той же грани (нормаль ≥ 0,9, тот же знак `markedDepth`, вес плоскости); без
  годных соседей пиксель держит тень истории (`RAY_SUN_KEPT`). При `RAYS_SUN_IDLE` проход
  солнца не запускается, накопление держит тень, блокер и длину истории, а
  `lighting.comp` по-прежнему берёт тень из истории.
  `RAYS_SUN_FRESH` ставит `renderer`, когда `key_light_jumped` (направление последней
  трассировки хранит `sun_traced_toward_`): тень и блокер берутся из луча, длина истории — не
  больше 4 кадров.
  Тень, разошедшаяся с историей больше чем на 0,98, укорачивает её до 4 кадров. Если с
  историей пикселя разошлись не меньше двух третей трассированных лучей окна 3×3 (не меньше
  трёх, `sunAround`), тень и блокер заменяются: тень — средним окна, блокер — этим кадром.
- Слоты истории чередует `voxel_rays::advance`; `renderer::rays_fresh_`
  поднимается после изменения размера, прямого прохода и кадра без лучей.
- **Если разошлись:** тень сдвинута или в полосах по пикселям, AO сеткой 2×2,
  шлейфы тени за движущейся камерой.


## Карта тени солнца

`sun_shadow_map` (`render/sun_shadow_map.cppm/.cpp`) ↔ `shaders/include/sun_map.glsl`,
`sun_map_build.comp`. Тень по карте считает `lighting.comp` (`sunMapShadow`, набор 7).

| Привязка | C++ | GLSL |
|---|---|---|
| 0 | uniform `gpu_sun_map_params` кадра: `shown`, `building`, `models` (`gpu_sun_map_version`, по 96 байт), `filter` (разброс диска, радиус поиска в вокселях, наименьший радиус в текселях, номер кадра шума 0–63) | `SunMapParams` (`blur` вместо `filter` — слово занято в GLSL) |
| 1 | образ R32F, массив из `sun_map_layers` = 5 слоёв, `eGeneral`, запись | `sunMapOut` (только с `SUN_MAP_WRITES`) |
| 2 | тот же образ, nearest-сэмплер | `sunMapLayers` |
| push сборки | `sun_map_job` (32 байта): `job.x` — тип `sun_map_jobs` (0 мир, 1 модели — прямоугольник объединения прошлого и нынешнего, вне моделей тексель пишется пустым), `.y` — каскад; `rect` — начало и размер в текселях | `SunMapJob` |

`gpu_sun_map_version`: `toward.xyz` — направление на солнце, `.w` — старт марша t0 над
якорем; `across`/`up.xyz` — ортонормированный базис плоскости, `across.w` — длина марша,
`up.w` = 1 — версия готова; `anchor.xyz` — воксель якоря, `.w` — первый слой версии;
`cascades[i]` — начало сетки u, v, тексель, сторона (у слоя моделей `cascades[1]` —
прямоугольник записи x0, y0, x1, y1). Тексель хранит t входа в воксель от якоря вдоль
−L, нет заслона — −1e30 (`SUN_MAP_EMPTY`).

- **Менять вместе:** `gpu_sun_map_version`, `gpu_sun_map_params`, `sun_map_job` ↔
  `SunMapVersion`, `SunMapParams`, `SunMapJob`; константы каскадов и слоёв ↔ их чтение
  в `sun_map.glsl`; биты `walls` ↔ `wallsOf` в `voxel.frag` и `SUN_WALL_*`.
- **Сторож:** тесты `[sun-map]` — базис, привязка сетки к миру, расписание версий,
  прямоугольник моделей, переход на полную пересборку; шейдеры сверяет вид `sun shadow`.

## Прямой свет

| Набор | C++ | GLSL |
|---|---|---|
| 0 | кадровый uniform | `UniformBufferObject` |
| 1 | `direct_rays::sets_[written]`: 0 глубина, 1 нормаль, 2 движение, 3 сырое, 4–5 история и глубина прошлого слота, 6–7 текущего (выборка); 8 сырое, 9 история, 10 глубина, 11 итог (`rgba16f`, запись); 12 резервуары прошлого кадра, 13 временные, 14 итоговые, 15 пробы эталона | `direct_frame.glsl` |
| 2 | занятость кадра | `occupancy.glsl` с `OCCUPANCY_SET 2` |
| 3 | набор источников и пятен | `light_pool.glsl` |
| 4 | дерево излучателей | `light_tree.glsl` |
| 5 | `light_candidates::get_read_set` | `light_candidates.glsl` |
| 6 | `model_ray_set::get_set` кадра | `model_rays.glsl` с `MODEL_RAYS_SET 6` |
| push | `direct_rays_push` (32 байта): `extent` (ширина, высота, кадр, флаги `direct_flags`), `tune` (кадры истории, радиус соседей в ячейках, число соседей, начальные выборки) | `DirectPush` |

Общие функции поверхности и плоскости (`raySurfaceAt`, `markedDepth`, `planeOf`,
`planeWeight`) лежат в `ray_surface.glsl` и ожидают в шейдере `depthMap`, `normalMap` и
`push.extent`; их подключают `ray_frame.glsl` и `direct_frame.glsl`. Луч тени прямого света —
`direct_shadow.glsl` (`direct_shade.comp`, `direct_reference.comp`).

## Наборы и вершинный вход

| Конвейер | Набор | C++ | GLSL |
|---|---|---|---|
| мировой | 0 | `uniform_buffer_object` | `UniformBufferObject` |
| | 1 | `combined_buffer::update_descriptor_set_`: 0 модели, 1 нормали (столбец 3 — вспышка и адрес углов), 2 квады, 3 матрицы прошлого кадра | `ModelMatrices`, `NormalMatrices`, `Quads`, `PreviousModels` |
| | 2 | `vacant_descriptor_sets_` — пустой набор, держит номера следующих | не объявлен |
| | 3 | набор источников и пятен | см. выше |
| | 4 | `palette_buffer` | `PaletteBuffer` |
| | 5 | `occupancy_clipmap::get_descriptor_set` | `OccupancyParams`, `occupancyBricks[3]`, `ModelOccupancy` |
| | 6 | `light_map::get_set` | `skyTable`, `skyAtlas`, `blockTable`, `blockAtlas` |
| | push | `world_push_constant_data` (48 байт, вершинный шаг): ветер, сетка, ветер прошлого кадра | `WorldPush` |
| мировой | location 2 | `quad::get_attribute_descriptions`: `eR32Uint`, по инстансу | `in uint inInstanceIndex` |
| вид занятости | 0 | `occupancy_clipmap::get_descriptor_set` | `OccupancyParams`, `occupancyBricks[3]` |
| | push | `occupancy_view_push` (112 байт, фрагментный шаг) | `OccupancyViewPush` |
| травы | 0, 2, 3, 4, 5, 6 | те же наборы, что у мирового, но привязаны с раскладкой травы | `grass.vert` + общий `voxel.frag` |
| | 1 | `grass_renderer::ensure_frame_buffers_`: 0 инстансы, 1 квады | `Instances`, `Quads` |
| | push | `grass_push_constants` (64 байта, вершинный шаг) | `GrassPush` |

Номера наборов в `bindDescriptorSets` у `render_world`, травы и частиц обязаны совпадать с `set = N` в шейдерах. Здесь расхождение ловят слои
валидации.

Трава: `grass_instance` (`place`, `light` — по `vec4`, 32 байта, `static_assert` в
`grass_renderer.cppm`) повторяет `GrassInstance` в `grass.vert`, а
`grass_push_constants` (`wind`, `eye`, `shape`, `previous_wind`) — `GrassPush`. Выходы `grass.vert`
обязаны совпадать с входами `voxel.frag` по location, как у `voxel.vert`: меняешь
вход фрагментного шейдера — правь оба вершинных. `shape.y` — половина
`grass_tuft_footprint`, `shape.z` — `grass_tuft_max_height`: шейдер центрирует модель и
считает высоту для ветра по ним.

Ветер: `wind` в `WorldPush` — `xy` направление, `z` размах
листвы в вокселях, `w` время, умноженное на скорость; пишет `renderer::wind_push_`.
У травы `GrassPush.wind.w` — время без скорости, скорость в `shape.w`. Формула порыва
одна в `grass.vert` и в `leafSway` (`voxel.vert`): правишь одну —
правь обе, иначе трава и кроны качаются врозь. `static_assert` на размер
push-структуры стоит в `render_uniforms.cppm`; шейдер его не видит.

## Векторы движения

- Вершинные шейдеры мира, травы и частиц отдают `fragClipNow` (location 4) и
  `fragClipBefore` (location 5) — клип-позиции этого и прошлого кадра; `voxel.frag` и
  `mark.frag` пишут из них цель motion. Прошлая позиция строится тем же путём, что
  текущая, но из прошлых входов: `previous_view_projection`, `PreviousModels`,
  `previous_wind` (кроны через `leafSway`, трава через `bendOf`), у частиц —
  `particle_instance::previous` ↔ `Particle.previous`.
- **Прошлые матрицы моделей** пишет `combined_buffer`: при первом за кадр
  `write_transform` в слот уходит матрица, показанная в прошлом кадре
  (`instance_allocation::before`); через кадр без движения `settle_motion` выравнивает
  её с текущей. Кто двигался, помнит `motion_ledger` (тесты `[motion]`).
  Перестановка слота в `free` переносит и прошлую матрицу.
- **Ветер прошлого кадра** — `renderer::previous_wind_` и
  `grass_renderer::push_.previous_wind`; на первом кадре равен текущему.
- **Частицы:** `particle_renderer::shown_before_` помнит позицию и возраст в слоте;
  слот с новым, более молодым, обитателем получает прошлую позицию, равную текущей.
- **Если разошлись:** шлейфы и дрожание у движущихся предметов после TAA; вид
  `motion` (`debug_view == 13`) показывает поле: красный и зелёный — движение по
  +x и +y, синий — по отрицательным.
