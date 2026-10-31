# P0: каталог взаимодействий и запись коллайдеров

Спецификация для P1/P9 из [плана реализации](../plans/spatial-implementation.md).
Основание — [принятая архитектура](../plans/spatial-interactions.md).
Каталог schema_version 1 реализован в [P1](spatial-p1.md); plainvox 5.0 ниже
остаётся контрактом будущего reader P9. Штатные
`assets/data/layers.json`, `.vox` и writer сейчас не меняются: до P12 действует
прежний формат `.vox` 4.3. Примеры ниже не созданы в `assets/` и не исполнялись.

## Граница модулей

`vw.asset` разбирает plainvox в нейтральные `vox_prefab_data/vox_tag`: имена,
числа и свойства файла. Он не импортирует world/ECS или physics ради проверки
профилей. Каталог, resolution профиля, описание коллайдеров и preflight сцены
принадлежат `vw.world`. `vw.physics` получает только числовые категории,
скомпилированные masks, режимы и геометрию; JSON, имена профилей, сущности ECS
и файловые ссылки в physics не передаются.

В P0 перечисляются исходные файлы/партиции будущего изменения. Приведённые
здесь имена полей файла не означают создание новых C++-типов сверх утверждённого
словаря. Форма первого среза — `oriented_box`; `body_id`, `collider_id`,
`field_id` и `collider_description_id` никогда не записываются как runtime handles.

## Каталог `layers.json`: schema_version 1

Корень — JSON object ровно с `schema_version`, `layers`, `profiles`.
Неизвестные поля, повтор одного JSON key и неверные JSON-типы отклоняются.
`schema_version` — integer `1`; boolean, string `"1"`, дробное `1.0` и другое
значение не являются этой версией. JSON comments не допускаются.

`layers` — массив от 1 до 32 различных строк. Допустимое имя:
`[a-z][a-z0-9_]*`, от 1 до 63 ASCII-байт; регистр значим, пробелов нет.
`terrain` присутствует ровно один раз, занимает любое место в массиве и
считается в лимите 32. Его назначение — единственный стриминговый field provider
первого среза. Collider не может получить категорию `terrain`; никакой другой
слой не получает назначение поля по имени или порядку. Внутренний номер бита
определяется порядком `layers`, но не становится файловым или публичным ID.

`profiles` — object `имя профиля → полный профиль`; имя удовлетворяет тому же
правилу. Пустой object допустим для пустого мира. Порядок профилей не влияет
на смысл. Профили не наследуют друг друга и не ссылаются на другие профили.

Полный профиль содержит ровно следующие поля, все обязательны:

| Поле | Значение |
|---|---|
| `category` | Одно имя из `layers`. |
| `block_mask` | Массив различных имён из `layers`, в том числе пустой. |
| `overlap_mask` | Такой же массив; не пересекается с `block_mask`. |
| `mode` | `disabled`, `queries`, `physics` или `both`. |
| `overlap_events` | JSON boolean: подписка на enter/stay/exit. |
| `contact_events` | JSON boolean: подписка на физические контакты. |

Пропущенное поле полного профиля — ошибка, а не скрытый engine default.
Неуказанные в обеих masks категории имеют реакцию ignore. `mode` определяет
участие независимо от masks: `queries` — query/tracker, `physics` — solver,
`both` — оба пути, `disabled` — ни один. Sensor выражается профилем с queries
и overlap-реакциями; особого типа движения или обязательной категории sensor нет.

`overlap_events: true` допустим только для `queries/both`;
`contact_events: true` — только для `physics/both`. Для `disabled` оба false.
Все конфликты проверяются и после overrides. Подписка не меняет pair-policy:
tracker рассматривает обе query-enabled стороны, а уведомляет подписанные.

Профиль с `category: terrain` предназначен только полю или виртуальному
query-source поля, не collider. Его masks и mode настраиваются обычным способом;
нет принудительного block. Несколько таких профилей в каталоге допустимы,
но world конфигурирует один профиль активного поля. Назначение профиля полю
передаётся явно в конфигурации world, не выбирается по имени профиля и не
дублируется ключом `field_profile` внутри каталога.

### Полный пример каталога

