# Voxel World

Воксельный движок на C++23/Vulkan. Движок + ECS + приложение Sculptor (редактор
вокселей). Указатель технической документации — `docs/README.md`, описание движка —
`docs/ENGINE.md`. Техническая документация, планы и решения — в `docs/`.
Геймдизайн и планы игры — в хранилище Obsidian «Voxel World» вне репозитория:
роадмап — `50 Производство/02 Роадмап MVP.md`, шаги —
`50 Производство/06 Шаги/`.
Подсистемы подробно: `docs/architecture/lighting.md` (свет),
`docs/architecture/rendering.md` (рендер), `docs/architecture/world.md` (мировая
сетка), `docs/architecture/ui.md` (интерфейс игры). Что оптимизировано и что
станет дорого при росте — `docs/optimization.md`. Управление редактором по MCP —
`docs/tools/sculptor-mcp.md`. План света и отсева — `docs/plans/lighting.md`;
устройство физики — `docs/architecture/physics/implementation.md`, оставшиеся
задачи — `docs/plans/physics-followups.md`. Ручная проверка изменений —
`docs/work/manual-checks.md`.

## Architecture

Всё — именованные модули C++: движок из восьми библиотек, игра `vw.game`, интерфейс `vw.ui` плюс
приложения `vw.sculptor` и `vw.arena`. Заголовков движка не существует, только `import`.

- **vw.core** (`engine/core/src/`, таргет `vw_core`) — типы, math, transform,
  лог, воксели, геометрия `vw::spatial`, JSON `vw::json`, коды клавиш
  (`vw::keyboard`, `vw::mouse`, значения свои, не GLFW); каталоги
  `types/ math/ utils/ spatial/ voxels/ log/ json/ input/`
- **vw.asset** (`engine/asset/src/`, таргет `vw_asset`) — модели, анимации,
  форматы `.vox`/`.voxa`, хранилище ассетов. Зависит только от `vw.core` и
  ничего не знает про ECS; каталоги `model/ anim/ serial/`
- **vw.net** (`engine/net/src/`, таргет `vw_net`) — адреса, сокеты TCP и UDP,
  сервер HTTP. Зависит только от `vw.core`, собирается без Vulkan; системные
  сокеты живут ровно в одном `.cpp`; каталоги `socket/ http/`
- **vw.physics** (`engine/physics/src/`, таргет `vw_physics`) — единая физика без
  мира: повёрнутая коробка, интерфейс вокселей `physics::voxel_field`, часы шага.
  Зависит только от `vw.core`; переходник к сетке — `ecs::grid_voxels` в
  `vw.world`. Устройство — `docs/architecture/physics/implementation.md`;
  каталоги `geometry/ voxels/ clock/`
- **vw.ecs** (`engine/ecs/src/`, таргет `vw_ecs`) — entity, type-erased пул,
  реестр с рантайм-идентификаторами компонентов
- **vw.world** (`engine/world/src/`, таргет `vw_world`) — компоненты, системы,
  сетка чанков, свет, чтение и запись сцены. Собирается без Vulkan;
  каталоги `scene/ components/ systems/ grid/ light/ spatial/`
- **vw.game** (`engine/game/src/`, таргет `vw_game`) — правила игры: системы и
  компоненты, которые ставятся в мир через `world::add_system`; порядок тика —
  в `game::install_systems`. Здесь же весь игровой ввод: привязки, кадр ввода,
  `input_mapper`. Зависит от `vw.world` и `vw.ui`, собирается без Vulkan; каталоги по
  слоям бойца (`input/ control/ humanoid/ equipment/ moves/ combat/ spawn/ brain/`)
  и `hud/` — HUD боя поверх `vw.ui`
- **vw.ui** (`engine/ui/src/`, таргет `vw_ui`) — интерфейс игры: сетка 640×360 с
  целым масштабом, атлас с разметкой, растровый шрифт, строки по ключам, холст, меню. Зависит только
  от `vw.core`, собирается без Vulkan; рисует его `sprite_renderer` из `vw.gfx`;
  каталоги `layout/ atlas/ font/ text/ canvas/ menu/`
- **vw.platform** (`engine/platform/src/`, таргет `vw_platform`) — окно, сырой
  ввод, события; GLFW и перевод его кодов живут ровно в одном `.cpp`; каталоги `input/ window/`
- **vw.gfx** (`engine/gfx/src/`, таргет `vw_gfx`) — рендер на `vk::` через
  `import vulkan`, камера, ImGui, debug; C API Vulkan в исходниках нет;
  каталоги `camera/ resource/ render/ debug/ engine/`

