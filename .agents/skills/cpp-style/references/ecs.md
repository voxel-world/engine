# Рецепты ECS

**Новый компонент ECS:** структура в подходящем
`engine/world/src/components/<group>_component.cppm` (новая группа — новая
партиция `:components.<group>` плюс строка в агрегаторе `components.cppm`),
namespace `vw::ecs`. Компонент — открытые поля без геттеров и `friend`; методы
допустимы, только если меняют свои поля. Читают его `get`, пишут `edit`. То, что
считает одна система, — выходной компонент с `using written_by = система;`: его
пишет только хозяин, через `world.registry()`. Если хозяину нужно узнавать о
правках, он слушает тип (`registry::watch<T>()`) и разбирает `requested<T>`.
Отдельная регистрация не нужна: идентификатор выдаётся лениво по первому
обращению.

**Новая система ECS:** объявление в новой партиции
`engine/world/src/systems/<name>_system.cppm` (`export module
vw.world:systems.<name>;`), строка в агрегаторе `systems/systems.cppm`, тело —
`engine/world/src/systems/<name>_system.cpp` (`module vw.world;` + `import std;`).
Оба файла добавить в `engine/world/CMakeLists.txt`: `.cppm` в `FILE_SET
CXX_MODULES`, `.cpp` в `PRIVATE`. Систему поставить в её стадию в `world::add_engine_systems_` (`world.cpp`).
Хуки `on_add<C>`/`on_remove<C>` система объявляет списком `observed_components`,
`shutdown()` подхватывается концептом.

**Система вне движка (игра, приложение):** тот же класс — `system_name`,
конструктор от `world&` и своих зависимостей, `update(float32)`, — ставится в мир
тем же вызовом `world.add_system<S>(ecs::tick_stage::…, args...)`. Все вызовы `add_system` модуля лежат в одной функции: порядок строк и
есть порядок тика внутри стадии. Хуки объявляются списком `using
observed_components = ecs::component_list<…>;` плюс шаблонные `on_add<C>` /
`on_remove<C>`. Компонент такой системы следует тому же рецепту, что и компонент
движка : данные, `get`/`edit`, выходные — с `written_by`. Системы
ставятся до создания сцены. Контракт наборов, стадии и сторож порядка —
`docs/architecture/world.md`.

**Пер-кадровый обход:** `registry::for_each<Cs...>(fn)` для горячего обхода; измеряй цену на нужном масштабе.
