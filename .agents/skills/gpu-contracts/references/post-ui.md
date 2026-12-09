## Тоновая кривая и композит

- **GLSL:** `displayFromScene` и `sceneFromDisplay` в
  `shaders/include/tonemap.glsl`; включают его `composite.frag` (прямая),
  `lighting.comp` (обратная в `shown` для режимов `debug_view`) и `debug.frag`
  (обратная для цвета примитива).
- **C++:** `display_from_scene` и `scene_from_display` в
  `render/render_settings.cppm`; обратной рендерер переводит цвет неба
  (`render_world_pass`, push-константа `lighting_push::sky`) и цвет тумана (`update_uniform_buffer`).
- **Параметры** — `(exposure, max(white_point, 0.01))`, одна функция
  `renderer::tonemap_push_`: в `tonemap_params` кадрового uniform, в
  push-константу отладочных конвейеров (`DebugPush`, 16 байт, фрагментный шаг) и,
  отдельно, в `post_process::draw_composite`.
- **`post_push_constants`** (`render/post_process.cppm`, 16 байт) ↔ `PostPush` в
  `bloom_down.frag`, `bloom_up.frag`, `composite.frag`. У bloom `xy` — размер
  текселя источника, `z` — «источник несёт долю свечения в альфе» (первый шаг);
  у композита `xy` — параметры кривой, `z` — сила bloom, ноль выключает выборку.
  Шаг вниз — 13 выборок с перекрытием (`bloom_down.frag`, смещения в текселях
  источника), на первом шаге группы 2×2 взвешены 1/(1 + яркость), чтобы одиночный
  яркий пиксель не раздувал ореол; шаг вверх — палатка 3×3 (`bloom_up.frag`).
- **Дизеринг.** `composite.frag` переводит цвет в sRGB, добавляет треугольный шум
  ±1/255 от хеша пикселя и возвращает в линейный цвет: swapchain в 8 битах `Srgb`,
  и без шума плавный тёмный градиент распадается на полосы.
- **Альфа образа сцены** — доля свечения: пишет `lighting.comp` (`glowShare`),
  читает первый шаг `bloom_down.frag` как `rgb * a`. Конвейер, пишущий в сцену
  что-то кроме вокселей, обязан либо не писать альфу, либо писать ноль.
- **Наборы:** у bloom `set = 0` — источник; у композита `set = 0` — сцена,
  `set = 1` — уровень bloom либо та же сцена, когда bloom выключен.
- **Сторож:** `a display colour survives the trip into the scene and back` в
  `tests/gfx/tonemap.test.cpp` — только пара на CPU. Совпадение GLSL с C++ не
  сверяет ничто.
- **Если разошлись:** небо и туман не того цвета, что задан; отладочные линии
  и тепловые карты тусклее или ярче; свечение от того, что не светится.


## Витрина интерфейса

- **C++:** `showcase_piece_data` и `showcase_push_constants`
  (`render/showcase_renderer.cppm`); записи пишет `showcase_renderer::submit`,
  наборы — `bind_frame_`. Цель витрины размером с экран существует, пока есть части
  и ещё `showcase_kept_frames` = 300 кадров после; иначе она 1×1. `renderer::settle_showcase_`
  меняет размер перед записью и перенаправляет лист спрайтов на новый вид.
- **GLSL:** `Piece`, `ShowcasePush` и буферы набора 0 в `showcase.vert`: 0 квады,
  1 записи частей, 2 палитра (`vec4`, линейный цвет), 3 материалы (`x` — свечение).
- **Менять вместе:** раскладку `Piece` (`placement` 0, `facing` 64, `cell` 128,
  144 байта); смысл `cell` — `xy` низ, `zw` верх прямоугольника в пикселях цели,
  его читает `showcase.frag` через `gl_FragCoord`.
- **Четвёртая копия разбора квада.** `showcase.vert` повторяет `unpackMax`,
  `FACE_VERTS`, оси касательных и маски `voxel.vert`. Меняешь упаковку квада —
  правь и его: тесты `[mesh]` этот шейдер не видят.
- **Сторож:** `static_assert` на размеры обеих структур; смещения и шейдер не
  сторожит ничто.
- **Если разошлись:** модели в ячейках рассыпаны или не того цвета, мир при этом цел.