```json
{
  "schema_version": 1,
  "layers": ["actor", "terrain", "obstacle", "trigger", "camera"],
  "profiles": {
    "actor": {
      "category": "actor",
      "block_mask": ["actor", "terrain", "obstacle"],
      "overlap_mask": ["trigger"],
      "mode": "both",
      "overlap_events": false,
      "contact_events": true
    },
    "wall": {
      "category": "obstacle",
      "block_mask": ["actor", "camera"],
      "overlap_mask": [],
      "mode": "both",
      "overlap_events": false,
      "contact_events": false
    },
    "zone": {
      "category": "trigger",
      "block_mask": [],
      "overlap_mask": ["actor"],
      "mode": "queries",
      "overlap_events": true,
      "contact_events": false
    },
    "ground": {
      "category": "terrain",
      "block_mask": ["actor", "camera"],
      "overlap_mask": [],
      "mode": "both",
      "overlap_events": false,
      "contact_events": false
    },
    "camera": {
      "category": "camera",
      "block_mask": ["terrain", "obstacle"],
      "overlap_mask": [],
      "mode": "queries",
      "overlap_events": false,
      "contact_events": false
    }
  }
}
```

Actor/wall дают block, actor/zone — overlap без импульса, actor/ground — block.
Камера использует виртуальный source profile в directed query; query-only mode
не препятствует нахождению block-реакции, но не включает камеру в solver.

Минимальный валидный каталог: `{"schema_version":1,"layers":["terrain"],"profiles":{}}`.
Он позволяет создать пустой headless-мир; контент и поле требуют явно
существующего профиля. Ошибка загрузки проектного каталога не заменяется этим
минимальным каталогом автоматически.

## Overrides и каноническая запись

Collider хранит обязательное имя профиля и отдельно набор явно заданных
overrides тех же шести полей. Отсутствующий override наследует значение профиля;
пустая mask заменяет унаследованную mask пустой. Masks заменяются целиком, не
объединяются. `false` — явный override boolean, не отсутствие override.
Сброс override удаляет его, не записывает текущее effective value.

Неизвестный профиль — ошибка даже при полном наборе overrides. Сначала
проверяется профиль, затем применяются overrides, затем проверяется весь
effective filter. В частности, override одной mask не может незаметно создать
пересечение с оставшейся унаследованной mask. Категория effective collider
не может стать `terrain`. Runtime enable/damage-query не меняет authored values.

Writer сохраняет явный override даже при совпадении со значением профиля:
пользователь мог намеренно закрепить значение. Унаследованные поля не пишет.
Для стабильного diff имена в masks сортируются лексикографически, профили
в JSON записываются по имени, а порядок `layers` сохраняется явно. Порядок
collider-тегов сохраняется как authored presentation order; перестановка не
меняет local keys. Float writer использует roundtrip-точность `float32`,
независимую от locale; отрицательный ноль канонизируется в `0`.

## Plainvox 5.0

Используется существующая трёхуровневая грамматика plainvox, не JSON внутри
`.vox`: нулевой отступ — root/entity/rig/fsm, одна настоящая tab — компонент,
две tabs — свойство последнего компонента. Для новых body/collider-тегов
глубже двух tabs запрещено. Примеры ниже содержат настоящие tabs.
Текущий транспорт реализован в `serial/serial.cpp` и `serial/text_format.cppm`.
Транспорт сам по себе ещё не проверяет эту новую schema.

Writer ставит первой непустой строкой `# Vox File Version 5.0`; штатный
новый reader требует заголовок `# Vox File Version 5.<minor>`. Повтор/противоречащий заголовок —
ошибка. Более новый minor major 5 сохраняет общее правило версии проекта,
но неизвестное collision-поле не пропускается: это неподдержанная schema,
нужен reader, понимающий её. Прежние major и headerless доступны только importer.

Обычные transform/model/parent/rig/fsm/socket/variant-теги сохраняют прежний
синтаксис. Углы `transform` и `rot` — радианы, как в текущих `.vox`;
MCP `rotation_degrees` переводится на границе API, а не попадает в файл напрямую.
Числа должны потребляться полностью: лишние токены, NaN и Inf — ошибка geometry.

### Тег body

На узел не более одного `body` без значения. Его свойства:

| Свойство | Требование |
|---|---|
| `next_key` | Обязательное десятичное unsigned 64-bit integer от 1 до 18446744073709551615. |
| `simulation` | Опциональный local key collider того же authored узла. |

