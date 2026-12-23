---
name: project-build
description: Сборка выбранных целей, запуск выбранных тестов или компиляция шейдеров voxelworld. Используй для исполнения проверок и изменения конфигурации сборки; CI и смену toolchain открывай отдельно по необходимости.
---

# Сборка и проверки

Выбери существующую конфигурацию и явный охват по изменённым зависимостям.
Обычная проверка не требует новой конфигурации, полного CTest или повторения CI.
На Windows нужны Ninja и среда vcvars; runner подготавливает её один раз.
Не запускай сборки одного каталога параллельно и не совмещай их с benchmark.

| Режим | Что выполняет | Обязательные параметры |
|---|---|---|
| `build` | `cmake --build` выбранных targets | `BuildDir`, `Targets`, `ArtifactDir` |
| `test` | Targets → discovery → выбранный CTest | те же и `TestRegex` |
| `shaders` | Только `vw_compile_shaders` | `BuildDir`, `ArtifactDir` |

```powershell
& .agents/skills/project-build/scripts/check.ps1 -BuildDir build/release -Mode build -Targets @('vw_world') -ArtifactDir $HOME/Hobby/voxel-world/artifacts/task/check
& .agents/skills/project-build/scripts/check.ps1 -BuildDir build/release -Mode test -Targets @('ecs_tests') -TestRegex '^an entity' -ArtifactDir $HOME/Hobby/voxel-world/artifacts/task/tests
& .agents/skills/project-build/scripts/check.ps1 -BuildDir build/release -Mode shaders -ArtifactDir $HOME/Hobby/voxel-world/artifacts/task/shaders
```

`TestRegex` выбирает имена CTest cases, а не имена бинарников. Проверь фактический
`selected_count`: ноль — ошибка. Пример regex не является универсальным набором ECS.
Runner не угадывает targets по файлам, не вызывает configure/install и не исключает
упавшие тесты. Сохраняет полные логи, JUnit и `summary.json` во внешнем каталоге;
stdout содержит только статус, охват и путь. Реальные коды CMake/CTest сохраняются.
Известный baseline failure остаётся ошибкой проверки; его происхождение оценивается
по отдельному доказательству, а не по желанию получить зелёный результат.

## Шейдеры перед запуском приложения

Режим `shaders` только компилирует `.spv` в `shaders_compiled`. Приложение читает копию
в `shaders` рядом с exe, а её обновляет лишь сборка цели приложения. После правки GLSL
перед запуском или замером собирай саму цель (`-Mode build -Targets @('testbed')`):
она компилирует и копирует шейдеры. Возвращая исходник шейдера из копии, обнови время
изменения (`touch`); `Copy-Item` сохраняет старое время, и glslc пропустит файл.
Для сравнения вариантов шейдера убедись, что `.spv` рядом с exe новее исходника.

## Справка по задаче

- Параметры runner, коды и результаты: [runner.md](references/runner.md).
- Первый configure, headless, зависимости и targets: [configuration.md](references/configuration.md).
- Добавление module unit, доставка shader/assets: [modules-assets.md](references/modules-assets.md).
- Смена CMake/compiler, warnings, CI, sanitizers/fuzzers: [toolchain-ci.md](references/toolchain-ci.md).
- Только при подготовке пакета: [release.md](references/release.md).

После достаточной проверки сообщи выполненный охват и ограничения. Повторяй лишь
проверки, затронутые новым исправлением или оставшейся неопределённостью.
