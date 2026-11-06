# Пакеты приложений

Читай только при изменении упаковки или подготовке выпуска.
Актуальный источник команд — `.github/workflows/release.yml`.

Sculptor собирается с VW_BUILD_TESTS=OFF и VW_SCULPTOR_ASSET_ROOT:STRING=.
Пакет содержит executable, shaders и assets; Windows также необходимые DLL.
Корень ассетов и включённое в пакет дерево меняются вместе: приложение пишет рядом
с собой, а не в исходный checkout машины сборки.

Linux tar.gz создаётся на Linux до upload-artifact, чтобы сохранить executable bit.
Windows пакет архивируется отдельно. Сам build/check runner не пакует, не ставит
и не публикует релиз; эти действия требуют соответствующей задачи пользователя.
