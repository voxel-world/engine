# Конфигурация и охват

Открывай при создании нового build directory или выборе его возможностей.
Для обычного изменения переиспользуй подходящий cache и строй нужные targets.
Штатные каталоги: `build/release`, `build/debug`, `build/ci-headless` и другие
явно названные конфигурации. Пробные деревья, логи и сравнительные бинарники —
в `../voxelworld-artifacts/<задача>/<запуск>/`.

## Первый configure

Windows-команды выполняются из Developer Command Prompt/vcvars64. Сам runner
не конфигурирует каталог. Пример явно запрошенной графической конфигурации:

```text
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=C:/Users/lucius/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows
```

Headless исключает Vulkan, GLFW и ImGui, включая vcpkg-фичу gfx:

```text
cmake -S . -B build/ci-headless -G Ninja -DCMAKE_BUILD_TYPE=Release -DVW_BUILD_GFX=OFF -DVW_BUILD_APPS=OFF -DVCPKG_MANIFEST_NO_DEFAULT_FEATURES=ON -DCMAKE_TOOLCHAIN_FILE=C:/Users/lucius/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows
```

Пути к установленному vcpkg и VS могут отличаться. После переноса исходников
или build directory выполни configure явно: cache содержит абсолютные пути.
Не создавай вложенную копию исходников в build/out/bench — IDE может увидеть
одни и те же module interfaces дважды.

## Targets

| Targets | Назначение |
|---|---|
| `vw_core`, `vw_input`, `vw_runtime_jobs`, `vw_runtime`, `vw_asset`, `vw_net`, `vw_physics`, `vw_ecs`, `vw_world` | Headless-библиотеки движка. |
| `vw_game`, `vw_ui` | Игра и UI, тоже без Vulkan. |
| `vw_platform`, `vw_gfx` | Графическая конфигурация. |
| `vw_engine` | INTERFACE-набор движка для приложений; game/UI линкуются отдельно. |
| `core_tests`, `input_tests`, `runtime_tests`, `asset_tests`, `net_tests`, `physics_tests`, `ecs_tests`, `world_tests`, `game_tests`, `ui_tests` | Catch2 test executables. |
| `gfx_tests` | CPU-проверки gfx; target существует только при `VW_BUILD_GFX=ON`. |
| `vw_compile_shaders` | Компиляция GLSL через glslc. |
| `sculptor`, `arena`, `testbed` | Приложения графической конфигурации. |
| `view_bench`, `physics_bench` | Диагностические CPU-стенды; timing снимай в Release. |

CTest regex выбирает cases, а не эти targets. Для сложного изменения расширяй
набор по реальным зависимостям; путь файла сам по себе его не определяет.
Например, изменение ownership модели может затрагивать asset, world, game и gfx,
а headless-конфигурация не доказывает исправность shader/layout контракта.

## Cache options

Источник истины — корневой CMakeLists.txt и CMake файлов модулей.
`VW_BUILD_GFX`, `VW_BUILD_APPS`, `VW_BUILD_TESTS` управляют составом;
APPS=ON при GFX=OFF запрещён. `VW_WARNINGS_AS_ERRORS` включает строгие warnings.
`VW_AVX2` задаёт согласованные ISA flags до std module; разные `/arch` несовместимы.
`VW_SCULPTOR_MCP` управляет включением реализации MCP, `--mcp` — запуском сервера.
`VW_LOG_MIN_LEVEL` задаёт compiled logging. Фаззеры включаются отдельно.
Не меняй cache options для обхода посторонней ошибки без явного основания.
