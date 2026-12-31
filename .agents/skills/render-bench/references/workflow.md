# Запуск и сравнение

Собирай через `project-build`. Сохрани baseline бинарник вместе с его shaders,
ассетами и зависимыми DLL вне рабочего дерева; текущую сборку проверяй отдельно.
Рабочий каталог процесса — каталог `testbed.exe`. Окно должно презентовать кадры;
runner возвращает его на передний план. Не запускай две серии одновременно.

Выбери минимальные сцены и метрики, покрывающие изменение. Общий кадр не заменяет
короткую затронутую систему. Пример: физика — `physics-pile:parked`,
`frame.p50,frame.p99,physics.p50,physics.p99`; шейдер — нужная световая сцена и
`gpu_world_geometry.p50,gpu_frame.p99`. Имя без префикса ищется в `stages`, `systems`
и `counters`. При совпадении укажи раздел явно, например `systems.physics.p50` или
`counters.grid_staged.max`. Доступные агрегаты зависят от [версии отчёта](reports.md).

## Smoke

```powershell
pwsh -NoProfile -File .agents/skills/render-bench/scripts/run.ps1 -Mode smoke -BeforeExeDir build/release/apps/testbed -AfterExeDir build/release/apps/testbed -Scenes terrain:parked -Metrics frame.p50,frame.p99 -Frames 120 -Warmup 60 -Pairs 1 -OutDir $HOME/Hobby/voxel-world/artifacts/render-bench/smoke-1
```

Один AB и по одному отброшенному запуску A/B. Даже при одинаковом exe это только
проверка запуска и схемы. Малый smoke не обеспечивает устойчивой нагрузки и
малой дисперсии; несопоставимость надо исправить перед замером.

## Measure

```powershell
pwsh -NoProfile -File .agents/skills/render-bench/scripts/run.ps1 -Mode measure -BeforeExeDir $HOME/Hobby/voxel-world/artifacts/change/before/apps/testbed -AfterExeDir build/release/apps/testbed -Scenes terrain:parked -Metrics frame.p50,frame.p99 -OutDir $HOME/Hobby/voxel-world/artifacts/change/measure-1
```

Умолчания: 6000 измеренных кадров, 1500 кадров внутреннего прогрева, один отдельный
отброшенный запуск каждой сборки, три пары AB/BA/AB. `-Frames`, `-Warmup`, `-Pairs`,
`-Discard` меняют размеры; measure требует минимум три пары и положительный прогрев.
Кадры внутреннего прогрева не попадают в bench-series; discard отчёты сохраняются,
но comparator их отвергает. Блоки «все A, потом все B» не используются.

`-Scenes` и `-Metrics` принимают PowerShell массив или строку через запятую.
`-Extra` — одинаковые аргументы нагрузки обеим сборкам (PowerShell массив при
вызове из PowerShell). Управляемые runner ключи, trace, shot и диагностические
verify/stats запрещены; они нужны отдельной диагностической серии.
`-Readiness settled` проверяет нулевые очереди во всём измеренном CSV.
Для намеренного стриминга/правок выбери `active`, задай workload и проверь очереди
как часть нагрузки; этот режим не является обходом плохого установившегося кадра.

Для terrain, animated-crowd и physics-pile известны ключи workload.
Другим сценам передавай `-WorkloadPaths` — стабильные JSON пути конфигурации и
фактически созданного содержимого, например `standing-lights.emitters` после
проверки текущей схемы отчёта. Отсутствующее поле — ошибка сопоставимости;
не подбирай ключи только ради зелёного результата. Если изменение намеренно
меняет число квадов/камеру/нагрузку, обычный comparator не подтверждает эффект:
сначала нужен отдельный эквивалентный контроль и явно описанное исключение.

## Политика результата

- `-Policy regression` — не ухудшить выбранные стадии сверх порога.
- `-Policy optimization -Target physics.p50 -ImprovementPercent 5` — дополнительно
  доказать снижение целевой медианы минимум на 5%.
- `-Policy feature -Budgets @{ 'physics.p50' = 20; 'frame.p99' = 5 }` — бюджет
  роста в процентах для каждой выбранной метрики. Hashtable передаётся при вызове
  скрипта из PowerShell, не текстом после `pwsh -File`. Без бюджета нет приёмки.

Сравнение уже снятых отчётов, в порядке номеров пар:

```powershell
& .agents/skills/render-bench/scripts/compare.ps1 -Before @('/external/run/terrain-parked-pair1-A.json','/external/run/terrain-parked-pair2-A.json','/external/run/terrain-parked-pair3-A.json') -After @('/external/run/terrain-parked-pair1-B.json','/external/run/terrain-parked-pair2-B.json','/external/run/terrain-parked-pair3-B.json') -Metrics physics.p50 -ExpectedPairs 3 -OutFile /external/run/comparison.json
```

Скрипт завершает процесс PowerShell своим кодом; для последовательного workflow
вызывай в отдельном `pwsh -File`, либо дочерним `pwsh -Command` с явным
`exit $LASTEXITCODE`. Runner делает это сам.

| Код | Значение |
|---|---|
| 0 | Сопоставимо и политика выполнена; у smoke только валидность данных |
| 1 | Рост выбранной метрики сверх бюджета |
| 2 | Несопоставимость: metadata, workload, камера, отсутствующая метрика/поле |
| 3 | Ошибка инструмента, чтения/JSON либо выполнения testbed |
| 4 | Доказательства недостаточны: шум, нет улучшения или бюджета функции |

Ненулевой запуск testbed, timeout, пропавший файл и изменение exe во время серии
останавливают runner; сырые результаты сохраняются. Каталог выхода должен быть
пустым и находиться вне репозитория. Все файлы запусков, включая discard, сохраняются.

Для запуска fixtures нужны PowerShell и Python 3. Приложение и GPU не используются.

```powershell
pwsh -NoProfile -File .agents/skills/render-bench/scripts/fixtures.ps1 -OutDir $HOME/Hobby/voxel-world/artifacts/render-bench/fixtures-1
```
