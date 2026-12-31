# Конфигурация и охват

Открывай при создании нового build directory или выборе его возможностей.
Для обычного изменения переиспользуй подходящий cache и строй нужные targets.
Штатные каталоги: `build/release`, `build/debug`, `build/ci-headless` и другие
явно названные конфигурации. Пробные деревья, логи и сравнительные бинарники —
в `~/Hobby/voxel-world/artifacts/<задача>/<запуск>/`.

## Первый configure

Windows-команды выполняются из Developer Command Prompt/vcvars64. Сам runner
не конфигурирует каталог. Пример явно запрошенной графической конфигурации:

```text
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=C:/Users/lucius/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows
```

Headless исключает Vulkan, GLFW и ImGui. VW_BUILD_GFX выбирает также vcpkg-фичу gfx до загрузки toolchain:

```text
cmake -S . -B build/ci-headless -G Ninja -DCMAKE_BUILD_TYPE=Release -DVW_BUILD_GFX=OFF -DVW_BUILD_APPS=OFF -DCMAKE_TOOLCHAIN_FILE=C:/Users/lucius/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows
```

Пути к установленному vcpkg и VS могут отличаться. После переноса исходников
или build directory выполни configure явно: cache содержит абсолютные пути.
Не создавай вложенную копию исходников в build/out/bench — IDE может увидеть
одни и те же module interfaces дважды.

## Targets

| Targets | Назначение |
|---|---|
| `vw_core`, `vw_core_net`, `vw_world_content`, `vw_world`, `vw_game` | Общие headless-библиотеки движка и игровой симуляции. |
| `vw_gfx_window`, `vw_gfx`, `vw_game_client` | Клиентская конфигурация: окно и ввод, графика и UI, представление игры. |
| Приложения | Линкуют используемые библиотеки явно; общего target `vw_engine` нет. |
| `core_tests`, `core_task_tests`, `core_data_tests`, `content_tests`, `net_tests`, `physics_tests`, `ecs_tests`, `world_tests`, `game_tests` | Catch2 test executables. |
| `window_tests`, `ui_tests`, `gfx_tests`, `game_client_tests` | Клиентские проверки; targets существуют только при `VW_BUILD_GFX=ON`. |
| `vw_compile_shaders` | Компиляция GLSL через glslc. |
| `atlas`, `atlas_tests` | Карта мира при `VW_BUILD_APPS=ON`, тесты при включённых приложениях и тестах. Для PNG достаточно `vw_gfx_image` и CPU. |
| `sculptor`, `arena`, `testbed` | Приложения графической конфигурации. |
| `view_bench`, `physics_bench` | Общие диагностические CPU-стенды; timing снимай в Release. |
| `particle_bench` | CPU-стенд декоративных частиц; требует графической конфигурации. |

core_data_tests проверяет воксели, модели и анимацию без world;
core_task_tests проверяет исполнитель и группы задач без world.

CTest regex выбирает cases, а не эти targets. Для сложного изменения расширяй
набор по реальным зависимостям; путь файла сам по себе его не определяет.
Например, изменение ownership модели может затрагивать content, world, game и gfx,
а headless-конфигурация не доказывает исправность shader/layout контракта.

## Cache options

Источник истины — корневой CMakeLists.txt и CMake файлов модулей.
`VW_BUILD_GFX`, `VW_BUILD_NET`, `VW_BUILD_GAME`, `VW_BUILD_GAME_CLIENT`,
`VW_BUILD_APPS`, `VW_BUILD_TESTS` управляют составом. Сетевой модуль не
реэкспортируется из vw.core. Клиент игры требует включённых game и gfx.
При GFX=OFF и APPS=ON собирается Atlas без окна. При включённых приложениях или графике vcpkg-фича image добавляет stb. `VW_WARNINGS_AS_ERRORS` включает строгие warnings.
`VW_AVX2` задаёт согласованные ISA flags до std module; разные `/arch` несовместимы.
`VW_SCULPTOR_MCP` требует сетевого компонента и управляет включением реализации MCP, `--mcp` — запуском сервера.
`VW_LOG_MIN_LEVEL` задаёт compiled logging. Фаззеры включаются отдельно.
Не меняй cache options для обхода посторонней ошибки без явного основания.
