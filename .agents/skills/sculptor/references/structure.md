# Устройство редактора

Модуль `vw.sculptor` находится в `apps/sculptor/src/`.

| Партиция | Реализация и назначение |
|---|---|
| `:state` | `state.cppm`, `app/app_state.cpp`: документ, сцена и контексты |
| `:shortcuts` | `shortcuts.cppm`, `shortcuts/shortcuts.cpp`: команды и клавиши |
| `:operations` | `operations.cppm`, `operations/`: история изменений |
| `:services` | `services.cppm`, `services/`: проверки и составные действия |
| `:tools` | `tools.cppm`, `tools/`: инструменты и gizmo |
| `:ui` | `ui.cppm`, `ui/`: панели и диалоги |
| `:mcp` | `mcp.cppm`, `mcp/`: JSON-RPC поверх `vw.core.net` |
| `:app` | `app.cppm`, `app/`: владение, запуск, update и render |

Класс внутри существующей партиции добавляется в её `.cppm`; новое тело `.cpp`
регистрируется в PRIVATE sources `apps/sculptor/CMakeLists.txt`.
Не вводи подпартиции без необходимости. При изменении сборки используй `project-build`.

## Update и render

`app::update` вызывается и при свёрнутом окне, `app::render` — только при доступном кадре.
В update находятся `collect_dirty_models`, `prune_contexts_`, `clipboard_service::sync`,
границы объёма, видимость и допустимость инструмента. Не переноси туда ImGui-отрисовку
или `renderer.draw_*`: примитивы накопятся без кадра. Проверка состояния popup сама не рисует.

Документ не должен зависеть от существования кадра. Новый шаг, необходимый для его
целостности или сохранения, относится к update. Правящий инструмент запускается только
при `ctx.allows_tool`; проверь также `default_tool()` соответствующего контекста.

`view_service` управляет проекцией и кадрированием, `preview_service` — socket preview,
`fitting_service` — телом для примерки. Preview и fitting помечают узлы как content,
чтобы они не попали в prefab. Размещение вещи вычисляет `ecs::place_in_socket`,
включая её корневой масштаб; не копируй трансформ сокета вместо композиции.

UI-флаги занятости могут обновляться только при render. `app_state::reset` не должен
сбрасывать их, пока реальный popup остаётся открыт при свёрнутом окне.
