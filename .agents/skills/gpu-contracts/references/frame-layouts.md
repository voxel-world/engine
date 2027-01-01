## Кадровый uniform

- **C++:** `uniform_buffer_object`, `directional_light_data`, `fog_data`,
  `corner_shading_data` —
  `engine/gfx/src/render/render_uniforms.cppm`; заполняет
  `renderer::update_uniform_buffer` (`render/renderer.cpp`).
- **GLSL:** `UniformBufferObject` с вложенным `CornerShadingData`
  в `shaders/include/frame_uniform.glsl` — полная копия; её
  включают `voxel.vert`, `grass.vert`, `particle.vert`, `voxel.frag`,
  `mark.frag` и `lighting.comp`. `debug.vert` объявляет только `view` и `proj`.
- **Менять вместе:** порядок, тип и выравнивание каждого поля, включая поля
  вложенного `corner_shading`; смысл каждой компоненты
  `vec4`-параметров (`sky_params`, `lamp_params`, `glow_params`,
  `tonemap_params`) — он виден только там, где пишут, и там, где
  читают.
- **Сторож:** `static_assert(offsetof(...))` на `directional_light` (144) и
  каждое поле от `corner_shading` (224) до `shading_skips` (432), включая
  `cave_ambient` (240; w — дальность света у камеры `cave_reach`), `sky_params` (256;
  x — `sky_curve`, y — `sun_curve`, z — уровень неба у глаза 0…1, `sky_level_around`), `fog` (336;
  32 байта, `static_assert(sizeof(fog_data) == 32)`: после `enabled` — `detail_near`
  и `detail_far`, границы затухания деталей в глубине вида, `float max` — без
  затухания; `detailFade` в `frame_uniform.glsl`), `voxel_grid` (400) и `sky_window` (416), затем
  `inverse_projection` (448) и `inverse_view` (512), `previous_view_projection` (576),
  `jitter` (640), `wind` (656), `sizeof == 672` под структурой и размеры
  вложенных `directional_light_data` (48) и `corner_shading_data`. Шейдер они не видят: сдвинул поле в C++ — сборка встала, это и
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
- **Если разошлись:** неверные пиксели без единой ошибки.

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
- Вид `overdraw` (`debug_view == 9`) живёт в трёх местах: `overdraw.frag`,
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
| 1 normal | `A2B10G10R10Unorm` | rg — октаэдрическая нормаль 10+10 (ноль в коде 512, шаг 1/511), b — код состояния (`state`, биты 0–5) и открытое небо над верхней гранью летящего зерна (`openSky`, бит 6), a — флаги старта луча `rayFlags` в двух битах (`/3`): `RAY_SWAYS` 1 — поверхность качается, `RAY_OFF_GRID` 2 — поверхность не лежит на сетке занятости: модель (`|fragInstanceLight.z| > 0,5` — со своим объёмом или без него), трава, маркер |
| 2 shading | `R8G8B8A8Unorm` | r — затенение углов, g — выпуклость (обе уже в степени `ao_curve`/`convex_curve`), b — ореол (`glow`, доля вокселя), a — строка материала |
| 3 motion | `R16G16Sfloat` | смещение пикселя за кадр в долях экрана: текущая позиция минус прошлая (`motionOf` в `shaders/include/motion.glsl`), без дрожания |
| глубина | формат `find_depth_format` | обратный Z, очистка нулём; ноль — небо |

- **Менять вместе:** порядок целей в `gbuffer::targets`, `layout(location = N)`
  выходов `voxel.frag` и `mark.frag`, привязки 0–3 набора 1 в `lighting.comp` и
  `lighting_pass::bind_inputs`; смысл каждого канала в обеих функциях
  `gbuffer.glsl`; упаковка нормали в `gbuffer.glsl` и `gbuffer.cpp`; биты
  `rayFlags` — `gbuffer.glsl` ↔ `voxel_ray_surface` (`resource/occupancy_layout.cppm`),
  их ставят `voxel.frag` (`FLAT_ONLY` → качание, `fragInstanceLight.z > 0.5` → свой
  объём) и `mark.frag`. Признак `openSky` хранится отдельно от этих флагов.
  Его передают `particle_instance::previous.w`, `particle.vert` и `voxel.frag`
  через бит 26 `fragConvexMask`. Читают `lighting.comp` и `sun_rays.comp`
  через `openSkyOf` из `gbuffer.glsl`.
