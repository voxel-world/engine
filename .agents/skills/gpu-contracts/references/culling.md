## Отсев индиректа (`cull.comp`)

- **C++:** `cull_frustum_ubo` и `cull_pipeline::update_frustums`; push constant
  и `dispatch((instance_count + 63) / 64, 1, 1)` в `cull_pipeline::dispatch`
  (`render/cull_pipeline.cpp`); `draw_command` (`resource/combined_buffer.cppm`);
  `write_bounds_`, `update_compute_descriptor_set_`, `write_visibility`
  (`combined_buffer.cpp`); чтение результата в `renderer::render_world`.
- **GLSL:** `CullFrustumData` и `OccluderDepths` (набор 0) в `include/cull_view.glsl`,
  общем для `cull.comp` и `grass_cull.comp`; `DrawCommand`, `AABB`, буферы набора 1,
  блок `PC` с `instance_count`, `local_size_x = 64` в `cull.comp`.
- **Менять вместе:**
  - `AABB.min_point.w` — флаг «оси модели совпадают с мировыми»
    (`is_axis_aligned` в `combined_buffer.cpp`). `faces_away` применяется только
    при нём. `max_point.w` не читается.
  - `eye` — однородная точка, её пишет `camera::culling_eye`: `w = 1` — положение
    глаза (перспектива), `w = 0` — направление на камеру (ортогональная
    проекция). `faces_away` умножает грань коробки на `eye.w`; убрать умножение
    — и ортогональный вид потеряет грани по одну сторону от начала координат.
  - Проход один — камера. Выход делится на области: `cull_ring_count` колец
    расстояния и за ними область `hidden_region` для заслонённого;
    всего `combined_buffer::cull_region_count`. Команда пишется в
    `region * instance_count * 6 + slot`, счёт — в `counts[region]`.
    `render_world` читает кольцо `r` со смещения
    `r * max_draws * sizeof(draw_command)` и счёт с `r * sizeof(uint32)`. Размер буфера
    команд и буфера счётчиков, обнуление счётчиков в `cull_pipeline::dispatch`
    и копия в `frame_probe::copy_cull_counts` считают по `cull_region_count` и
    `cull_ring_count` — поменял число колец, проверь все четыре.
  - Кольца: `ring_count` и `rings_per_doubling` приходят в шейдер полями
    uniform, а не константами GLSL, так что источник один —
    `combined_buffer::cull_ring_count` и `cull_pipeline::rings_per_doubling`.
    `rings.xyz` — положение камеры, `rings.w` — ширина первого кольца в мировых
    единицах (сторона чанка). `drawn_rings` (смещение 404) — сколько колец
    рисует `render_world` в этом кадре: `ring_of` зажимает кольцо им, а
    `ring_count` остаётся двенадцатью, потому что за ним стоит область
    заслонённого. Цикл `render_world` и поле обязаны получать одно число
    (`renderer::drawn_rings_`); формулу `ring_of` повторяет
    `cull_pipeline::rings_reaching`. В ортогональной проекции `ring_of` берёт глубину
    вдоль `eye.xyz`, поэтому `rings.xyz` обязано быть положением камеры и там.
  - Привязки набора 1: 0 входные команды, 1 AABB, 2 выход, 3 счётчики,
    4 видимость.
  - `DrawCommand` и `draw_command` повторяют `vk::DrawIndexedIndirectCommand`.
- **Сторож:** `static_assert` на смещения и размер у обеих структур:
  `cull_frustum_ubo` (`planes` 0, `eye` 96, `ring_count` 112,
  `rings_per_doubling` 116, `rings` 128, `sizeof == 416`) в
  `cull_pipeline.cppm` и `draw_command`
  (0, 4, 8, 12, 16, `sizeof == 20` и равенство
  `sizeof(vk::DrawIndexedIndirectCommand)`) в `combined_buffer.cppm`. Сдвинул
  поле в C++ — сборка встала, это и есть момент сдвинуть его в `cull_view.glsl`.
  Сдвиг только в шейдере не ловит ничто. Слои валидации в Debug ловят привязки и
  размеры; смысл полей — ничто.
- **Если разошлись:** модели пропадают или мигают при повороте камеры. Кольцо за
  пределом `cull_ring_count` пишет в область заслонённого или за конец буфера. `drawn_rings` больше числа рисуемых колец —
  дальние модели пропадают; меньше — рисуется лишнее пустое кольцо. Сам порядок колец на картинку не влияет —
  ошибка в `ring_of` видна только счётчиком фрагментов (`--pipeline-stats`) и
  видом `overdraw`.
- **Индексный буфер** в `render_world` привязывается при первой непустой паре
  «кольцо, буфер», а не до цикла: пока мешей нет, буфера индексов не существует,
  и слой валидации ругается на `VK_NULL_HANDLE`.