Узел с collider-тегами обязан иметь body-тег; body собирается в описание того
же узла, не создаёт второй ECS-компонент движения. Узел без body/collider —
валидная декорация. Пустое описание `body` с `next_key 1` допустимо; оно не
создаёт solver-body без геометрии. Вид движения fixed/driven/loose/walker
задаётся существующим motion-конфигурированием, не выводится из профиля.

Для loose/walker `simulation` обязателен, указывает на enabled collider с
mode `physics/both` того же body. Дополнительные collider таких тел должны
иметь mode `queries/disabled`; несколько physical colliders отклоняются до
изменения мира. Для fixed/driven селектор simulation необязателен и не сужает
набор физических коллайдеров: все physics-enabled colliders могут участвовать
в разрешении движения. Если селектор задан, его ссылка всё равно валидируется
и сохраняется: редактор должен открывать описание ходока без запуска его движения.
Когда движение назначает игра после instantiate, она передаёт выбор simulation
в той же транзакции; временно невалидная конфигурация не публикуется.

Пустой effective `block_mask` не делает simulation collider ошибочным: тело
может игнорировать все категории и сохранять гравитацию. При нулевой mask
не создаётся скрытый terrain-contact. Проверяется физическое участие collider,
а не обязательное наличие текущего block-партнёра.

### Тег collider

`collider <key>`: `<key>` — десятичное unsigned 64-bit integer от 1 до
18446744073709551614, без знака и ведущих нулей. Это устойчивый authored local
key, не имя и не runtime collider_id. Ключ уникален среди colliders одного
узла; в разных узлах/экземплярах одинаковые local keys допустимы.

Обязательные свойства и разрешённые значения:

| Свойство | Требование |
|---|---|
| `name` | Редактируемая подпись: `[a-zA-Z_][a-zA-Z0-9_.-]*`, 1–63 байта; уникальна на узле. |
| `geometry` | `box` или `model_bounds`. |
| `profile` | Одно известное имя профиля. |
| `pos` | Три конечных float32; центр box в локальных единицах узла. |
| `rot` | Три конечных float32, Euler в радианах. |
| `size` | Три конечных положительных float32; обязательно только для `box`. |

У `model_bounds` pos/rot должны быть `0 0 0`, size отсутствует. Это явное
правило получить полный прямоугольный объём модели того же узла: локальные
границы `[0,size]` модели через `world_matrix * translate(-pivot)`, без поиска
занятых вокселей, произвольной подрезки и без GPU mesh bounds. Размеры больше
нуля; ссылка на модель и геометрия должны быть разрешимы до регистрации.
Scale уже содержится в transform; дополнительный global/grid voxel scale здесь
не применяется. Изменение модели инвалидирует вычисленную OBB, сохраняя collider identity.
Если нужны иные локальные offsets/вращение/размеры, записывается явный `box`.

Collider со своей `box` допускается без model. Для модели-декорации missing
model остаётся прежним tolerant-сценарием; для `model_bounds` missing source —
ошибка, так как требуемую геометрию нельзя восстановить.

Опциональные свойства overrides:

| Свойство | Синтаксис значения |
|---|---|
| `override_category` | Одно имя категории. |
| `override_block_mask` | Ноль или больше имён через один пробел. |
| `override_overlap_mask` | Ноль или больше имён через один пробел. |
| `override_mode` | `disabled`, `queries`, `physics`, `both`. |
| `override_overlap_events` | Ровно `true` или `false`. |
| `override_contact_events` | Ровно `true` или `false`. |

Строка `override_block_mask` без значения означает явную пустую mask.
Отсутствие строки — наследование. `layers`, `flags`, неизвестное свойство,
повтор любого свойства, нулевой/повторный key — ошибка нового collider codec.
Неизвестные нейтральные component tags сохраняют прежний roundtrip-контракт;
строгая collision-валидация не разрешает им менять смысл body/collider.

Мировая OBB получается из локальной геометрии и полной иерархической матрицы.
Нулевой масштаб и shear отклоняются до регистрации; конечные signed scales
допускаются только при сохранении представимости результата точной OBB.
Порог проверки ортогональности и numeric tolerances закрепляются в геометрическом
срезе P0/P4, а не скрыто подбираются парсером файла.

### Валидный автономный префаб

