# Архитектура движка

Воксельный движок на C++23 и Vulkan. Всё — именованные модули C++: заголовков
движка не существует, потребитель пишет `import`.

## Модули

| Модуль | Каталог | Таргет | Содержимое |
|---|---|---|---|
| `vw.core` | `engine/core/src/` | `vw_core` | типы, векторы и матрицы, цвет, math+transform, логгер, воксели, геометрия `vw::spatial`, коды клавиш, чтение текстового файла целиком (`read_text_file`) |
| `vw.asset` | `engine/asset/src/` | `vw_asset` | модели и их объёмы, анимации, форматы `.vox`/`.voxm`/`.voxa`, ссылки, раскладка каталогов и хранилище ассетов |
| `vw.net` | `engine/net/src/` | `vw_net` | адреса, сокеты TCP и UDP, сервер HTTP; системные сокеты ровно в одном `.cpp` |
| `vw.physics` | `engine/physics/src/` | `vw_physics` | физика без мира: повёрнутая коробка, интерфейс вокселей, часы шага; план — [`physics-plan.md`](physics-plan.md) |
| `vw.ecs` | `engine/ecs/src/` | `vw_ecs` | `entity`, пулы, реестр с рантайм-идентификаторами компонентов |
| `vw.world` | `engine/world/src/` | `vw_world` | компоненты, системы, сетка чанков, свет, чтение и запись сцены |
| `vw.game` | `engine/game/src/` | `vw_game` | правила игры: системы и компоненты поверх мира, см. [Игра](#игра) |
| `vw.platform` | `engine/platform/src/` | `vw_platform` | окно, ввод, события; GLFW ровно в одном `.cpp` |
| `vw.gfx` | `engine/gfx/src/` | `vw_gfx` | рендер на Vulkan-Hpp, камера, ImGui, debug |

Приложения тоже модули: `vw.sculptor` (`apps/sculptor/`) и `vw.arena`
(`apps/arena/`). `apps/test_*` — по одному `main.cpp`.

Зависимости строго односторонние: `core ← asset ← world ← gfx` и `core ← ecs ←
world`, `platform` стоит между `core` и `gfx`. `vw.net` зависит только от
`core`, и от него самого в движке не зависит никто: сеть берёт приложение.
`vw.physics` тоже зависит только от `core`: воксели мира он видит через
`physics::voxel_field`, а переходник к сетке (`ecs::grid_voxels`) живёт в
`vw.world`, как и часы шага в `physics_system`.
`vw.game` стоит над `world` и рядом с `gfx`: друг о друге они не знают, сводит их
приложение. `vw.asset`, `vw.net`, `vw.physics`, `vw.world` и `vw.game` собираются и тестируются
без Vulkan — на этом держится headless-конфигурация.

`vw.asset` не знает про ECS: данные ассета — модель, анимация, файл на диске —
существуют до и помимо сущности, которая их носит. Сцена — чтение и запись
`.vox` поверх реестра — живёт по другую сторону, в `vw.world:scene.*`.

Границу стережёт `scripts/lint_modules.py` с обеих сторон: в `engine/asset/`
нельзя назвать `vw::ecs`, а за его пределами — открыть `namespace vw::asset`.
В `engine/physics/` нельзя импортировать `vw.ecs` и `vw.world`.
Звать чужие имена это не запрещает: `vw.world:light.column` и `vw.gfx` берут их
через `using namespace`, как и заведено в движке.

Модуль не равен пространству имён: `vw.world` экспортирует `vw::ecs` (мир,
компоненты, системы), а `vw.asset` — одноимённое `vw::asset`.

## Раскладка исходников

Исходники каждой библиотеки разложены по смысловым каталогам внутри `src/`;
корень каталога держит только первичный интерфейс модуля.

| Модуль | Каталоги |
|---|---|
| `vw.core` | `types/`, `math/`, `utils/`, `spatial/`, `voxels/`, `log/`, `json/`, `input/` |
| `vw.asset` | `model/`, `anim/`, `serial/` |
| `vw.physics` | `geometry/`, `voxels/`, `clock/` |
| `vw.ecs` | плоско: четыре юнита |
| `vw.world` | `scene/`, `components/`, `systems/`, `grid/`, `light/`, `spatial/` |
| `vw.game` | по слоям бойца: `input/`, `control/`, `humanoid/`, `equipment/`, `moves/`, `combat/`, `spawn/`, `brain/`; HUD боя — `hud/` ([`ui.md`](ui.md#hud-боя)) |
| `vw.platform` | `input/`, `window/` |
| `vw.gfx` | `camera/`, `resource/`, `render/`, `debug/`, `engine/` |

## Партиции

Партиция — один `.cppm`. Взаимно зависимые сущности обязаны лежать в одной
партиции: циклы между партициями запрещены. Имя партиции повторяет каталог:
`:systems.transform`, `:render.shadow_map`, `:model.occupancy`.

Крупные партиции — агрегаторы: они только реэкспортируют части (`:systems`,
`:components`, `:model`, `:anim`, `:light`, `:grid`, `:terrain`, `:serial`,
`:scene`, `:resource`, `:render`, `:renderer`, `:debug`, `:gpu_buffers`).

- **`vw.core`**: `:types`, `:vector`, `:matrix`, `:transform`, `:math`, `:color`,
  `:voxels`, `:voxels.catalog` и `:voxels.face_direction` (механика, сам каталог
  и направления граней), `:timing`, `:log`,
  `:spatial` (aabb, plane, ray, frustum — они взаимно зависимы).
- **`vw.asset`**: `:model.*` (identity, occupancy, links, light_channel,
  light_field, volume, edit, chunk), `:anim.*` (keyframe, channel, clip, fsm),
  `:serial.*` (vox, voxa, storage).
- **`vw.world`**: `:scene.*` (writer, serial — запись и чтение сцены поверх
  реестра), `:spatial`, `:components.*` (по группам компонентов),
  `:terrain.*` (generator, column, loader, perlin), `:light.*` (column, baker),
  `:grid.*` (visibility, chunk, world_grid), `:systems.*` (hooks, extension
  плюс партиция на каждую систему); класс `world` — в первичном юните `world.cppm`.
- **`vw.platform`**: `:input`, `:event`, `:window`.
- **`vw.gfx`**: `:camera` и `:camera.*` (контроллеры), `:resource.*` (shader,
  buffer, deletion_queue, staging_buffer, palette/light/blob-буферы,
  light_grid, combined_buffer и его пул), `:meshing`, `:mesh_pool`,
  `:render.*` (vulkan_context, gpu_timer, shadow_map, cull_pipeline),
  `:renderer` с `:renderer.settings|uniforms|stats`, `:debug.*` (window,
  primitive), `:engine` с `:engine.app|stats|frame_recorder`, плюс
  неэкспортируемая `:vk` (хелперы ошибок и единственное упоминание
  `vk::detail`).
- **`vw.sculptor`**: `:state`, `:shortcuts`, `:operations`, `:services`,
  `:tools`, `:ui`, `:app`. Состояние вынесено в отдельную партицию, иначе граф
  зависимостей замыкается в цикл; `:shortcuts` — таблица горячих клавиш, одна на
  весь редактор, и читают её и обработчик ввода, и подписи на кнопках.

Интерфейс — в `.cppm`, тела нешаблонного кода — в `.cpp` (`module vw.x;`).
В интерфейсе остаются шаблоны, `constexpr` и то, что зовут пер-воксельно:
через границу модуля инлайнится только определение, лежащее в интерфейсе.

Скрывает от других модулей `export`, а не пространство имён. Деталь, которую
зовут шаблоны интерфейса, объявляется вне `export`-блока (`vw::log::detail::emit`,
`vw::ecs::detail::invoke_on_add`): внутри модуля имя видно, из экспортированного
шаблона достижимо, а импортёр назвать его не может. То, что интерфейсу не нужно
вовсе, уходит в `.cpp` в анонимное пространство имён — так живут проверки каталога
в `catalog.cpp`. Анонимное пространство имён в самом интерфейсе не годится:
экспортированный шаблон не вправе выставлять наружу сущность с внутренней
линковкой.

## Поиск компонента

См. [поиск компонента](architecture/ecs.md#поиск-компонента).

## Обход

См. [обход](architecture/ecs.md#обход).

## Компоненты как данные

См. [компоненты как данные](architecture/ecs.md#компоненты-как-данные).

## Наборы изменений

[Подробнее](architecture/world-systems.md#наборы-изменений).

### Чтение без записи

[Подробнее](architecture/world-systems.md#чтение-без-записи).

### Кто какой набор читает

[Подробнее](architecture/world-systems.md#кто-какой-набор-читает).

### Сторож порядка чтения

[Подробнее](architecture/world-systems.md#сторож-порядка-чтения).

## События тика

[Подробнее](architecture/world-systems.md#события-тика).

### Каналы игры

[Подробнее](architecture/world-systems.md#каналы-игры).

## Трансформы

[Подробнее](architecture/world-systems.md#трансформы).

### Трансформ

[Подробнее](architecture/world-systems.md#трансформ).

### Порядок пересчёта трансформов

[Подробнее](architecture/world-systems.md#порядок-пересчёта-трансформов).

### Матрица трансформа

[Подробнее](architecture/world-systems.md#матрица-трансформа).

### Привязка дорожек

[Подробнее](architecture/world-systems.md#привязка-дорожек).

## Стадии тика

[Подробнее](architecture/world-systems.md#стадии-тика).

## Ресурсы

[Подробнее](architecture/world-systems.md#ресурсы).

## Сокеты

[Подробнее](architecture/items.md#сокеты).

### Первый тир снаряжения

[Подробнее](architecture/items.md#первый-тир-снаряжения).

### Предметы

[Подробнее](architecture/items.md#предметы).

#### Атрибут вещи

[Подробнее](architecture/items.md#атрибут-вещи).

#### Пачки

[Подробнее](architecture/items.md#пачки).

#### Карманы

[Подробнее](architecture/items.md#карманы).

#### Рюкзак

[Подробнее](architecture/items.md#рюкзак).

### Вещь в мире

[Подробнее](architecture/items.md#вещь-в-мире).

#### Взаимодействие

[Подробнее](architecture/items.md#взаимодействие).

#### Подбор

[Подробнее](architecture/items.md#подбор).

#### Неустойчивая стопка

[Подробнее](architecture/items.md#неустойчивая-стопка).

#### Вещи под ногами

[Подробнее](architecture/items.md#вещи-под-ногами).

#### Свечение редкости

[Подробнее](architecture/items.md#свечение-редкости).

### Добыча

[Подробнее](architecture/items.md#добыча).

#### Правила выбора

[Подробнее](architecture/items.md#правила-выбора).

#### Снаряжение под класс

[Подробнее](architecture/items.md#снаряжение-под-класс).

#### Выпадение с убитого

[Подробнее](architecture/items.md#выпадение-с-убитого).

#### Смерть роняет всё

[Подробнее](architecture/items.md#смерть-роняет-всё).

#### Сундук

[Подробнее](architecture/items.md#сундук).

#### Выброс из сумки

[Подробнее](architecture/items.md#выброс-из-сумки).

### Витрина предмета

[Подробнее](architecture/items.md#витрина-предмета).

### Сумка и надетое

[Подробнее](architecture/items.md#сумка-и-надетое).

#### Снаряжение под класс

[Подробнее](architecture/items.md#снаряжение-под-класс-1).

#### Перестановка в сумке

[Подробнее](architecture/items.md#перестановка-в-сумке).

### Числа из вещей

[Подробнее](architecture/items.md#числа-из-вещей).

### Частицы

[Подробнее](architecture/particles.md#частицы).

#### Частицы и мебель

[Подробнее](architecture/particles.md#частицы-и-мебель).

#### Открытый куб частицы

[Подробнее](architecture/particles.md#открытый-куб-частицы).

## Игра

[Подробнее](architecture/game-combat.md#игра).

#### Контент игры

[Подробнее](architecture/game-combat.md#контент-игры).

#### Случайность

[Подробнее](architecture/game-combat.md#случайность).

#### Слои бойца

[Подробнее](architecture/game-combat.md#слои-бойца).

##### Появление и оживление

[Подробнее](architecture/game-combat.md#появление-и-оживление).

##### Наборы приёмов

[Подробнее](architecture/game-combat.md#наборы-приёмов).

##### Общее у приёмов

[Подробнее](architecture/game-combat.md#общее-у-приёмов).

##### Заказы телу

[Подробнее](architecture/game-combat.md#заказы-телу).

##### Ход и прыжок

[Подробнее](architecture/game-combat.md#ход-и-прыжок).

#### Касания

[Подробнее](architecture/game-combat.md#касания).

#### Слои

[Подробнее](architecture/game-combat.md#слои).

#### Коллайдер

[Подробнее](architecture/game-combat.md#коллайдер).

#### Урон и здоровье

[Подробнее](architecture/game-combat.md#урон-и-здоровье).

#### Блок и парирование

[Подробнее](architecture/game-combat.md#блок-и-парирование).

#### Без оружия

[Подробнее](architecture/game-combat.md#без-оружия).

#### Свой клип у каждого состояния

[Подробнее](architecture/game-combat.md#свой-клип-у-каждого-состояния).

#### Класс

[Подробнее](architecture/game-combat.md#класс).

##### Каталог классов

[Подробнее](architecture/game-combat.md#каталог-классов).

#### Ресурс и откаты

[Подробнее](architecture/game-combat.md#ресурс-и-откаты).

#### Способности бойца

[Подробнее](architecture/game-combat.md#способности-бойца).

##### Таблица способностей

[Подробнее](architecture/game-combat.md#таблица-способностей).

#### Временные эффекты

[Подробнее](architecture/game-combat.md#временные-эффекты).

##### Таблица эффектов

[Подробнее](architecture/game-combat.md#таблица-эффектов).

##### Наложение эффекта

[Подробнее](architecture/game-combat.md#наложение-эффекта).

#### Визуальные эффекты

[Подробнее](architecture/game-combat.md#визуальные-эффекты).

##### Смерть и попадание

[Подробнее](architecture/game-combat.md#смерть-и-попадание).

##### Пыль и искры

[Подробнее](architecture/game-combat.md#пыль-и-искры).

###### Сила класса

[Подробнее](architecture/game-combat.md#сила-класса).

###### Эффекты и частота кадров

[Подробнее](architecture/game-combat.md#эффекты-и-частота-кадров).

##### Стрелы

[Подробнее](architecture/game-combat.md#стрелы).

#### Триггеры и состояния

[Подробнее](architecture/game-combat.md#триггеры-и-состояния).

#### Новые способности

[Подробнее](architecture/game-combat.md#новые-способности).

##### Отскок

[Подробнее](architecture/game-combat.md#отскок).

#### Таблица приёмов

[Подробнее](architecture/game-combat.md#таблица-приёмов).

#### Мозг

[Подробнее](architecture/game-ai.md#мозг).

##### Тактики мозга

[Подробнее](architecture/game-ai.md#тактики-мозга).

##### Бесконечные стрелы

[Подробнее](architecture/game-ai.md#бесконечные-стрелы).

#### Восприятие

[Подробнее](architecture/game-ai.md#восприятие).

#### Поиск пути

[Подробнее](architecture/game-ai.md#поиск-пути).

##### Прыжок и спуск

[Подробнее](architecture/game-ai.md#прыжок-и-спуск).

##### Поиск по частям

[Подробнее](architecture/game-ai.md#поиск-по-частям).

##### Таблицы поиска

[Подробнее](architecture/game-ai.md#таблицы-поиска).

#### Поворот мозга

[Подробнее](architecture/game-ai.md#поворот-мозга).

#### Сон мозга

[Подробнее](architecture/game-ai.md#сон-мозга).

#### Следование

[Подробнее](architecture/game-ai.md#следование).

##### Своя жизнь у ведущего

[Подробнее](architecture/game-ai.md#своя-жизнь-у-ведущего).

#### Способности мозга

[Подробнее](architecture/game-ai.md#способности-мозга).

#### Уклонение мозга

[Подробнее](architecture/game-ai.md#уклонение-мозга).

#### Тяжёлый удар мозга

[Подробнее](architecture/game-ai.md#тяжёлый-удар-мозга).

#### Бой по ситуации

[Подробнее](architecture/game-ai.md#бой-по-ситуации).

##### Что видно со стороны

[Подробнее](architecture/game-ai.md#что-видно-со-стороны).

#### Толпа

[Подробнее](architecture/game-ai.md#толпа).

##### Строй

[Подробнее](architecture/game-ai.md#строй).

#### Лучник

[Подробнее](architecture/game-ai.md#лучник).

##### Место лучника

[Подробнее](architecture/game-ai.md#место-лучника).

##### Лучник целится до выстрела

[Подробнее](architecture/game-ai.md#лучник-целится-до-выстрела).

##### Упреждение

[Подробнее](architecture/game-ai.md#упреждение).

##### Очередь на выстрел

[Подробнее](architecture/game-ai.md#очередь-на-выстрел).

#### Полигон арены

[Подробнее](architecture/game-ai.md#полигон-арены).

#### Клавиши отладки

[Подробнее](architecture/game-ai.md#клавиши-отладки).

#### Рамки отладки

[Подробнее](architecture/game-ai.md#рамки-отладки).

#### Панели настроек

[Подробнее](architecture/game-ai.md#панели-настроек).

#### Союзники в арене

[Подробнее](architecture/game-ai.md#союзники-в-арене).

#### Убывающее оглушение

[Подробнее](architecture/game-ai.md#убывающее-оглушение).

#### Убывающее сбивание

[Подробнее](architecture/game-ai.md#убывающее-сбивание).

#### Опора на чужом теле

[Подробнее](architecture/game-ai.md#опора-на-чужом-теле).

#### Толкотня

[Подробнее](architecture/game-ai.md#толкотня).

#### Тело погибшего

[Подробнее](architecture/game-ai.md#тело-погибшего).

#### Числа боя

[Подробнее](architecture/game-ai.md#числа-боя).

#### Отдача

[Подробнее](architecture/game-ai.md#отдача).

### Ввод

[Подробнее](architecture/game-controls.md#ввод).

#### Удержание

[Подробнее](architecture/game-controls.md#удержание).

#### Кадр ввода

[Подробнее](architecture/game-controls.md#кадр-ввода).

#### Файл раскладки

[Подробнее](architecture/game-controls.md#файл-раскладки).

#### Езда по опоре

[Подробнее](architecture/game-controls.md#езда-по-опоре).

#### Модель опускается мягче тела

[Подробнее](architecture/game-controls.md#модель-опускается-мягче-тела).

#### Положение для показа

[Подробнее](architecture/game-controls.md#положение-для-показа).

#### Стык вокселей не толкает вбок

[Подробнее](architecture/game-controls.md#стык-вокселей-не-толкает-вбок).

#### Шаги стойки и бег

[Подробнее](architecture/game-controls.md#шаги-стойки-и-бег).

#### Приземление

[Подробнее](architecture/game-controls.md#приземление).

#### Выносливость

[Подробнее](architecture/game-controls.md#выносливость).

#### Спринт

[Подробнее](architecture/game-controls.md#спринт).

#### Высота переката

[Подробнее](architecture/game-controls.md#высота-переката).

#### Заряженный удар и способности меча

[Подробнее](architecture/game-controls.md#заряженный-удар-и-способности-меча).

#### Существа на одном риге

[Подробнее](architecture/game-controls.md#существа-на-одном-риге).

#### Удар по персонажу и смерть

[Подробнее](architecture/game-controls.md#удар-по-персонажу-и-смерть).

#### Лук

[Подробнее](architecture/game-controls.md#лук).

#### Луч прицела

[Подробнее](architecture/game-controls.md#луч-прицела).

#### Камера от третьего лица

[Подробнее](architecture/game-controls.md#камера-от-третьего-лица).

#### Сессия игрока

[Подробнее](architecture/game-controls.md#сессия-игрока).

#### Камера у плеча

[Подробнее](architecture/game-controls.md#камера-у-плеча).

#### Расход стрел

[Подробнее](architecture/game-controls.md#расход-стрел).

#### Снаряды

[Подробнее](architecture/game-controls.md#снаряды).

#### Стрела остаётся

[Подробнее](architecture/game-controls.md#стрела-остаётся).

#### Подбор проходом

[Подробнее](architecture/game-controls.md#подбор-проходом).

## Коды клавиш

[Подробнее](architecture/core-runtime.md#коды-клавиш).

## Фоновые задачи

[Подробнее](architecture/core-runtime.md#фоновые-задачи).

### Дорожки, а не одна очередь

[Подробнее](architecture/core-runtime.md#дорожки-а-не-одна-очередь).

### Остановка

[Подробнее](architecture/core-runtime.md#остановка).

### Что это дало

[Подробнее](architecture/core-runtime.md#что-это-дало).

## Воксели

[Подробнее](architecture/voxels.md#воксели).

### Материалы

[Подробнее](architecture/voxels.md#материалы).

### Слой материала

[Подробнее](architecture/voxels.md#слой-материала).

### Слой состояния

[Подробнее](architecture/voxels.md#слой-состояния).

### Пустота и заглушка

[Подробнее](architecture/voxels.md#пустота-и-заглушка).

### Классы страниц

[Подробнее](architecture/voxels.md#классы-страниц).

## Проверка машины состояний

[Подробнее](architecture/assets-animation.md#проверка-машины-состояний).

## Модель

[Подробнее](architecture/assets-animation.md#модель).

## Плеер анимации

[Подробнее](architecture/assets-animation.md#плеер-анимации).

## Правка ключей анимации

[Подробнее](architecture/assets-animation.md#правка-ключей-анимации).

## События клипа

[Подробнее](architecture/assets-animation.md#события-клипа).

## Доворот поверх позы

[Подробнее](architecture/assets-animation.md#доворот-поверх-позы).

### Голова первой

[Подробнее](architecture/assets-animation.md#голова-первой).

## Снятие кадра

[Подробнее](architecture/assets-animation.md#снятие-кадра).

## Правка формы объёма

[Подробнее](architecture/assets-animation.md#правка-формы-объёма).

## Главный цикл

[Подробнее](architecture/app-loop.md#главный-цикл).

### Тик и кадр

[Подробнее](architecture/app-loop.md#тик-и-кадр).

#### Взгляд на момент тика

[Подробнее](architecture/app-loop.md#взгляд-на-момент-тика).

#### Взгляд для показа

[Подробнее](architecture/app-loop.md#взгляд-для-показа).

## Сеть

Описание модуля `vw.net` — [Сеть](architecture/network.md).

## JSON

Описание `vw::json` — [JSON](architecture/json.md).

## Рендер

Vulkan-Hpp через официальный модуль `import vulkan` (Vulkan-Headers из vcpkg,
не из SDK). Конфигурация биндинга задаётся один раз в
`cmake/vw_vulkan_module.cmake` и в исходники не попадает: без исключений,
`std::expected` вместо `ResultValue`, без конструкторов (designated
initializers), без smart handles, динамический диспетчер.

Диспетчер инициализируется в три шага в `vulkan_context` — загрузчик, инстанс,
устройство. Из-за этого `vulkan-1` не линкуется вовсе.

Ошибки — по двухуровневой политике: `vk_must` роняет процесс с контекстом
(создание ресурсов), а вызовы с несколькими легальными кодами
(`acquireNextImageKHR`, `presentKHR`) разбирают их по месту.

Владение GPU-ресурсами — пулы и обёртки (`combined_buffer`, `mesh_pool`,
`page_pool`), без `vk::raii`: скоуповый RAII враждует с кадрами в полёте.

Как устроены квад, кластерный свет и время жизни ресурсов, описано в
[`rendering.md`](rendering.md). Запечённый и динамический свет описан в
[`lighting.md`](lighting.md), видимость чанков и стриминг колонок — в
[`world.md`](world.md). Данные, которые C++ и шейдеры обязаны менять вместе,
перечислены в навыке `gpu-contracts`.

## Отладочная панель

`CTRL+F12` открывает Debug Tool. Главное окно держится маленьким: кадровые
числа, память, вызовы отрисовки и график пиков. Всё остальное — окна, которые
открывает его менюбар: `Stats` (Systems, Render, Buffers, World) и `Settings`
(View, Lighting, Shadows, Lights, Fog). Настройки рендера живут здесь, а не в
приложении: их правит движок, и дублировать их в каждом стенде значит держать
несколько разъезжающихся копий одних и тех же ползунков.

Панель — метод `debug_window`, а не отдельный класс: состояние у них общее
(максимумы метрик, флаги открытости), а тела разложены по имплементационным
юнитам одного модуля — `debug_window.cpp` (оболочка, меню, кадровые числа),
`debug_panels_stats.cpp` и `debug_panels_settings.cpp`.

Время систем меряет сам `world::update`: каждая система носит своё имя
(`system_name`), а `world_update_stats` держит массив в порядке кортежа; за кадр
складываются все тики кадра и проход кадра. Замер
идёт всегда — метрика, которую надо включить, показывает не тот кадр, из-за
которого её открыли, — и попадает не только в окно Systems, но и в отчёт
бенчмарка отдельной таблицей `system (ms)` и секцией `systems` в JSON.

## Границы со сторонним кодом

Четыре места, где C API легален, и все четыре проверяет линт:

- `engine/net/src/socket/socket.cpp` — системные сокеты (WinSock и POSIX);
  наружу сокет уходит как `uint64` внутри `socket_handle`.
- `engine/platform/src/window/window.cpp` — GLFW создаёт `VkSurfaceKHR`; наружу
  сюрфейс уходит как `uint64`, чтобы Vulkan не попал в интерфейс платформы.
- `engine/gfx/src/render/renderer.cpp` — бэкенд `imgui_impl_vulkan` принимает
  только C-хэндлы, на границе стоят четыре `static_cast`.
- `engine/gfx/src/render/vulkan_context.cpp` — единственный файл, называющий
  `vk::detail`, за собственным аксессором `dispatcher()`.

ImGui и GLFW остаются заголовочными и живут только в global module fragment
имплементационных юнитов. Наружу из `vw.gfx` их типы не выходят: debug-окна
регистрируются колбэком, приложение зовёт ImGui через свой include.

## Сборка

Только генератор Ninja. На Windows — из окружения `vcvars64.bat`: `import std`
требует модуля стандартной библиотеки, а Clang, целящийся в MSVC-ABI, берёт его
из `std.ixx` от MSVC.

На Linux `import std` работает штатным путём CMake, без `std.ixx`: Clang с
libc++ приносит собственный std-модуль. Там собирается и headless-ядро — так
устроены санитайзерные джобы, — и полная конфигурация с `vw.platform`, `vw.gfx`
и приложениями. Последней нужен overlay-триплет `x64-linux-libcxx`
(`cmake/triplets/`), иначе зависимости приедут из vcpkg собранными libstdc++ и
ABI разъедется:

```
export CC=clang CXX=clang++          # тот же компилятор соберёт порты vcpkg
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_CXX_FLAGS=-stdlib=libc++ -DCMAKE_EXE_LINKER_FLAGS=-stdlib=libc++ \
      -DVCPKG_TARGET_TRIPLET=x64-linux-libcxx \
      -DVCPKG_OVERLAY_TRIPLETS=$PWD/cmake/triplets \
      -DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake
```

Собирается — не значит проверена на ходу: GPU в CI нет, и `sculptor` под Linux
никто не запускал.

```
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/release
ctest --test-dir build/release --output-on-failure
```

Опции: `VW_BUILD_GFX`, `VW_BUILD_APPS`, `VW_BUILD_TESTS`. Headless —
`-DVW_BUILD_GFX=OFF -DVW_BUILD_APPS=OFF -DVCPKG_MANIFEST_NO_DEFAULT_FEATURES=ON`.

Зависимости: Catch2, GLFW, ImGui (glfw-binding, vulkan-binding), Vulkan-Headers.
Версии зафиксированы в `vcpkg.json` через `builtin-baseline` и `version>=`.

Гигиену интерфейсов проверяет `python scripts/lint_modules.py`. Он же следит,
чтобы в коде не было комментариев: объяснения живут в `docs/`, а код ссылается
на них строкой `// см. docs/…`.

## Известные долги

- **`:resource` и `:render` экспортируются.** Формально это оставляет vk-типы в
  интерфейсе — как типы приватных членов. Перевести партиции во внутренние
  мешает `gfx::shadow_map::cascade_count`, который читает Sculptor. Назвать
  `vk::`-имя снаружи `vw.gfx` всё равно нельзя — это проверяет линт.
- **Системы обходят мир через `view`, а не `for_each`.** Итераторная обёртка
  стоит 0,26 мс против 0,18 мс на проход по 160 000 сущностей
  ([обход](#обход)); перевод не приоритетен.
- **CI ни разу не прогонялся.** Workflow написан по известным требованиям
  сборки; проверяется первым пушем.

Способ мерить кадровое время — навык `render-bench`; что в этом времени ещё
стоит править — `docs/optimization.md`. Продукт, ради которого всё это, —
хранилище Obsidian «Voxel World» вне репозитория.