- **Если разошлись:** неверный свет без ошибок валидации; число выходов,
  несовпадающее с `color_count`, ловит валидация при создании конвейера.
- Ореол хранится в восьми битах: значения вне [0, 1] обрезаются.

## Проход освещения

| Набор | C++ | GLSL |
|---|---|---|
| 0 | кадровый uniform | `UniformBufferObject` |
| 1 | `lighting_pass::set_`: 0–3 цели G-buffer, 4 глубина, 5 освещённый кадр `lighting_inputs::lit` (`eGeneral`, запись), 6 тень солнца и доля огней `lighting_inputs::rays` (`eGeneral`, выборка), 7 свет огней `lighting_inputs::surface` (`eGeneral`, выборка) | `gAlbedo`, `gNormal`, `gShading`, `gMotion`, `gDepth`, `scene`, `rayLight`, `surfaceLight` |
| 2 | `occupancy_clipmap::get_descriptor_set` кадра (`lighting_sets::occupancy`) | `occupancy.glsl` с `OCCUPANCY_SET 2`; `occupancySolid` |
| 3 | `light_map::get_set` | `skyTable`, `skyAtlas` (`light_field.glsl` с `LIGHT_FIELD_SET 3`) |
| push | `lighting_push` (112 байт). `sky` — цвет горизонта или однотонного фона в сцене, `extent.xy` — размер кадра. В `extent.z` бит 0 включает лучи солнца (`trace_rays_` ↔ `LIGHT_SUN_RAYS`), бит 1 — направленное небо (`directional_sky` ↔ `DIRECTIONAL_SKY`). В `extent.w` бит 0 отмечает накопление доли видимости огней вместе с солнцем (`surface_denoised` ↔ `SURFACE_DENOISED`), бит 1 — расчёт огней в этом кадре (`surface_shown` ↔ `SURFACE_SHOWN`) | `LightingPush` |

После `extent` идут пять `vec4`. В `sun.xyz` (32) и `moon.xyz` (48) — мировые направления
к светилам, в `sun.w` — яркость звёзд. В `zenith` (64), `glow` (80) и `band` (96) —
цвета сцены в RGB. В `glow.w` и `moon.w` — веса ореолов солнца и луны у горизонта.
Альфа фона равна нулю. Раскладку проверяет `tests/gfx/sky.test.cpp`.

Раскладки наборов 0, 2 и 3 видимы стадии compute.

## Временное сглаживание

| Набор | C++ | GLSL |
|---|---|---|
| 0 | кадровый uniform (`inverse_projection`, `inverse_view`, `previous_view_projection` — для движения неба, с направлением при w = 0) | `UniformBufferObject` |
| 1 | `temporal_aa::bind_inputs`, по набору на слот истории: 0 освещённый кадр, 1 глубина, 2 motion, 3 прошлая история (выборка); 4 изображение сцены, 5 своя история (`eGeneral`, запись) | `lit`, `depthMap`, `motionMap`, `history`, `resolved`, `historyOut` |
| push | `taa_push` (48 байт): `extent.xy` — размер окна, `extent.z` ≠ 0 — кадр копируется без истории (TAA выключен или история пуста); `params.x` — вес истории; `source.xy` — размер рендера (`render_extent_`), `source.z` ≠ 0 — кадр увеличивается до окна | `TaaPush` |

- Истории — `temporal_aa::history_format` (`R16G16B16A16Sfloat`), как у сцены:
  `rgbOf`/`ycocgOf` и альфа (ширина ореола для bloom) проходят без потерь. Слоты
  чередует `temporal_aa::advance`; набор слота пишет свою историю и читает другую.
- `renderer::taa_fresh_` поднимается после изменения размера, прямого прохода и
  отладочного вида; первый кадр после него только копирует.
- `halton_jitter` и `halton_phase_count` держат тесты `[taa]`.
- **Если разошлись:** мусор или чёрные пятна в первых кадрах, шлейфы, дрожание
  неподвижной сцены на полпикселя.

