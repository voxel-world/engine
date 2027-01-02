# Меш, упаковка и палитра

## Квад: упаковка

- **C++:** `quad` (`resource/meshing.cppm`) — два слова, 8 байт
  (`static_assert(sizeof(quad) == 8)`); `quad::pack` и `quad::sway_flag`
  (`resource/mesh.cpp`).
- **GLSL:** `struct Quad` и разбор `data0`/`data1` в `main` — `voxel.vert`,
  и `grass.vert`; `SWAY_FLAG` в `voxel.vert`.
- **Копия в тестах:** `unpack_min`, `unpack_max`, `unpack_normal`,
  `unpack_slot`, `unpack_sways` в
  `tests/gfx/mesher.test.cpp` — собственный повтор разбора `voxel.vert`
  литеральными сдвигами и масками, а не обращение к `quad`.
- **Менять вместе:** сдвиг и маску каждого поля во всех местах. Воксель — 8 бит
  (`0xFF` в шейдерах), тип вокселя живёт в байте, `voxel_type_capacity`
  (`engine/core/src/voxels/voxels.cppm`); бит 22 — флаг качания, биты `25:23` зарезервированы и нулевые, `31:26` — код состояния.
  Координата — 7 бит (0…127), протяжённость хранится минус один (1…128); дальше
  `& 0x7F` молча заворачивает. Шаг записи в буфере `Quads` — `sizeof(quad)`, в
  std430 это 8 байт: третье поле в `struct Quad` сдвинет все квады.
- **Решётка ветра.** `quad::sway_lattice` (`meshing.cppm`) и `SWAY_LATTICE` в
  `shaders/include/leaf_sway.glsl` — одно число, 8. Мешер не сливает листву
  через плоскости решётки, шейдер смешивает ветер между её узлами. Разойдутся —
  в кронах щели, в которые видно небо; сторож только у стороны C++ (`a block of
  one leaf tone merges up to the wind lattice and no further`).
- **Байты `31:24`.** У `data0` — номер материала (см. «Палитра»). У `data1`
  биты `25:23` свободны и нулевые, `31:26` — код состояния (`quad::state_shift`,
  шесть бит, `gfx::shown_code`); `voxel.vert` берёт его как `data1 >> 26` и кладёт
  в `fragConvexMask` со сдвига `STATE_SHIFT` = 12, `voxel.frag` кладёт его в канал b
  нормали G-buffer, `lighting.comp` показывает в виде `state` (`debug_view == 7`). Сторож стороны C++ — `a quad carries the
  shown code of its voxel's state and zero without one`; чтение в шейдере —
  только вид `state` глазами. Номер материала идёт туда же со сдвига
  `MATERIAL_SHIFT` = 18 (восемь бит) из `voxel.vert` и `grass.vert`; `voxel.frag` кладёт его
  в канал a shading G-buffer, `lighting.comp` показывает в виде `material` (`debug_view == 8`); сдвиг записан трижды и ничем не
  сторожится. Весов качания по углам
  больше нет: листва движется вся одинаково, а мешер оставляет грани на её стыке
  с остальным (`docs/architecture/rendering.md`). Затенения, выпуклости и света в кваде нет: их считает фрагмент (см. «Занятость»
  и «Кеш освещённости»).
- В ближнем меше чанка (`terrain`, шаг 1) сохраняются обе грани на границе
  симулируемого и неподвижного материалов. `build_rows_of` строит дополнительную
  маску `simulated` при наличии таких вокселей. На швах `extract_face` заполняет
  `simulated_faces`. Это отдельный признак, он не меняет флаг качания листвы.
  При передаче зёрен в инстансы `voxel.vert` скрывает симулируемые квады старого
  меша по `normalMatrix[3].y` и `materials[id].look.y`.
- **Сторож:** тесты `[mesh]` через `unpack_*` — только C++-сторона.
  `greedy meshing output is stable` и `full-size greedy meshing output is
  stable` падают на любой смене упаковки и слияния: число квадов и дайджест
  обновляй только после проверки картинки. Флаг и нули в свободных битах стережёт
  `every leaf quad sways, stays inside one lattice cell and carries nothing above
  the flag`, грани на стыке — `a
  leaf and the wood it touches both keep the face between them`, шов — `a leaf on
  the chunk seam keeps its face against wood and drops it against leaves`. Разбор в шейдерах не проверяет ничто.
- **Если разошлись:** квады не на месте или растянуты, чужой цвет, лист качается
  не тем углом.


## Оси касательных

- **C++:** `quad::tangent_u_axis`/`tangent_v_axis` (`resource/meshing.cppm`)
  для `quad::pack` и те же оси векторами `ao_tangent_u`/`ao_tangent_v` в
  `mesh.cpp`, по которым мешер считает углы.
- **GLSL:** `TANGENT_U_AXIS`/`TANGENT_V_AXIS` и `unpackMax` в `voxel.vert`.
- **Копия в тестах:** `voxel_vert_tangent_u_axis`/`voxel_vert_tangent_v_axis` в
  `mesher.test.cpp` — копия таблиц шейдера для `unpack_max`: упаковку мешера
  сверяет с контрактом `voxel.vert`, независимо от таблиц `quad`.