Пример использует каталог выше и не требует файлов моделей/анимаций.
Root — неподвижное препятствие без модели; дочерний query-only collider — зона.
В текущем проекте этот пример ещё не исполняется новым codec.

```text
# Vox File Version 5.0
root root
entity root
	transform 0 0 0	0 0 0	1 1 1
	body
		next_key 3
	collider 1
		name wall
		geometry box
		profile wall
		pos 0 5 0
		rot 0 0 0
		size 2 10 20
		override_block_mask actor camera
entity zone
	parent root
	transform 0 0 0	0 0 0	1 1 1
	body
		next_key 2
	collider 1
		name near_wall
		geometry box
		profile zone
		pos 0 5 0
		rot 0 0 0
		size 12 10 24
```

Root next_key `3` законен при единственном key `1`: key `2` мог быть удалён.
Пример actor loose/walker использует body `simulation 1` и collider `profile actor`;
обычная gameplay-установка задаёт движение. Отсутствие `simulation` у loose/walker
не заменяется выбором первой коробки. У fixed/driven селектор не включает
динамику и не отключает остальные physical colliders; нейтральный prefab может получить motion
и селектор атомарно при spawn, поэтому context-free parse не решает вид движения.

## Local keys, COW и история

`next_key` строго больше любого когда-либо выданного ключа узла и не уменьшается
после delete/undo/reorder. Создание collider берёт next_key и увеличивает его;
максимальное значение — признак исчерпания, новые добавления отклоняются без
переполнения. Значение меньше либо равное существующему key — ошибка файла.
Сохранённый high watermark предотвращает повторную выдачу удалённого ключа после
перезапуска. Reader не может доказать историю внешне отредактированного файла,
но инструменты проекта обязаны сохранять этот инвариант.

Описание неизменяемо. Правка одного экземпляра делает COW; другие экземпляры не
меняются. Подпись name и presentation order можно менять без смены key.
Активная runtime-привязка сопоставляется по
`(world instance, entity.index, entity.generation, local key)`.
Смена description/revision сама по себе не пересоздаёт runtime collider.
Удаление заканчивает пары и освобождает runtime ID; undo/re-add того же authored
key выдаёт новую runtime generation. Восстановление старого snapshot не понижает
high watermark: операции берут максимум текущего и сохраняемого next_key.
Descriptions удерживаются компонентами и undo/redo; raw pointers и runtime IDs
история не сохраняет. Дублирование на другой entity может разделить описание:
Полные entity handles разных экземпляров обеспечивают разные runtime identities,
даже если их значения generation совпадают.

## Невалидные fixtures и диагностика

Все примеры этого раздела — замены частей валидных примеров выше. Отклоняются
до изменения мира, документа, undo или dirty-state.

| Вход | Ожидаемое место и причина ошибки |
|---|---|
| `{"schema_version":1,"layers":["actor"],"profiles":{}}` | `$.layers`: нет reserved terrain. |
| `{"schema_version":1,"layers":["terrain","terrain"],"profiles":{}}` | `$.layers[1]`: дубликат категории. |
| `{"schema_version":1,"schema_version":1,"layers":["terrain"],"profiles":{}}` | `$.schema_version`: duplicate JSON key. |
| В actor `"block_mask":["terrain"],"overlap_mask":["terrain"]` | `$.profiles.actor.overlap_mask[0]`: конфликт с block_mask. |
| В actor `"block_mask":["missing"]` | `$.profiles.actor.block_mask[0]`: неизвестная категория. |
| У actor отсутствует `mode` | `$.profiles.actor.mode`: обязательное поле. |
| У zone `"mode":"physics","overlap_events":true` | `$.profiles.zone.overlap_events`: несовместимая подписка. |
| `profile missing` | `prefabs/example.vox:entity=root/collider=1/profile`: неизвестный профиль. |
| `override_category terrain` у box | `.../override_category`: категория поля не разрешена collider. |
| Повтор строки `size 2 10 20` у того же collider | `.../size`: duplicate property. |
| Второй `collider 1` на root | `entity=root/collider=1`: duplicate local key. |
| `next_key 1` при `collider 1` | `entity=root/body/next_key`: key watermark не больше живого key. |
| `size 0 10 20`, `size nan 10 20` либо четыре числа | `.../size`: размер должен быть конечной положительной тройкой. |
| `geometry model_bounds` при отсутствии model | `.../geometry`: источник геометрии не разрешён. |
| `simulation 7` при отсутствии key 7 | `entity=root/body/simulation`: ссылка вне текущего body. |
| Simulation с profile zone | `.../simulation`: queries-only collider не участвует в физике. |
| `.vox` 4.3 либо файл без заголовка в штатном новом reader | Ошибка версии, до world instantiate. |

