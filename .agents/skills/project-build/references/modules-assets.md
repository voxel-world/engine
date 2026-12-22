# Модули, шейдеры и ассеты

Читай при добавлении unit, изменении imports или доставки ресурсов.
Интерфейсные и внутренние `.cppm` идут в `FILE_SET CXX_MODULES`, `.cpp` — в PRIVATE.
`BASE_DIRS src` сохраняется; файлы внутри него перечисляются с подкаталогами.

```cmake
target_sources(vw_world
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/world.cppm
            src/components/light_component.cppm
    PRIVATE
        src/world.cpp
        src/systems/placed_light_system.cpp
)
```

Экспортируемая interface partition должна быть достижима через primary interface
или агрегатор `export import`. Внутренние implementation partitions не превращай
в публичный API ради исправления imports. Неполные exports могут проявляться как
C1001 в MSVC; добавление явного import помогает диагностировать missing imports.
Каждой библиотеке нужны `vw_use_std_module(target)` и `vw_set_warnings(target)`.
Соглашения C++ и placement тел — отдельный навык cpp-style.

`cmake/vw_std_module.cmake` использует CXX_MODULE_STD для поддерживаемых toolchains;
Clang с ABI MSVC получает std.ixx из VCToolsInstallDir через vw_std.
`cmake/vw_vulkan_module.cmake` создаёт VulkanHppModule для import vulkan;
его PUBLIC VULKAN_HPP flags меняются согласованно.

## Значения конфигурации в коде

Передавай compile definitions PRIVATE владельцу, затем экспортируй constexpr.
Макрос, по-разному определённый у потребителей module API, создаёт ODR-риск.
Образцы: VW_LOG_MIN_LEVEL и vw::log::min_level, VW_ENGINE_BUILD_TYPE и vw::build_info::build_type.

## Shader compilation и доставка

`cmake/shaders.cmake` компилирует vert/frag/comp в `shaders_compiled` через glslc.
Include path — `shaders/include`; depfiles обеспечивают перестройку потребителей.
Новая стадия shader требует изменения glob. Самостоятельный .glsl не компилируется.
`vw_setup_shaders(exe)` копирует результат в каталог shaders рядом с приложением.
POST_BUILD недостаточен: shader-only правка не обязана перелинковывать exe.
Копия обновляется только сборкой цели приложения; режим runner `shaders` её не трогает.
Приложение зависит от custom target доставки; копируется готовый каталог целиком.

`vw_setup_assets(exe)` очищает и копирует assets целиком: старые переименованные
файлы не должны оставаться в runtime-копии. Arena читает эту копию.
Sculptor использует VW_SCULPTOR_ASSET_ROOT и обычно правит assets исходного дерева.
Для пакета относительный корень задаётся `-DVW_SCULPTOR_ASSET_ROOT:STRING=.`;
без явного STRING CMake PATH cache превращает точку в абсолютный путь машины.