- **Сторож:** тесты `[mesh]` сверяют с `quad::pack` только копию в тесте.
- **Если разошлись:** протяжённости меняются местами, прямоугольник повёрнут на
  четверть оборота — дыры и нахлёсты на неквадратных гранях.


## Обход

Масок по углам в кваде нет, поэтому порядок углов мешера шейдеру больше не
нужен: остался только порядок обхода.

- **GLSL:** `FACE_VERTS` в `voxel.vert` и `grass.vert` — какой
  конец коробки берёт каждая вершина обхода.
- **Индексы:** `combined_buffer_pool::ensure_index_pattern_` пишет
  `0,1,2,2,3,0` на квад, `combined_buffer::write_draw_command_` ставит
  `vertex_offset` = смещение квада × 4, шейдеры берут квад как
  `gl_VertexIndex / 4u`, угол — как `% 4u`.
- **Лицевая сторона:** обход в `FACE_VERTS` вместе с `frontFace =
  eCounterClockwise` и `cullMode` (`eBack` в `renderer::create_graphics_pipeline`,
  `eFront` в `renderer::create_shadow_pipeline`) решает, что отсекается.
- **Сторож:** нет. Отражённый обход — грань отсекается и пропадает.
  Отражённый обход — грань отсекается и пропадает.


## Номер грани: +X, −X, +Y, −Y, +Z, −Z

Номера 0…5 — значения `vw::spatial::cube::face`
(`engine/core/src/spatial/cube.cppm`), и значат они одно и то же везде:
`cube::normal_offset(face)` и таблицы `cube::per_face` мешера; порядок квадов и
`mesh::face_counts`; команда на грань `instance * 6 + face` в
`write_draw_command_`; `NORMALS` в `voxel.vert`; ось грани `normal_id >> 1` в
`unpackMax`; `faces_away` в `cull.comp` (0 → `eye.x <= bmin.x * eye.w`, …);
`face_normal` в `mesher.test.cpp`.

- **Сторож:** `static_assert` числовых значений всех шести граней в
  `tests/core/cube.test.cpp`. Соответствие таблицам GLSL проверяется вручную.
- **Если разошлись:** отсев по направлению выкидывает грани, смотрящие в камеру,
  — стороны мира пропадают под одними углами и возвращаются под другими;
  нормаль и свет чужой грани.


## Палитра

- **C++:** `palette_buffer` (`resource/palette_buffer.cpp`) — запись
  `palette_entry` на тип в порядке `color_catalog::all()`: `color` — цвет через
  `palette_gamma`, `w` не читается. Рядом — запись `material_entry` на строку
  `material_catalog::all()`: `look.x` — `glow / glow_max`, остальное свободно.
- **GLSL:** `PaletteBuffer` (`set = 2`, привязка 0) из `PaletteEntry`
  (`vec4 color`) в `voxel.vert` и `grass.vert` по индексу
  `(data1 >> 14) & 0xFF`, то есть по вокселю; `MaterialBuffer` (привязка 1) из
  `MaterialEntry` (`vec4 look`) по индексу `data0 >> 24`. `look.x` уходит в
  `fragGlow` (location 2, component 3); `voxel.frag` кладёт его в канал b
  shading G-buffer (восемь бит), `lighting.comp` считает из него ширину ореола, а сама грань светится цветом `glowFace` с силой `glow_params.x`: тёмные цвета подняты до `GLOW_DIMMEST`.
- **Номер материала в кваде** пишет `quad::pack` сдвигом `quad::material_shift`
  (24); биты `31:26` второго слова (`quad::state_shift`) несут код состояния (см.
  «Квад: упаковка»). Номер в кваде мешер берёт из слоя материала модели,
  таблицу на GPU `palette_buffer` пишет из `voxel_catalog::materials` — строки
  обоих нумерует один каталог `default_material_catalog`.
- **Менять вместе:** номер в `all()` обязан совпадать со слотом (сторож —
  `slots are dense and within the quad's ten bits`); раскладку обеих записей —
  по 16 байт (сторож — `static_assert` в `palette_buffer.cpp`); привязки набора
  в `renderer::create_palette_descriptor_set_layout`. Номер материала в кваде
  стережёт `a quad carries the material of its voxel and an empty state code`,
  чтение в шейдере — ничто.
- **Если разошлись:** чужие цвета, светится не то.

Тип вокселя — один `uint8` (`voxel::value`), не пара category/index. Цвет/тип, материал и состояние — отдельные каналы хранения; в GPU-квад попадает только показанный шестибитный код состояния. Разметка: `data0` x[6:0], y[13:7], z[20:14], face[23:21], material[31:24]; `data1` span_u_minus_one[6:0], span_v_minus_one[13:7], voxel[21:14], sway[22], reserved[25:23], shown_state[31:26].
