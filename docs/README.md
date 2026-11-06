# Voxel World: техническая документация

Воксельный движок на C++23 и Vulkan, игровой слой и редактор Sculptor. Код
организован в именованные модули. Геймдизайн, игровые правила и контент ведутся
в отдельном хранилище Obsidian; здесь описаны реализация и техническая работа.

## Модули

| Модуль | Назначение |
|---|---|
| `vw.core` | Типы, математика, воксели, JSON, ввод и фоновые задачи. |
| `vw.asset` | Модели, анимации и форматы ассетов. |
| `vw.net` | Адреса, сокеты и HTTP-сервер. |
| `vw.physics` | Геометрия, запросы, тела и решатель. |
| `vw.ecs` | Сущности, пулы и реестр компонентов. |
| `vw.world` | Мир, системы, сетка чанков и освещение. |
| `vw.game` | Игровой ввод, бой, поведение и игровые системы. |
| `vw.ui` | Интерфейс игры. |
| `vw.platform` | Окно и платформенный ввод. |
| `vw.gfx` | Vulkan-рендер, камера и отладка. |

`vw.asset`, `vw.net` и `vw.physics` зависят от `vw.core`; мир связывает данные,
ECS и физику. Игра и графика собираются поверх мира и встречаются в приложении.
`vw.sculptor`, `vw.arena` и `vw.testbed` — приложения. Headless-сборка не требует
Vulkan для core, asset, net, physics, world и game.

## Архитектура

- [ECS](architecture/ecs.md), [системы мира](architecture/world-systems.md), [мировая сетка](architecture/world.md), [физика](architecture/physics.md).
- [Базовые средства core: файлы, ввод и задачи](architecture/core-runtime.md), [сеть](architecture/network.md), [JSON](architecture/json.md), [цикл приложения](architecture/app-loop.md).
- [Воксели](architecture/voxels.md), [модели и анимация](architecture/assets-animation.md), [предметы](architecture/items.md), [частицы](architecture/particles.md).
- Игра: [бой](architecture/game-combat.md), [ИИ](architecture/game-ai.md), [управление и камера](architecture/game-controls.md), [интерфейс](architecture/ui.md).
- Графика: [геометрия](architecture/render-geometry.md), [кадр](architecture/render-frame.md), [GPU и диагностика](architecture/render-diagnostics.md), [камера и сцена](architecture/render-scene.md), [освещение](architecture/lighting.md), [LOD](architecture/lod.md).

## Работа над проектом

- [Агентские пайплайны Codex](work/agent-pipelines.md) — оркестрация кода, контента, UI и приёмки.
- [Расширение вариативности](work/agent-pipelines.md#расширение-вариативности-префаба) — цельный черновик, просмотр и правки, утверждение пользователем, перенос в основной префаб; [миграция нежити](plans/undead.md).
- [Артефакты задач](work/agent-pipelines.md#артефакты-задач) — внешние каталоги для логов, снимков исходников и сравнительных сборок.
- [Переход на Codex](plans/codex-pipeline.md) — результаты проверки настройки и оставшиеся испытания процесса.
- [Производительность](optimization.md) — текущие ограничения и методика.
- Технические планы: [рефакторинг](plans/refactor.md), [физика](plans/physics-followups.md), [оптимизация](plans/optimization-priorities.md).
- [Пространственные взаимодействия](plans/spatial-interactions.md) — зафиксированные архитектура и словарь: модели, тела, коллайдеры, слои и события.
- [Модели, чанки и свет: архитектура и план внедрения](plans/model-storage-implementation.md) — единственный действующий план этой миграции: решения, типы, владение, этапы, удаление заменяемых систем и приёмка. Реализованы M1/M2, шлюзы R0, runtime-владение M3A, документные объёмы M3B, terrain/read context M4A и индекс мебели/terrain-транзакции M4B1, материализация known-air M4B2.1, мировой cover M4B2.2, смешанные terrain/cover транзакции M4B2.3 и операции мебели M4B2.4; следующий функциональный шаг M4C — удержание, сохранение и граница симуляции. Открытые проверки и ограничения производительности указаны в плане.
- [Реализация физической системы](plans/spatial-implementation.md) — финализированный план P0–P13, зависимости, миграция и приёмка.
- [Подготовка P0](work/spatial-p0.md) — карта файлов, schema, инвентаризация и исходные тесты/замеры физики.
- [Каталог и фильтры P1](work/spatial-p1.md) — реализация числовой политики, строгого каталога и bootstrap.
- [Визуальные границы P2](work/spatial-p2.md) — независимость рендера от коллайдеров, sway и приёмка.
- [Компонент мировой сетки](work/world-grid-component.md) — отделение данных чанка от модели.
- [MCP Sculptor](tools/sculptor-mcp.md) и [ручная проверка](work/manual-checks.md).
- Процедуры сборки, стиля и замеров находятся в `.agents/skills/`.

## Завершённые исследования моделей и света

Отчёты сохраняют измерения, методику, ограничения и пути внешних артефактов.
Это подтверждения решений, а не отдельные планы внедрения. Исторические
CPU-алгоритмы и параметры стендов не подменяют [актуальный план](plans/model-storage-implementation.md).

| Исследование | Что проверено |
|---|---|
| [Память моделей Arena](work/model-memory.md) | Census сцены и оценка uniform/dense |
| [Размер страниц](work/page-size-study.md) | 4³/8³/16³/32³, память, мешинг и правки; выбрано 8³ |
| [Хранение света](work/light-storage-study.md) | CPU sky/RGB, U/D и surface-only; не готовый GPU layout |
| [Блочный свет в других движках](work/block-lighting-survey.md) | Первичные источники и работа с большими излучающими областями |
| [CPU-обновление света](work/light-update-study.md) | Эталон, очереди и квоты; исторический CPU-кандидат |
| [GPU-свет чанков](work/gpu-column-light-study.md) | Вертикальное небо, emission и видимость на RTX 3070 |
| [Сто движущихся источников](work/mobile-light-100-study.md) | Резидентная геометрия, траектории и подвижный GPU-слой на RTX 3070 |