Ошибка содержит путь файла, entity name, collider key/property или JSON path;
дополнительно — строку исходного текста, если транспорт её сохраняет.
Неизвестное имя не превращается в нулевой бит, warning+fallback не применяется.
Отказ формата отличается от отсутствия hit и от неполного query-result.

## Импорт 4.3 и headerless

Importer — отдельный явный путь, не ветка штатного reader. Штатный cutover P12
переключает writer, reader и assets вместе. До этого importer принимает 4.x,
которые поддерживались текущим parser, и headerless legacy в явно выбранном
режиме старой schema. Другие major не объявляются автоматически совместимыми;
для них нужен отдельный явный преобразователь. Headerless не угадывается по
первой похожей collider-строке в штатном reader.

Importer получает старый файл и явную карту миграции P0: `asset path + node +
old collider name → profile/overrides/geometry/body role`. Нельзя универсально
заменить hitbox/hurtbox одним слоем: shield уже имеет оба, а новые colliders
имеют одну категорию. Если mapping неоднозначен или отсутствует, импорт
останавливается с отчётом, не выбирает физическую роль по первому solid.

Legacy tag `hitbox` и flags `solid/takes_hits/deals_hits` понимает только
importer. Он сохраняет размеры, положение/вращение, имена, иерархию, sockets,
rig/FSM, variants и refs. В пределах узла прежние различные имена коробок
сортируются лексикографически и получают keys `1..N`, next_key `N+1`;
presentation order остаётся прежним. Дубли прежних имён — неоднозначность,
а не разрешение молча потерять одну коробку. Два одинаковых импорта дают
одинаковый текст и отчёт независимо от порядка открытия файлов.

Сгенерированные прежним game-кодом body/limb/weapon colliders, отсутствующие
в `.vox`, переводятся в карте producer/consumer отдельно: importer файлов не
придумывает недостающие игровые формы. Он не переносит runtime overrides,
скорости, сон, subscriptions курсоров или runtime IDs в authored asset.

Dry-run пишет только в `out/` и проверяет каждый результат новым reader,
world preflight и каталогом staging. Отчёт перечисляет каждый source/target,
профиль, overrides, role, key mapping и unresolved cases. `.voxm/.voxa/.voxf`
не переписываются, если их формат и смысл не затронуты. До P12 запрещено
подменять source `.vox` новым major; после проверки cutover выполняется одним
согласованным срезом с новой schema и обновлением test fixtures.

## Bootstrap, staging и транзакции

1. Прочитать каталог полностью, проверить schema и profiles, скомпилировать
   имена в masks; не создавать ещё entities/body/colliders. Ошибка прекращает
   загрузку проекта. Минимальный headless-каталог выбирается явно, не как fallback.
2. Создать/configure world с готовым каталогом до системных потребителей,
   game-layer bindings и content. Явная конфигурация поля содержит профиль
   с category terrain; отсутствие активного поля допустимо. Каталог неизменяем
   до уничтожения world. Masks между разными каталогами не копируются.
3. До P12 штатный bootstrap/reader/writer остаются 4.3; новые выбираются явно
   для staging file service и тестовой editor-сессии. Различаются и каталог,
   и reader/writer, а не только asset root. Новый default не включается
   раньше готовности всех consumers.
4. Preflight всего нового subtree проверяет hierarchy, collision tags, keys,
   profile refs, derived geometry, конечность transforms и motion restrictions.
   Для вложенных загружаемых `.vox` используются тот же каталог/режим и защита
   от циклов ссылок. Неактивные variant candidates проверяются как ссылки
   и импортируются в dry-run набора файлов; полная их инстанциация не требуется.
5. Подготовить новое содержимое без публикации callbacks/physics/events.
   После успешной подготовки в безопасной структурной точке выполнить swap;
   только тогда удалить прежнее содержимое. При ошибке освободить staging,
   оставив прежние entities, bindings, document, selection, undo/redo,
   dirty-state и observable resources/caches неизменными. Каталог не пополняется.