## Заслоны (`occluders.comp`, `occluder_levels.comp`, `cull.comp`)

- **C++:** `occluder_params`, `occluder_pyramid`, `pyramid_over`,
  `occluder_pass::dispatch` (`render/occluder_pass.*`); хвост `cull_frustum_ubo`
  от `view_eye` и `cull_pipeline::update_frustums`; `cull_hidden_region` в
  `combined_buffer`.
- **GLSL:** `OccluderParams` в `occluders.comp`; `LevelPush` в
  `occluder_levels.comp`; хвост `CullFrustumData`, `OccluderDepths` (набор 0,
  привязка 1) и `behind_occluders` в `include/cull_view.glsl`; `mark.frag` берёт кадровый uniform из
  `frame_uniform.glsl`.
- **Менять вместе:**
  - раскладку буфера глубин: сначала `stretches` плоскостей по
    `(rays_wide + 1) × (rays_high + 1)` лучей, за ними уровни пирамиды подряд.
    Смещения уровней шейдеру отдаёт C++ (`occluder_levels[]` в uniform отсева и
    push константы прохода уровней), в GLSL их никто не считает;
  - смысл лучей: `right` и `up` в `occluder_params` умножены на тангенсы
    полуугла, а в `cull_frustum_ubo` — поделены. Луч `(u, v)` идёт в
    `forward + right·(2u − 1) + up·(1 − 2v)`, и `behind_occluders` обязан
    раскладывать угол коробки обратно тем же соглашением;
  - единицы глубины: проход пишет глубину вдоль `forward` в мировых единицах
    (`eye.w` — единиц в вокселе), `cull.comp` сравнивает с ней глубину коробки в
    тех же единицах;
  - режим в `view_eye.w` — значение `occlusion_mode` (0, 1, 2);
- **Сторож:** `static_assert` на смещения обеих структур; `pyramid_over` — тесты
  `[occlusion]`. Сами шейдеры сверяет только режим `--occlusion=check`: пурпурные
  пиксели и ненулевой `hidden_samples_shown_peak` в отчёте.
- **Если разошлись:** чанки пропадают при повороте камеры или у края экрана
  (перепутаны `u`/`v` или тангенсы), либо отсев не прячет ничего (глубины в
  разных единицах, уровень читается не с того смещения).
- **Ловушки.** `mat4` в `CullFrustumData` ронял раскладку блока — только `vec4`
  и массивы `vec4`/`ivec4`. Время прохода лучей задаёт длина цепочки зависимых
  выборок, а не число лучей: удлинять отрезок или поднимать `most_steps` — значит
  платить по микросекунде за шаг.
- **Дошагивание сплошного.** `most_steps` ограничивает путь по воздуху, а не толщину заслона:
  вошедший в сплошное луч получает до `ceil(thickness / 2)` шагов сверх `most_steps`, чтобы
  договорить `thickness_voxels`. Без этого луч из комнаты тратил шаги на её воздух и обрывался в
  потолке, ничего не пряча; порог толщины для этого опускать нельзя — он не даёт стволам,
  кронам и решёткам между редкими лучами стать заслоном.

## Отсев травы (`grass_cull.comp`)

- **C++:** `grass_cull_chunk`, `grass_renderer::prepare` (команды, `command_chunks_`,
  рамки чанков), `grass_renderer::cull` (push константа — число команд,
  `dispatch((count + 63) / 64, 1, 1)`), набор 0 — `cull_pipeline::get_view_descriptor_set`
  (`render/grass_renderer.*`); в графе кадра — `renderer::grass_draws_`: запись в проходе
  `cull`, `indirect_read` в проходах геометрии.
- **GLSL:** `GrassChunk`, `DrawCommand`, привязки набора 1: 0 рамки чанков, 1 номер чанка
  команды, 2 готовые команды CPU, 3 выходные команды; блок `GrassCull` с `command_count`.
- **Менять вместе:**
  - команда одна на пару «чанк × сетка кустика»; `firstInstance` указывает на отрезок
    экземпляров чанка в буфере `instances`, который пишет CPU, и шейдер его не трогает:
    скрытая команда получает `instance_count = 0`, остальные копируются как есть;
  - рамка чанка — основания кустиков, расширенные на полвокселя, `grass_bend` и высоту
    кустика `grass_tuft_max_height / grass_tuft_footprint` вокселя. Поднял высоту
    кустика или размах ветра в `grass.vert` — расширь рамку, иначе трава у края экрана
    и за пригорком пропадает;
  - отсев идёт только в режиме `occlusion_mode::cull`; в `check` трава рисуется вся.
- **Сторож:** `static_assert` на смещения `grass_cull_chunk` (`high` 16, `sizeof == 32`).
- **Если разошлись:** кустики целиком мигают при повороте камеры или пропадают за
  гребнем холма.