- **Apps** — `apps/sculptor/` (модуль `vw.sculptor`, партиции `:state`,
  `:shortcuts`, `:operations`, `:services`, `:tools`, `:ui`, `:mcp`, `:app`), `apps/testbed/`
  (`vw.testbed`: стенд `:app`, сцена на партицию в `:scenes.*`, пути камеры
  `:cameras`, приборы `:probes.*`), `apps/arena/` (`vw.arena`)
- **Shaders** — GLSL → SPIR-V (`shaders/`)

Исходники разложены по смысловым каталогам внутри `src/`; в корне лежит только
первичный интерфейс модуля. Имя партиции повторяет каталог
(`vw.world:systems.transform`), а крупные партиции — агрегаторы из `export import`.

Пространства имён: `vw` (core), `vw::spatial` (геометрия), `vw::json`, `vw::asset` (данные
ассетов), `vw::net` и `vw::net::http` (сеть), `vw::physics` (физика), `vw::ecs` (реестр, мир, компоненты,
системы), `vw::game` (игра), `vw::ui` (интерфейс игры), `vw::plat` (окно и ввод), `vw::gfx`, `vw::sculptor` и вложенное
`vw::sculptor::mcp` (сервер MCP). Модуль ≠ namespace: `vw.world` экспортирует `vw::ecs`,
включая сериализацию сцены в `:scene.*`, а `vw.asset` — одноимённое `vw::asset`.

Undo/redo в Sculptor — command-паттерн через `base_operation`.

## Key Commands

Только генератор Ninja и только из окружения `vcvars64.bat`.

- `cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build/release`
- `ctest --test-dir build/release --output-on-failure`
- `sculptor --mcp` — редактор с сервером MCP на `127.0.0.1:17800`; адрес и настройка Codex описаны в `docs/tools/sculptor-mcp.md`

Подробности — навык `cmake-build`.

## CRITICAL RULES

- ALWAYS trailing return type: `auto foo() -> int32;`
- ALWAYS типы проекта (`uint32`, `float32`) вместо встроенных и std
- NEVER комментарии в коде — ни в C++, ни в GLSL, ни в CMake, Python или CI.
  Код объясняет себя именами и типами. Сложный алгоритм, замеренное решение или
  контракт между модулями описывается в `docs/`, а в коде остаётся максимум
  ссылка `// см. docs/<файл>.md#<раздел>`. Исключения и проверка — `cpp-style`
- ALWAYS запускай тесты после изменений в `engine/`
- NEVER форвард-объявляй сущности модулей вне их модуля — только импортируй
- NEVER исключения в горячих путях
- NEVER `#include` своих заголовков и `.inl.h` — их больше нет, только `import`
- NEVER текстовые std-заголовки: `import std;` (макросы — исключение, см. `cpp-style`)
- NEVER коммить и создавать ветки без прямой просьбы пользователя

## Skills

- **`cpp-style`** — стиль C++, устройство модульного кода, рецепты добавления
  компонентов и систем, правка форматов ассетов
- **`perf-rules`** — как писать под нагрузку: что такое горячий путь, строки и
  хэши в кадре, скретчи, сложность, воркеры, цена своих замеров
- **`cmake-build`** — сборка, таргеты, опции, тесты, headless-конфигурация
- **`render-bench`** — кадровые замеры: запуск `testbed` по сценам,
  снятие чисел до и после правки, пороги и вердикт по отчёту
- **`gpu-contracts`** — данные, общие для C++ и шейдеров: что менять вместе и
  чем проверить
- **`sculptor`** — редактор: рецепты инструментов и операций, сервисы узлов,
  объёмов, клипов и машин, сервер MCP, ловушки записи, undo и ImGui
- **`sculptor-mcp`** — контент через MCP запущенного Sculptor: порядок работы,
  координаты, масштаб, палитра, имена, сохранение
- **`git-workflow`** — что агент делает сам, формат коммитов и веток
- **`economy-model`** — модель спуска и экономики: пересчёт подземелий, боя, добычи и
  цен по правке параметра, что крутить по жалобе с плейтеста
- **`project-review`** — ревью изменений и проектных соглашений
- **`project-tests`** — выбор, сборка и запуск подходящих тестов
- **`shader-check`** — проверка компиляции шейдеров
- **`docs-maintenance`** — ведение и реорганизация технической документации
  с проверкой ссылок и сохранением контрактов

## Working Style

- Сначала план, потом код
- Делай небольшие логически завершённые изменения и проверяй их подходящими тестами
- Для независимых задач используй субагентов, если это разрешено и доступно в текущей сессии
