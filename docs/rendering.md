# Рендер

Документ перенесён: [открыть полный текст](architecture/rendering.md). Старые заголовки сохранены для ссылок.

## Квад

[Подробнее](architecture/rendering.md#квад).

### Таблица материалов

[Подробнее](architecture/rendering.md#таблица-материалов).

### Ключ слияния

[Подробнее](architecture/rendering.md#ключ-слияния).

### Качание листвы

[Подробнее](architecture/rendering.md#качание-листвы).

### Открытое небо — это не отсутствие данных

[Подробнее](architecture/rendering.md#открытое-небо--это-не-отсутствие-данных).

### Выборки на ребре чанка

[Подробнее](architecture/rendering.md#выборки-на-ребре-чанка).

### Срезы соседей переживают пересборку

[Подробнее](architecture/rendering.md#срезы-соседей-переживают-пересборку).

### Индексы и команды отрисовки

[Подробнее](architecture/rendering.md#индексы-и-команды-отрисовки).

### Флаги видимости

[Подробнее](architecture/rendering.md#флаги-видимости).

### Кольца расстояния

[Подробнее](architecture/rendering.md#кольца-расстояния).

### Отсев по заслонам

[Подробнее](architecture/rendering.md#отсев-по-заслонам).

#### Прибор корректности

[Подробнее](architecture/rendering.md#прибор-корректности).

### Тесные коробки

[Подробнее](architecture/rendering.md#тесные-коробки).

### Строки вдоль Z

[Подробнее](architecture/rendering.md#строки-вдоль-z).

## Сглаживание

[Подробнее](architecture/rendering.md#сглаживание).

### `centroid` обязателен

[Подробнее](architecture/rendering.md#centroid-обязателен).

### Проход

[Подробнее](architecture/rendering.md#проход).

## Кадр в HDR

[Подробнее](architecture/rendering.md#кадр-в-hdr).

### Что светится

[Подробнее](architecture/rendering.md#что-светится).

### Цена

[Подробнее](architecture/rendering.md#цена).

## Спрайты

[Подробнее](architecture/rendering.md#спрайты).

## Режим показа

[Подробнее](architecture/rendering.md#режим-показа).

## Окно до первого кадра

[Подробнее](architecture/rendering.md#окно-до-первого-кадра).

## Витрина

[Подробнее](architecture/rendering.md#витрина).

## Частицы

[Подробнее](architecture/rendering.md#частицы).

## Занятость на GPU

[Подробнее](architecture/rendering.md#занятость-на-gpu).

### Раскладка

[Подробнее](architecture/rendering.md#раскладка).

### Что известно, а что нет

[Подробнее](architecture/rendering.md#что-известно-а-что-нет).

### Откуда берутся биты

[Подробнее](architecture/rendering.md#откуда-берутся-биты).

### Обход луча

[Подробнее](architecture/rendering.md#обход-луча).

### Вид занятости

[Подробнее](architecture/rendering.md#вид-занятости).

## Счёт вызовов

[Подробнее](architecture/rendering.md#счёт-вызовов).

## Приборы кадра

[Подробнее](architecture/rendering.md#приборы-кадра).

## Затенение углов во фрагменте

[Подробнее](architecture/rendering.md#затенение-углов-во-фрагменте).

### Объёмы моделей

[Подробнее](architecture/rendering.md#объёмы-моделей).

### Вспышка инстанса

[Подробнее](architecture/rendering.md#вспышка-инстанса).

### Сверка

[Подробнее](architecture/rendering.md#сверка).

## Проекция камеры

[Подробнее](architecture/rendering.md#проекция-камеры).

## Кластерный свет

[Подробнее](architecture/rendering.md#кластерный-свет).

### Сетка

[Подробнее](architecture/rendering.md#сетка).

### Форма

[Подробнее](architecture/rendering.md#форма).

### Эталон и шейдер

[Подробнее](architecture/rendering.md#эталон-и-шейдер).

### Счётчики и списки

[Подробнее](architecture/rendering.md#счётчики-и-списки).

### Диспатч

[Подробнее](architecture/rendering.md#диспатч).

### Буфер источников

[Подробнее](architecture/rendering.md#буфер-источников).

## Кадры в полёте

[Подробнее](architecture/rendering.md#кадры-в-полёте).

### Почему командный буфер — по кадру, а не по образу

[Подробнее](architecture/rendering.md#почему-командный-буфер--по-кадру-а-не-по-образу).

### Дескрипторные наборы `combined_buffer`

[Подробнее](architecture/rendering.md#дескрипторные-наборы-combined_buffer).

### Списание

[Подробнее](architecture/rendering.md#списание).

### Порядок разрушения

[Подробнее](architecture/rendering.md#порядок-разрушения).

### Staging

[Подробнее](architecture/rendering.md#staging).

### Заливка трансформов

[Подробнее](architecture/rendering.md#заливка-трансформов).

### Инстансы меша

[Подробнее](architecture/rendering.md#инстансы-меша).

### Блоки видеопамяти

[Подробнее](architecture/rendering.md#блоки-видеопамяти).

### Бюджет заливки во времени

[Подробнее](architecture/rendering.md#бюджет-заливки-во-времени).

### Пул мешей — передаточный буфер, а не кеш

[Подробнее](architecture/rendering.md#пул-мешей--передаточный-буфер-а-не-кеш).

### Ожидающие меши

[Подробнее](architecture/rendering.md#ожидающие-меши).

### Копия меша на CPU

[Подробнее](architecture/rendering.md#копия-меша-на-cpu).

### Снимок данных чанка для задачи мешинга

[Подробнее](architecture/rendering.md#снимок-данных-чанка-для-задачи-мешинга).

## Каскадные тени

[Подробнее](architecture/rendering.md#каскадные-тени).

## Ключ инстанса

[Подробнее](architecture/rendering.md#ключ-инстанса).

## Трава

[Подробнее](architecture/rendering.md#трава).

## Ветер

[Подробнее](architecture/rendering.md#ветер).