## Лучи по занятости

Проходы `sun_rays.comp` и `ray_denoise.comp` (`voxel_rays`,
`render/voxel_rays.cppm/.cpp`) делят одну раскладку конвейера; общее объявление —
`shaders/include/ray_frame.glsl`. Набор 3 — модели для лучей (`voxel_rays_sets::models`),
его объявляет только `sun_rays.comp`.

| Набор | C++ | GLSL |
|---|---|---|
| 0 | кадровый uniform | `UniformBufferObject` |
| 1 | `voxel_rays::write_sets_`, по набору на слот истории (`sampled_bindings` 9, `storage_bindings` 4): 0 глубина, 1 нормаль, 2 motion (`eShaderReadOnlyOptimal`); 3 сырая тень, 4 прошлая история, 5 прошлая глубина истории, 6 своя история, 7 своя глубина истории, 8 свет огней `surface_light_target_` (выборка, `eGeneral`); 9 сырая тень, 10 своя история, 11 своя глубина истории, 12 итог rg8: солнце и доля огней (запись, `eGeneral`); 13 список плиток пространственного фильтра (`tiles_binding`). Канал `g` света огней (`R16G16Sfloat`) — доля видимости вместе с номером грани (`POINT_FACE_FIRST`, `POINT_FACE_LEVELS`, `pointFaceOf` в `ray_surface.glsl`), −1 у пикселя без луча; канал `r` — яркость огней без теней | `depthMap` … `surfaceTraced`, `sunTracedOut` … `denoisedOut` |
| 2 | `occupancy_clipmap::get_descriptor_set` кадра | `occupancy.glsl` с `OCCUPANCY_SET 2` |
| 3 | `model_ray_set::get_set` кадра | `model_rays.glsl` с `MODEL_RAYS_SET 3` (только `sun_rays.comp`) |
| push | `voxel_rays_push` (48 байт): `extent.xy` — размер кадра, `.z` — номер кадра лучей, `.w` — `ray_flags` (1 солнце, 2 огни, 4 без шумоподавления, 8 история пуста, 16 пространственный фильтр, 32 `sun_idle` — ключевой свет тёмный, луч солнца не пускается, история солнца держится, 64 `sun_fresh` — свет повернулся, история солнца заменяется лучом этого кадра); `light.xyz` — направление на ключевой свет, `.w` — дальность луча солнца в вокселях; `history_frames` — предел длины истории в кадрах | `RayPush` |

| Цель | Формат | Каналы |
|---|---|---|
| сырая тень | `R16G16Sfloat`, полный кадр | r — видимость солнца: 1, 0 — закрыл мир, −1 (`RAY_SUN_SHUT_BY_MODEL`) — закрыла модель; g = −2 (`RAY_SUN_SKIPPED`) — пиксель квадрата 2×2 без луча в этом кадре, тень восстанавливает накопление по трассированным соседям |
| история ×2 | `R16G16B16A16Sfloat` | r — тень, g — видимость огней, b — 1, если рядом солнце закрыла модель, a — длина истории в кадрах |
| глубина истории ×2 | `R16Sfloat` | глубина вида пикселя со знаком (`markedDepth`): минус — поверхность модели (`RAY_OFF_GRID`), 0 — небо. История и фильтр не смешивают модель с миром (`sameKind`), иначе стопа персонажа оставляет на земле затухающий след |
| итог | `R8G8Unorm` | r — тень, g — видимость огней; читает `lighting.comp` (`rayLight`) |

- **Менять вместе:** номера привязок и форматы целей — `voxel_rays.cppm/.cpp` ↔
  `ray_frame.glsl`; `voxel_rays_push` и `ray_flags` ↔ `RayPush` и `RAYS_*`; сетка квадратов `ray_quads_of` и
  `ray_quad_turn` ↔ `rayQuadTurn` (`ray_surface.glsl`), общая для солнца и огней.
- **Сторож:** `static_assert` на смещения `voxel_rays_push` (16, 32, размер 48);
  тесты `[rays]` — упаковка push, обход квадратов, эталон старта луча.
  Шейдеры не сверяет ничто, кроме вида `sun shadow`.
