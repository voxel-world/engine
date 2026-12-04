## Кадровый uniform

- **C++:** `uniform_buffer_object`, `directional_light_data`, `fog_data`,
  `corner_shading_data`, `cluster_data` —
  `engine/gfx/src/render/render_uniforms.cppm`; заполняет
  `renderer::update_uniform_buffer` (`render/renderer.cpp`).
- **GLSL:** `UniformBufferObject` с вложенными `CornerShadingData` и
  `ClusterData` в `shaders/voxel.frag` — полная копия. `voxel.vert` и
  `debug.vert` объявляют только `view` и `proj`.
- **Менять вместе:** порядок, тип и выравнивание каждого поля, включая поля
  вложенных `corner_shading` и `clusters`; смысл каждой компоненты
  `vec4`-параметров (`sky_params`, `lamp_params`, `glow_params`,
  `tonemap_params`, `blob_dims`) — он виден только там, где пишут, и там, где
  читают.
- **Сторож:** `static_assert(offsetof(...))` на `directional_light` (144) и
  каждое поле от `corner_shading` (224) до `shading_skips` (544), включая
  `cave_ambient` (240) и `clusters` (384), `sizeof == 560` под структурой и размеры
  вложенных `directional_light_data` (48), `corner_shading_data` и `cluster_data`. Шейдер они не видят: сдвинул поле в C++ — сборка встала, это и
  есть момент сдвинуть его в `voxel.frag`. Сдвиг только в шейдере не ловит ничто.
- **Если разошлись:** неверные пиксели без единой ошибки; а если на чужое место
  попала граница цикла (`point_lights_count`, `clusters.cap`, `blob_dims`) —
  зависшее устройство.

Правила:

- Новое поле — только в конец, после `shading_skips`: префикс не сдвигается, и
  урезанные копии остаются верны. Добавь `static_assert` на его смещение и
  поправь `sizeof`.
- `vec3`, `vec4`, матрица, вложенная структура — `alignas(16)`; скаляр —
  `alignas(4)`. Скаляр сразу за `vec3` ложится в последние четыре байта его
  слота (так стоят `color` и `intensity`). Логическое поле — `uint32`, не
  `bool` (`fog.enabled`).
- Вершинным шейдерам нужны только `view`/`proj`. Понадобилось поле в вершинной
  стадии — скопируй префикс из `voxel.frag` целиком до этого поля.
- Новый режим отладки: значение в конец `enum class debug_view` и имя в
  `debug_view_names` (`render/render_settings.cppm`), ветка
  `ubo.debug_view == N` в `voxel.frag` с тем же числом.
- `shading_skips.x` — битовая маска выключенных частей шейдинга: биты пишет
  `shading_parts::skips()` (`render_settings.cppm`), читают константы `SKIPS_*`
  в `voxel.frag`. Номера бит записаны дважды и ничем не сверяются; разойдутся —
  ключ `--skip` выключит не ту часть, и разбор цены кадра соврёт молча.
- Вид `overdraw` (`debug_view == 13`) живёт в трёх местах: ранний выход с
  единицей в `voxel.frag`, конвейер с аддитивным смешением
  `overdraw_pipeline_` в `renderer::create_graphics_pipeline` и тепловая шкала в
  `composite.frag`, которую включает `params.w` постпрохода — в него
  `post_process::draw_composite` кладёт `overdraw_view_full_scale`, а в обычном
  виде ноль (`docs/architecture/rendering.md`).


## Наборы и вершинный вход

| Конвейер | Набор | C++ | GLSL |
|---|---|---|---|
| мировой | 0 | `uniform_buffer_object` | `UniformBufferObject` |
| | 1 | `combined_buffer::update_descriptor_set_`: 0 модели, 1 нормали (столбец 3 — вспышка и адрес углов), 2 квады | `ModelMatrices`, `NormalMatrices`, `Quads` |
| | 2 | `vacant_descriptor_sets_` — пустой набор, держит номера следующих | не объявлен |
| | 3 | набор источников и пятен | см. выше |
| | 4 | `palette_buffer` | `PaletteBuffer` |
| | 5 | `occupancy_clipmap::get_descriptor_set` | `OccupancyParams`, `occupancyBricks[3]`, `ModelOccupancy` |
| | 6 | `light_cache::get_sampled_set` | `lightCascades[3]`, `lightTints[3]` |
| | push | `world_push_constant_data` (32 байта, вершинный шаг): ветер, затем сетка | `WorldPush` |
| мировой | location 2 | `quad::get_attribute_descriptions`: `eR32Uint`, по инстансу | `in uint inInstanceIndex` |
| вид занятости | 0 | `occupancy_clipmap::get_descriptor_set` | `OccupancyParams`, `occupancyBricks[3]` |
| | push | `occupancy_view_push` (112 байт, фрагментный шаг) | `OccupancyViewPush` |
| травы | 0, 2, 3, 4, 5, 6 | те же наборы, что у мирового, но привязаны с раскладкой травы | `grass.vert` + общий `voxel.frag` |
| | 1 | `grass_renderer::ensure_frame_buffers_`: 0 инстансы, 1 квады | `Instances`, `Quads` |
| | push | `grass_push_constants` (48 байт, вершинный шаг) | `GrassPush` |

Номера наборов в `bindDescriptorSets` у `render_world`, травы и частиц обязаны совпадать с `set = N` в шейдерах. Здесь расхождение ловят слои
валидации.

Трава: `grass_instance` (`place`, `light` — по `vec4`, 32 байта, `static_assert` в
`grass_renderer.cppm`) повторяет `GrassInstance` в `grass.vert`, а
`grass_push_constants` (`wind`, `eye`, `shape`) — `GrassPush`. Выходы `grass.vert`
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
