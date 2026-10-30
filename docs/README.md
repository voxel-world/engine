# Документация проекта

`docs/` содержит техническое устройство, контракты, технические планы и решения,
инструкции проверки и замеры. Геймдизайн, правила игры, контент и относящиеся к
ним решения и планы ведутся в хранилище Obsidian «Voxel World».

## Архитектура

- [Обзор движка](ENGINE.md) — модули, зависимости и указатель прежних разделов.
- [ECS](architecture/ecs.md) и [системы мира](architecture/world-systems.md) — компоненты, события, трансформы и порядок тика.
- [Ввод и фоновые задачи](architecture/core-runtime.md), [сеть](architecture/network.md), [JSON](architecture/json.md).
- [Воксели и материалы](architecture/voxels.md), [модели и анимация](architecture/assets-animation.md).
- [Предметы и добыча](architecture/items.md), [частицы](architecture/particles.md), [цикл приложений](architecture/app-loop.md).
- Игра: [бой](architecture/game-combat.md), [ИИ и арена](architecture/game-ai.md), [управление и движение](architecture/game-controls.md); [указатель игровых систем](architecture/game.md).
- [Мировая сетка](architecture/world.md), [интерфейс](architecture/ui.md), [рендер](architecture/rendering.md), [свет](architecture/lighting.md).
- Рендер: [геометрия](architecture/render-geometry.md), [кадр](architecture/render-frame.md), [GPU и диагностика](architecture/render-diagnostics.md), [камера и сцена](architecture/render-scene.md).
- [Физика](architecture/physics/implementation.md), [LOD](architecture/lod/lod.md), [пресеты качества и база измерений](architecture/lighting/quality.md).

## Инструменты и проверка

- [MCP в Sculptor](tools/sculptor-mcp.md) — подключение, протокол и инструменты редактора.
- [Ручная проверка](work/manual-checks.md) — оставшиеся проверки изменений.
- Процедуры сборки, стиля, замеров и работы со Sculptor находятся в `.agents/skills/`.

## Производительность

[Обзор оптимизации](optimization.md) содержит методику, карту состояния, целевые
метрики и ссылки на [тематические исследования](performance/) по окклюзии,
стримингу, кадровым системам, данным, памяти, потокам и ровности кадра.
Условия и даты исторических измерений сохранены в самих исследованиях.

## Технические планы

- [Рефакторинг](plans/refactor.md).
- [Свет, свойства вокселей и отсев](plans/lighting.md).
- [Оставшиеся задачи и риски физики](plans/physics-followups.md).
- [Приоритеты оптимизации](plans/optimization-priorities.md); статус отдельных вопросов в исследованиях нужно сверять с кодом и актуальными замерами.
- Оставшиеся задачи LOD описаны в [техническом документе LOD](architecture/lod/lod.md) и оптимизации.

В планах отдельно обозначай реализованное, открытые вопросы и исторические
решения. При изменении подсистемы сверяй описание с кодом и тестами.

## Совместимость ссылок

Файлы в корне `docs/`, такие как `world.md`, `physics-plan.md` и `light-plan.md`,
пока сохраняют старые заголовки и переходы: на них ссылаются код, навыки и
существующие записи. Для чтения начинай с тематических документов выше. При
дальнейшем изменении структуры следуй навыку `docs-maintenance`.
