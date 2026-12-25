# Toolchain и условные проверки CI

Эта справка нужна при изменении compiler/CMake/CI или разборе соответствующей
ошибки. Обычная локальная правка не требует воспроизведения всех CI jobs.
Актуальные версии и команды читай в `.github/workflows/` и `cmake/`.

## Ninja и import std

Используй Ninja. На Windows запускай инструменты с vcvars64; VCToolsInstallDir
нужен в том числе для MS STL std.ixx. Clang на Windows используется через clang++,
не clang-cl: CMake module scanning зависит от поддерживаемого frontend.
На Linux используется Clang/libc++; Windows runner туда не переносится.

Корневой CMakeLists.txt содержит таблицу UUID CMAKE_EXPERIMENTAL_CXX_IMPORT_STD.
При обновлении CMake возьми значение из Help/dev/experimental.rst именно новой
версии и обнови подходящую ветвь. Ошибочный gate может проявляться как отсутствие
CXX_MODULE_STD support. Проверяй CMake из PATH и используемый IDE — они могут отличаться.
После смены toolchain нужен явно подготовленный новый cache или reconfigure.
Если сохранён отрицательный compiler detection, удалять следует только проверенный
CMakeFiles/<version> затронутой конфигурации, затем конфигурировать заново.
Не чисти рабочие конфигурации рекурсивно ради обычной incremental build.

## Warnings

`vw_set_warnings` ставит flags PRIVATE по CMAKE_CXX_COMPILER_FRONTEND_VARIANT.
MSVC получает `/W4 /permissive- /wd4324`, GNU frontend — `-Wall -Wextra` и проектные
дополнения. VW_WARNINGS_AS_ERRORS добавляет `/WX` или `-Werror`; CI использует ON.
Не убирай permissive- и не маскируй предупреждение системно ради одной правки.
C4324 о padding гасится flag, а GPU layout дополнительно проверяют static_assert.
Поддержка отдельных warning flags определяется через check_cxx_compiler_flag.
MSVC frontend получает `/utf-8` из корневого CMakeLists.txt: без него runner читает
исходники в системной кодировке, а локальная UTF-8 ACP это скрывает. Флаг идёт через
CMAKE_CXX_FLAGS, а не add_compile_options: иначе CMake до 4.4 собирает модуль std без
него, и импорт падает с C5050. GNU frontend получает `-ffp-contract=off`: Clang иначе
сворачивает `a*b+c` в FMA, и симуляция боя на Linux расходится с MSVC по порогам тестов.

## CI

`ci.yml` проверяет MSVC Debug/Release, headless, Linux и module lint на каждом `push`;
`analysis.yml` — sanitizers, fuzzing, coverage и Windows ASan только на `push` в `master`
и по `workflow_dispatch`; `release.yml` — пакеты. Версии VW_CMAKE_VERSION/VW_LLVM_VERSION согласуются между
workflow, которые ими пользуются. Образы runner фиксированы (`windows-2022`,
`ubuntu-24.04`), `-latest` не используется: смена образа — отдельная задача.
VW_LLVM_VERSION берётся из версий, которые apt.llvm.org выпускает для `noble`.
Не утверждай, что удалённый CI прочитан, если доступа к его логам нет;
локальный запуск — отдельное доказательство.
Для воспроизведения бери текущую команду job и сохраняй отдельный build directory.
Coverage перечисляет test targets: новая цель должна попасть и в список llvm-cov.

`ctest` во всех jobs идёт с `--parallel` (по числу ядер runner), поэтому тесты не
делят файлы, порты и каталоги. Файлы тест пишет только в собственный
`vw::testing::scratch_directory` (`vw_testing_scratch`); сокет слушает порт 0.

Зависимости vcpkg кешируются провайдером `files` в `VW_VCPKG_CACHE` через
`actions/cache`; ключ — вариант набора пакетов, образ runner и хеш манифеста.
Провайдер `x-gha` из vcpkg удалён и не работает.