- `sun_rays.comp` запускается сеткой квадратов (`ray_quads_of`: половина ширины и
  высоты). Поток квадрата трассирует пиксель `ray_quad_turn` ↔ `rayQuadTurn` (номер
  кадра по модулю 4) и пишет остальным `RAY_SUN_SKIPPED` в g, если они смотрят на свет
  внутри зоны; отвёрнутые и внешние пиксели получают ответ без луча. При `RAYS_FRESH`,
  `RAYS_SUN_FRESH` и `RAYS_RAW` лучи пускают все четыре пикселя.
  `ray_denoise.comp` держит в общей памяти только трассированные пиксели: по одному на
  квадрат, 6×6 квадратов вокруг группы 8×8 (рамка 2 пикселя, `sunQuad`). Пропущенный
  пиксель заполняется по ближайшим трассированным этого кадра (`sunFilled`: два по
  строке или столбцу либо четыре по диагонали): если все трассированы и совпали — их
  значение, иначе среднее соседей той же грани (нормаль ≥ 0,9, тот же знак `markedDepth`, вес плоскости); без
  годных соседей пиксель держит тень истории (`RAY_SUN_KEPT`). При `RAYS_SUN_IDLE` проход
  солнца не запускается, накопление держит тень и длину истории, а
  `lighting.comp` по-прежнему берёт тень из истории.
  `RAYS_SUN_FRESH` ставит `renderer`, когда `key_light_jumped` (направление последней
  трассировки хранит `sun_traced_toward_`): тень берётся из луча, длина истории — не
  больше 4 кадров.
  Тень, разошедшаяся с историей больше чем на 0,98, укорачивает её до 4 кадров. Если с
  историей пикселя разошлись не меньше двух третей трассированных лучей окна 3×3 квадрата, то есть до 5×5 пикселей (не меньше
  трёх, `sunAround`), тень заменяется средним окна.
- Слоты истории чередует `voxel_rays::advance`; `renderer::rays_fresh_`
  поднимается после изменения размера, прямого прохода и кадра без лучей.
- **Если разошлись:** тень сдвинута или в полосах по пикселям,
  шлейфы тени за движущейся камерой.

Общие функции поверхности и плоскости (`raySurfaceAt`, `markedDepth`, `planeOf`,
`planeWeight`) лежат в `ray_surface.glsl` и ожидают в шейдере `depthMap`, `normalMap` и
`push.extent`; их подключают `ray_frame.glsl`, `surface_mark.comp` и `surface_resolve.comp`.

## Наборы и вершинный вход

| Конвейер | Набор | C++ | GLSL |
|---|---|---|---|
| мировой | 0 | `uniform_buffer_object` | `UniformBufferObject` |
| | 1 | `combined_buffer::update_descriptor_set_`: 0 модели, 1 нормали (столбец 3 — вспышка и адрес углов), 2 квады, 3 матрицы прошлого кадра | `ModelMatrices`, `NormalMatrices`, `Quads`, `PreviousModels` |
| | 2 | `palette_buffer` | `PaletteBuffer` |
| | 3 | `occupancy_clipmap::get_descriptor_set` | `OccupancyParams`, `occupancyBricks[3]`, `ModelOccupancy`, `occupancySway` |
| | push | `world_push_constant_data` (48 байт, вершинный шаг): ветер, сетка, ветер прошлого кадра | `WorldPush` |
| мировой | location 2 | `quad::get_attribute_descriptions`: `eR32Uint`, по инстансу | `in uint inInstanceIndex` |
| вид занятости | 0 | `occupancy_clipmap::get_descriptor_set` | `OccupancyParams`, `occupancyBricks[3]`, `occupancySway` |
| | push | `occupancy_view_push` (112 байт, фрагментный шаг) | `OccupancyViewPush` |
| травы | 0, 2, 3 | те же наборы, что у мирового, но привязаны с раскладкой травы | `grass.vert` + общий `voxel.frag` |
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
Тот же вектор кадр кладёт в `uniform_buffer_object::wind` ↔ `ubo.wind`: лучи тени
(`voxelRayFrom`) возвращают по нему качающуюся листву в положение покоя.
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
  `motion` (`debug_view == 10`) показывает поле: красный и зелёный — движение по
  +x и +y, синий — по отрицательным.