Гарантия действует для deserialize, прямого instantiate, editor open, variant
replacement и вложенной инстанциации. В нынешнем `file_service::open` reset
стоит до instantiate, а в `put_variant` clear_content стоит до instantiate;
их нельзя сохранить как ранний разрушительный шаг. Ошибки нового codec
должны доходить до вызывающего кода вместо нынешних void callbacks.

Обычная authored-правка проходит общую service-валидацию UI/MCP. COW snapshot
и новый simulation selection подготавливаются вместе; операция получает undo
только после успешного применения целого изменения. Несколько последовательно
успешных внутренних подшагов с последующим fail не являются одной транзакцией.
Создание/открытие с неверным каталогом не начинает truncation/запись документов.
Проверка всех полей выполняется до сохранения; writer не снимает dirty-state
при неуспешной записи. Атомарность набора файлов для полного asset-save сверх
этого среза не заявляется реализованной.

## Безопасные точки мутации

Структурные операции регистрации, удаления, COW-reconcile и смены фильтра
применяются до начала query/solver обхода или после завершения всей текущей
пачки. Numeric dense indices и scratch действуют только внутри такой пачки;
через границу сохраняются generational handles. Вызовы callbacks, меняющие
ECS/description store посреди query, запрещены. Новые события публикуются после
фиксации изменения; rollback не оставляет enter/exit или частичные контакты.
Изменение geometry/filter инвалидирует контакты, опору и warm-start по revision,
а не по совпадению указателя description. Не требуется пересоздать все ID.

Для MCP mutation-тестов используется отдельная сборка Sculptor с
`VW_SCULPTOR_ASSET_ROOT`, указывающим на временный набор, и отдельный порт.
До первой мутации и cleanup клиент сравнивает нормализованный
`editor_state.asset_root` с ожидаемым временным root. Несовпадение прекращает
сценарий. Проверяются все зависимости fixtures и отсутствие изменений в
repository `assets/` после теста. Working editor и текущий пользовательский
документ не используются. `mcp_smoke.py --scenario` сам по себе не доказывает
изоляцию; ему нужна эта дополнительная проверка root.

## Целевые проверки P1/P9/P10

Эти проверки запланированы, не запускались при создании спецификации.

| База | Новые наблюдаемые случаи |
|---|---|
| `tests/world/collider.test.cpp` | Полная schema_version 1; terrain не первый; 32/33 включая terrain; duplicate JSON keys; неизвестные категории/профили; конфликт масок после override; false/empty против inheritance. |
| `tests/asset/serial.test.cpp` | Настоящие tabs и body/collider tags в `vox_tag`; обязательная шапка 5.0; old-major/headerless rejection; сохранение empty override; importer-only legacy; отсутствие runtime IDs в writer. |
| `tests/world/scene_serial.test.cpp` | Profile+overrides+keys+next_key+simulation roundtrip; model-free box; decoration missing model против missing model_bounds; malformed geometry; атомарный отказ прямого instantiate. |
| `tests/world/variant.test.cpp`, `variant_subtree.test.cpp` | Неверный profile/key в новом subtree сохраняет старый variant/selection/description/runtime IDs; вложенная ошибка и циклический prefab reference не дают частичной замены. |
| Новые operation/service seams Sculptor | COW не меняет другой экземпляр; rename/reorder сохраняют ID; delete+undo даёт новую generation; next_key не уменьшается; ошибки не меняют document/undo/dirty-state. Имя test target фиксируется в P0. |
| Изолированный `tools/mcp_smoke.py` | UI/MCP одинаково видят effective и explicit; сброс overrides; duplicate/save/open/undo; wrong-root guard отказывает до первой правки; read/write нового major выбирается явно в staging. |
| Dry-run importer в `out/` | Полный набор `.vox`, детерминированные keys и mapping; shield с двумя legacy layers не раздваивает геометрию; runtime-generated формы учтены отдельно; источники не изменены. |

Результат спецификации подтверждается review документа, не успешной сборкой
несуществующего reader. После реализации проверки выполняются по
`project-tests`/`cmake-build`, а stateful MCP — по `sculptor-mcp` в безопасной
сессии; ручная приёмка нового UI остаётся отдельным этапом.