Собственный код кешируется каталогом сборки целиком (`.github/actions/build-cache`):
объекты, BMI, `.ninja_log` и `.ninja_deps`. sccache и ccache не подходят: единицы с модулями
они не кешируют. Ключ — вариант джобы, образ runner, точная версия компилятора и коммит;
PR берёт последний кеш своей ветки или `master`, сохраняют кеш только `master` и ручной запуск.
Зависимости импорта Ninja знает через dyndep CMake, поэтому верность кеша держится на mtime:
`scripts/ci_source_times.py restore` ставит отслеживаемым файлам репозитория и checkout vcpkg
старое время, а файлам из `git diff` с коммитом кеша (`build/.vw-cache-commit`) — текущее.
Если коммита кеша нет или он недоступен, времена остаются от checkout, и сборка идёт целиком.
Debug в CI собирается без отладочной информации (`CMAKE_MSVC_DEBUG_INFORMATION_FORMAT`
пустой), иначе PDB раздувают кеш до 4 ГБ. Сборку без кеша запускает `workflow_dispatch`
с `cold_build`; холодно же каждый раз собирается и Analysis. Ключ с тем же коммитом
не перезаписывается, поэтому испорченный кеш сначала удаляют (`gh cache list`,
`gh cache delete <ключ>`), а затем запускают `cold_build`. Версию clang в ключ даёт dpkg
(`clang-23` и `libc++-23-dev`): ночные снимки apt.llvm.org делят одну точечную версию.

Тесты Debug идут двумя джобами одной сборки: `build (Debug, world)` гоняет метку `world`
(`world_tests` и фикстуру `prepare_worlds`), `build (Debug, rest)` — всё остальное (`-LE world`).
Прогон ограничен процессором runner, а `world_tests` ждут подготовленные миры; одна джоба
не укладывается в 5 минут. Кеш каталога сохраняет только часть `world`. Новый исполняемый
файл тестов без метки попадает в `rest`.

Тестовые exe не копируют DLL vcpkg сами (`VCPKG_APPLOCAL_DEPS` выключен в `tests/`):
их один раз кладёт цель `vw_test_runtime`, от которой зависят все exe каталога.
Catch2 находит кейсы при запуске CTest (`PRE_TEST`), а не после линковки. Параллельные
шаги после линковки в общем `tests/` роняли сборку Windows с «The process cannot access
the file because it is being used by another process».
Windows Release собирается почти вдвое дольше Debug из-за оптимизатора на 4 ядрах
runner; аномальных единиц трансляции нет (`/d2cgsummary`), `/Zc:inline` не ускоряет.

Linux toolchain требует согласованной libc++ у движка и зависимостей.
Overlay triplet — cmake/triplets/x64-linux-libcxx.cmake. CC/CXX из workflow задают
версионированный compiler; не подменяй штатный vcpkg Linux toolchain chainload-файлом,
теряя PIC, system name и flags. Для полного графического job нужен Vulkan SDK;
его установка и VULKAN_SDK задаются соответствующим workflow.
Не превращай исторические ошибки определённой STL/compiler версии в вечный запрет.
Missing imports и различия стандартной библиотеки проверяй по текущему compiler.

## Sanitizers и fuzzing

ASan/UBSan и TSan — разные конфигурации; TSan не совмещается с ASan.
Linux analysis jobs идут на Clang/libc++ без vcpkg. Для Windows ASan:

```text
cmake -S . -B build/asan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DVW_BUILD_APPS=OFF -DCMAKE_DISABLE_FIND_PACKAGE_Catch2=ON -DCMAKE_CXX_FLAGS_INIT=/fsanitize=address -DCMAKE_EXE_LINKER_FLAGS=/INCREMENTAL:NO -DCMAKE_TOOLCHAIN_FILE=C:/Users/lucius/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows
```

CXX_FLAGS_INIT сохраняет базовые MSVC flags, а Debug RTC1 несовместим с ASan.
Нужен неинкрементальный linker. Catch2 подбирается совместимым с ABI и инструментированием;
`find_package(... QUIET)` с FetchContent fallback нужен sanitizer/coverage jobs.
Поднимая версию Catch2, согласуй tests/CMakeLists.txt и vcpkg.json.

VW_BUILD_FUZZERS требует Clang и включает tests/fuzz независимо от обычных tests.
Инструментируй не только wrapper, но и библиотеки разборщиков через fuzzer-no-link.
Первый corpus directory должен быть временным writable каталогом; репозиторные
assets и tests/data передаются только как seed inputs. Иначе libFuzzer пишет в assets.
Linux libFuzzer может требовать явную libstdc++.so.6 рядом с libc++ движка;
Windows runtime linkage сверяй с LLVM runtime, а не угадывай по основному приложению.
Тестам генерации нужны явные readiness conditions, не задержки, зависящие от скорости машины.
