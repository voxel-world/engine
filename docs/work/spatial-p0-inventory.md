# P0: инвентаризация пространственных взаимодействий

Дата: 31.10.2026. Основа: рабочее дерево поверх `a118269a`, прочитанное при
подготовке P0. Это карта существующего поведения и точек миграции для
[плана реализации](../plans/spatial-implementation.md), а не описание внедрённой
[целевой архитектуры](../plans/spatial-interactions.md).

Сборки, тесты, бенчи и приложения при этой инвентаризации не запускались.
Ссылки вида `путь:строка` указывают на прочитанный исходник; номера относятся к
этой ревизии. Наличие теста ниже означает базу проверки, а не успешный прогон.
Инвентаризация охватывает production-источники `engine/`, `apps/` и authored
коллайдеры `assets/prefabs/`; синтетические конструкции тестов перечислены как
проверки, а не как ещё один runtime-источник игры.

## Слои и регистрация: исходное состояние

`engine/world/src/spatial/spatial.cppm:12` закрепляет биты terrain, fixture,
character, prop, solid; `spatial/layers.cpp:9` добавляет их в каждую таблицу.
`assets/data/layers.json:2` содержит только projectile, limb, hurtbox, hitbox.
`engine/game/src/layers/layers.cppm:13` получает их через ensure при установке
игры (`engine/game/src/game.cpp:15`). Именованных collision profiles, pair
responses и отдельной подписки сенсора в текущем коде нет.

`world` создаёт layer_table и системы до загрузки сцен
(`engine/world/src/world.cpp:18`). Arena загружает проектные имена в уже созданный
мир (`apps/arena/src/app/arena_app.cpp:35`), Sculptor делает то же из asset root
(`apps/sculptor/src/app/app.cpp:68`). Кодек префаба также делает auto-ensure
неизвестных имён (`engine/world/src/scene/scene_codecs.cpp:353`). Это точки
перехода P1 на готовый валидный каталог до регистрации контента.

Главный путь регистрации — `physics_system::sync_bodies_`
(`engine/world/src/systems/physics_system.cpp:428`). Он обходит
collider_component + transform, пропускает fixture, берёт первую solid-коробку
через body()/shape_of_ и создаёт одно основное runtime body/entity
(`physics_system.cpp:440`, `:723`). Режим определяется компонентами движения:
loose, walker, driven либо fixed (`:101`). Layer тела берётся из
spatial_component, а не из layer маски каждой коробки; passable обнуляет его
(`:95`). Обычная регистрация не индексирует все authored boxes.

## Карта источников геометрии

В колонке «миграция» указана роль; конкретный mapping P0 сохранён
в [общем отчёте](spatial-p0.md#карта-изменений-существующего-кода).
Старую masks нельзя
механически копировать: принадлежность, физическая роль и смысл hit/hurt сегодня
размещены в разных полях и системах.

| Источник и доказательство | Нынешняя геометрия / регистрация | Body owner / игровой owner | Маски и роль миграции |
|---|---|---|---|
| Общий `.vox` codec: `engine/world/src/scene/scene_codecs.cpp:372`; загрузчик `scene/scene_serial.cpp:283` | Каждая запись collider становится коробкой в компоненте; loader добавляет spatial каждому узлу. Только первая solid идёт основным body | Runtime owner кодирует entity index+generation (`physics_system.cpp:73`); игровой owner кодек не устанавливает | Поля имени/pos/rot/size/layers, legacy flags → слова слоёв (`scene_codecs.cpp:348`). collides_with/passable не проходят полный roundtrip. P9: profile/overrides и устойчивые authored keys |
| Корень бойца: `engine/game/src/humanoid/body.cpp:375` | Программная upright body 12×28×12, offset y=13.5; rigid body + walker gait | Корень fighter — body owner и игровой owner | character, default collides_with character/fixture. P4/P5: явно назначенный единственный simulation collider walker; не переносить смысл solid в категорию |
| Части бойца: `engine/game/src/spawn/fighter.cpp:45`, `:55`; `combat/strike.cpp:60` | Шесть hurtbox частей: torso/head/limbs. По умолчанию OBB полного model grid, с pivot/world matrix, не occupancy отдельных вокселей. body_push создаёт driven box каждой части (`combat/push.cpp:37`) | Runtime owner — entity части; hurtbox.owner — fighter; иерархия root→pose→part | Entity spatial character; driven box limb; hurtbox — игровая привязка. P4/P11: derived-model collider с owner/zone binding, сохранять различимость части |
| Кулаки: `assets/prefabs/p_humanoid.vox:33`, `:47`; `p_skeleton.vox:33`, `:47`; `engine/game/src/moves/unarmed.cpp:172` | Authored fist hitbox на кистях; dealing_box выбирает атакующую коробку, strike делает sampled pose sweep | Entity кисти; strike.owner — fighter | Hitbox у authored fist и model-derived принимающая геометрия кисти не обязаны совпадать. P4/P11: сверить local geometry/keys, не схлопывать разные коробки только по entity |
| Надетый меч: `engine/game/src/equipment/equipment.cpp:50`; `assets/prefabs/p_sword.vox:6`, `:11` | Blade/pommel authored hitbox; нет solid. strike.box_of выбирает текущую коробку; body_push вызывает drive_box на weapon slot 3 (`combat/push.cpp:50`) | Entity меча — runtime owner; strike.owner и иерархия ведут к fighter | Entity character, driven limb, authored hitbox. P4/P11: постоянное физическое присутствие оружия отдельно от damage window и выбора blade/pommel |
| Щит: `assets/prefabs/p_shield.vox:6`; `engine/game/src/moves/shield.cpp:15` | Одна authored plate с hurtbox и hitbox; принимающая authored геометрия плюс strike/drive путь. Подробный разбор ниже | Entity щита — runtime owner; hurtbox.owner и strike.owner — fighter | Не размножать один authored collider из-за двух игровых ролей; profile/маски должны сохранять приём стрел, блок и натиск |
| Остальное надетое: `engine/game/src/equipment/equipment.cpp:50`; `humanoid/body.cpp:437` | apply_node переносит authored boxes, если они есть; model-only вещи сами не становятся primary body без solid. pose/part получают spatial и при отсутствии collider | Узел предмета/части; игровая принадлежность через оборудование и иерархию | P2/P3: visual-only не требует collider. P0 importer должен классифицировать реальные boxes по данным, не по имени префаба |
| Выпавшая вещь: `engine/game/src/drops/ground.cpp:94` | Отдельный root с основной коробкой, размеры выведены из восьми углов повернутой shown модели; shown-child содержит модель и её authored tags. set_body root (`:160`), make_loose (`:166`) | Body owner — dropped root; предмет не продолжает физическое владение прежнего бойца; shown — дочерний узел | Root/shown prop, collides_with prop/fixture/character/limb. P4: одна simulation-форма loose; authored hitbox бывшего оружия в shown-child не регистрировать вторым независимым loose телом |
| Стрела в полёте: `engine/game/src/combat/projectile.cpp:144` | Программное движение projectile_component; model и необязательные boxes из prefab. Head hitbox применяется ray+sweep, но без solid не становится primary rigid body | Entity стрелы; projectile.owner — стрелок, не body owner цели | Projectile entity layer; head hitbox (`assets/prefabs/p_arrow.vox:6`). P11: query collider/геометрия головки, shooter hierarchy exclusion, target part binding |
| Источник коробок стрелы: `engine/game/src/moves/bow.cpp:163` | Временный scratch entity загружает p_arrow, boxes кешируются, entity удаляется; nocked arrow также отдаёт authored boxes (`bow.cpp:400`) | Временная entity не должна оставлять runtime identity/контакты | P9/P11: получать холодное описание без обязательного spawn; попадание не должно зависеть от scratch-регистрации |
| Стрела в земле: `engine/game/src/moves/arrow_recovery.cpp:37` | После projectile_kept удаляется projectile_component; добавляется solid body по полному model grid (`:52`), spatial становится prop (`:54`). Стрела предлагается для подбора | Body owner — та же entity стрелы; её dropped item уже не damage projectile | P4/P11: переход от flying/query к fixed pickup collider, без воскрешения старых пар. Удаление опоры превращает её в новый ground drop (`:60`) |
| Мебель: `engine/world/src/grid/world_grid.cpp:311`; `grid/chunk.cpp:204` | Все solid boxes fixture, с rot/scale, дают отдельные fixed bodies через add_fixed_box; chunk хранит handles и occupancy. Primary sync отдельно исключает fixture (`physics_system.cpp:443`) | Несколько нынешних body_id с одним owner entity мебели | Layer fixture или spatial владельца (`world_grid.cpp:370`). P4: один logical fixed body, несколько colliders; P5: occupancy не дублирует столкновение и не обходит фильтр |
| Сундук/алтарь: `apps/arena/src/app/arena_app.cpp:697`, `:726`; `game/spawn/surface_placement.cpp:25` | apply_node + place_fixture; authored solid body p_chest/p_altar. Крышка сундука — модельный дочерний узел без collider (`assets/prefabs/p_chest.vox:13`) | Root мебели — body owner; lid — анимированный узел, не самостоятельная физическая крышка | P4/P11: сохранить фактическую закрывающую body-коробку сундука, не создавать незаявленную вторую форму крышки |
| Terrain: `engine/world/src/grid/grid_voxels.cpp:57`; `physics_system.cpp:552`, `:619` | Streaming voxel_field: walk/slide/solver читают физическую сетку; отдельного body на клетку нет. Chunk entity/model/spatial — визуальный и поисковый proxy (`grid/chunk.cpp:34`) | Сейчас поле не имеет публичного field_id/owner entity каждого вокселя | P5/P6: один field_id/profile категории terrain; raw occupancy отдельно от response; визуальный chunk не добавляет дублирующие colliders |
| Testbed physics-pile: `apps/testbed/src/scenes/physics_pile.cpp:124`, `:155`, `:216` | Loose box piles, walker main body и четыре процедурные driven-коробки на owner ходока | Main body и несколько driven body_id одного owner — текущий обход модели «один logical body». Отдельной entity на каждую конечность нет | Prop/character/ensure(limb). P4: конечностям с независимыми локальными позами дать корректные driven node/body bindings; не превратить всё в несколько simulation colliders walker |
| Testbed animated-crowd: `apps/testbed/src/scenes/animated_crowd.cpp:218` | Root rigid body с set_body и visual children; без walker_gait это driven, а не walker | Root и отдельные части иерархии | Character root. P0 benchmark mapping должен сохранить ту же нагрузку движения/анимации, а не просто то же число моделей |
| Testbed particle-storm: `apps/testbed/src/scenes/particle_storm.cpp:92` | Программная solid crate + fixture placement, без обязательной модели | Entity crate; body owner мебели | Fixture/solid. P4/P5: обычный fixed collider; сохранение реакции частиц |
| Общая правка Sculptor: `apps/sculptor/src/services/node_service.cpp:710`, `operations/set_colliders_operation.cpp:39` | UI/MCP передают boxes; операция заменяет компонент; duplicate сохраняет boxes (`duplicate_entity_operation.cpp:129`), mirror меняет их (`:190`) | Новая entity при duplicate должна получить свои runtime IDs, даже если authored description shared | P9/P10: cold description/COW, profile overrides, keys, полный undo. Нынешняя замена компонента не является готовой транзакцией нового формата |

### Щит: два смысла одной plate

`equipment.cpp:23` выбирает p_shield в левой кисти; attach устанавливает
иерархию/socket и spatial character (`:50`). `shield.cpp:25` добавляет
hurtbox с owner=fighter, zone=shield, shape=authored и вызывает strike.fit.
`hurtbox_boxes` читает plate по hurtbox bit (`combat/strike.cpp:69`), а
`dealing_box` выбирает её же по hitbox и имени (`:93`).

`body_push_system` сначала вызывает drive_box для hurtbox щита в slot 0, затем
для strike_component щита в weapon_slot=3 (`combat/push.cpp:29`, `:43`;
`combat/push.cppm:21`). `strike_system::box_of` не проверяет state.open
(`combat/strike.cpp:159`): закрытое damage window само по себе не убирает
driven оружие. После shield.update выбирается plate независимо от того,
идёт ли charge (`moves/shield.cpp:163`). Это два runtime driven boxes одной
authored plate; при padding=0 они геометрически совпадают
(`combat/strike.cppm:81`), при изменённом padding отличаются расширением.

Обычный melee обход исключает body_zone::shield из своих целей
(`combat/strike.cpp:216`), тогда как projectile возвращает shield owner/zone
по hurtbox (`combat/projectile.cpp:135`), а combat отдельно обрабатывает эту зону
(`combat/rules.cpp:258`). Поэтому миграция не сводится к удалению одной строки
регистрации: нужны один collider identity plate, сохранённые роли/owner/zone,
отдельное damage window и проверка поведения щита для melee, стрел и loose вещей.
Имена профилей сведены в отчёте P0, комбинации response реализуются P1; одноимённость
нынешних bits не доказывает готовый профиль новой схемы.

### Изменения роли и lifetime

- Смерть/оживление меняют passable основного бойца
  (`engine/game/src/humanoid/body.cpp:294`, `:313`); physics обнуляет слой,
  но это не полноценное состояние query-only. Dead части также пропускает
  body_push (`combat/push.cpp:32`).
- `release_undriven_` снимает коробки, которые не были seen в прошлом цикле,
  и сбрасывает seen (`physics_system.cpp:168`). Вызовы из react идут после
  simulate, поэтому эти driven-позы попадают в последующий физический шаг.
- Fixture unseat/unload снимает все fixed handles
  (`grid/chunk.cpp:219`, `:230`); новые logical body/collider handles не должны
  переживать уничтожение сущности или утекать при загрузке соседнего чанка.
- Projectile может исчезнуть до чтения его события: update удаляет dropped
  entities после обхода (`combat/projectile.cpp:341`). Потребителю события
  нельзя полагаться на живую projectile entity; payload содержит снимок факта.

## Карта пространственных потребителей

| Потребитель | Текущее API/источник | Что сохранить или изменить |
|---|---|---|
| Melee | `engine/game/src/combat/strike.cpp:198` overlap физического пространства по limb, затем собственное sampled OBB sweep и hurtbox_boxes | Predicate/owner/action dedup, зоны и rotating sweep; нынешний proxy-поиск — не общий tracker событий |
| Projectile и прицел лука | `combat/projectile.cpp:87` ray + sweep головки, body_filter counts до closest; `moves/bow.cpp:156` вызывает first_hit | Ближайшая допустимая цель; terrain+body; owner/part; тонкие препятствия. Убрать внешний body→entity перевод |
| Камера | `camera/camera.cpp:157` mask fixture, grid_voxels и physics.space.cast_ray | Terrain подключён отдельно от mask. Перевести на общий closest query; сохранить skin/плечо и текущий набор препятствий |
| Видимость ИИ | `brain/senses.cpp:80`, `:88` cast_ray(&field,...,0) | Сейчас ноль значит только terrain. В P11 нужен явный field-only query; до него legacy boundary |
| Crowd correction | `engine/physics/src/solver/solver.cpp:87` sweep(...,0U); `:100` body overlap | В P5 перевести внутренний ноль на field-only фильтр и общий pair block policy, иначе correction вдвинет ходока в стену |
| Остальной solver | `solver.cpp:258` overlap для соседей; `:337` страховочный sweep; `solver/touches.cpp:118` touching_bodies | Не проводить через ECS-фасад. Нынешние маски directed; новая pair-policy проверяет обе стороны. Cache identity — collider pairs, не только body pair |
| Walker/обычная ходьба | `world/systems/physics_system.cpp:552` walk, `:591` slide_box, `:626` rests_on_body_ | Block-only field view и опора; no field-read при исключённом terrain. Unknown и freezing не превращать в hit/miss |
| Blast/push | `physics_system.cpp:185` overlap every_layer, выбор loose; `combat/push.cpp:54` читает projectile_hit | Применять импульс один раз на logical body, а не на каждый найденный collider; задержка события описана ниже |
| Particles | `world/systems/particle_system.cpp:208` ray только fixture; `:283` field и physics.space в frame stream | Общий профиль запросов и collision shapes; сырые occupancy/caches для быстрого skip не должны обходить response |
| Interaction/pickup | `game/interaction/interaction.cpp:102` скан interactable, свой ray_enters и body_box_of (`:124`); `moves/arrow_recovery.cpp:104` скан dropped в радиусе | Это тоже геометрические потребители, хотя не вызывают space. Сохранить reach/aim/focus и приоритеты; не выдавать текущий скан за готовый sensor API |
| Геометрия планирования ИИ | `game/brain/legs.cpp:18` body_box_of для walker; поиск/steer (`:48`, `:109`) | Удаление implicit first-solid требует явной simulation geometry; профиль не должен менять raw навигационные данные молча |
| HUD/дебаг | `game/hud/views.cpp:158`, `:192` body_box_of высоты; `game/debug/debug.cpp:18` hurtbox_boxes, `:39` dealing_box; `apps/arena/src/app/arena_app.cpp:649` raw touching | Не смешать визуальный anchor и simulation collider; debug contacts сохраняет конкретные collider/field IDs и normal |
| CPU render bounds | `gfx/resource/combined_buffer_pool.cpp:44` shown_bounds и `:258` приоритет меша | Сейчас tick spatial AABB лишь сдвигается по shown position; P2 должен учитывать полную shown matrix и old/new shadow invalidation |
| Blob shadow | `gfx/resource/blob_buffer.cpp:44` spatial bounds определяет position/height | Явный авторский anchor/размер или visual model bounds; рост сенсора не увеличивает тень |
| GPU culling | `gfx/resource/combined_buffer.cpp:268` write_bounds_ | Уже использует mesh reach+полную матрицу; не заменить менее точным collision AABB |
| Sculptor model picking | Восемь ray-инструментов ниже; spatial.voxel_ray_cast → closest_voxel_hit | Модель без collider должна выбираться. Visibility, pivot, hierarchy и voxel_pos/empty_pos принадлежат visual picking P3 |

Ray-инструменты Sculptor: `tools/select_entity_tool.cpp:104`,
`pose_tool.cpp:62`, `add_voxel_tool.cpp:158`, `remove_voxel_tool.cpp:107`,
`paint_tool.cpp:120`, `material_brush_tool.cpp:123`,
`color_picker_tool.cpp:111`, `select_box_tool.cpp:63` в
`apps/sculptor/src/`. Новый model picking не должен фильтровать их по профилям
collision или требовать collider_component.

`spatial_system::query_all` делает точные тесты индексного proxy через
bodies_along/overlap (`world/systems/spatial_system.cpp:200`, `:207`), но proxy
один/entity и может быть объединённым AABB. Это не только broadphase, но и не
точные authored colliders/занятые воксели. `physics::space::overlap` bool
относится только к полю/неизвестным данным, тела возвращаются в out
(`engine/physics/src/space/space.cpp:594`). При nullptr bool=false даже с телами.
`const` queries меняют общий mutable scratch
(`physics/space/space.cppm:284`, `world/systems/spatial_system.cppm:79`);
параллельность и вложенные запросы body_filter текущим API не обеспечены.

Прямые inspection-потребители также мигрируют в P4, а не ждут P11:
`tests/world/fixture.test.cpp:126`, `tests/game/drops.test.cpp:2493`,
Arena touching, projectile.owner_of и strike.owner_of. `query_hit.body`,
`vector<body_id>` и box_of/layer_of(body) не определяют отдельный collider
после body/collider split; выбор первой формы не является адаптером.

## Текущее расписание и видимость событий

Источник порядка: `engine/world/src/systems/scheduler.cppm:33`,
`engine/world/src/world.cpp:41`, `engine/game/src/game.cpp:19`.
Порядок внутри одной стадии — порядок добавления систем
(`world/systems/scheduler.cpp:61`). Он не определяется строковым положением
регистрации системы другой стадии.

| Стадия/фаза | Значимый фактический порядок |
|---|---|
| intent | dice → surface_placement → brain → control → effects/class ability → humanoid reaction/orders → dodge/stamina → bow → sword → shield → unarmed → humanoid/drive/air/locomotion → equipment/fighter/outfit → interaction → ground_item → chest → loot_drop → arrow_recovery |
| simulate | hierarchy → animation_fsm → physics |
| post_physics | body_pose |
| pose | transform → model → spatial → socket → animation → variant → structure |
| react | body_push → strike → projectile → combat → impact → resource → vfx |
| frame stream/shown | lod → light → world_grid → particle; затем show-вызовы систем. После world.update идут app.update, renderer.track и app.render |

`engine/gfx/src/engine/engine.cpp:627` сначала выполняет все world ticks и
frame stages, затем app.update (`:629`), позднее app.render (`:639`).
`world::update` может исполнить несколько fixed ticks до одного app update
(`world.cpp:67`). Поэтому «текущий кадр» ниже не означает один fixed tick.

Существующий bus публикует сразу при post в обычный vector. Timestamp равен
текущему тiku внутри fixed step и следующему вне него
(`world.cppm:344`); timestamp не является публикационной границей. Read не
фильтрует «будущие» timestamps (`tick_events/tick_events.cppm:47`). Вызванный
между тиками публичный drop/pick_up/open может стать видимым немедленно при
следующем чтении, даже до назначенного fixed tick. Ниже задержки выведены для
штатной установки game::install_systems, а не произвольного тестового scheduler.

### Полный граф каналов production tick_event_bus

| Канал | Producer и точка публикации | Consumer и текущая задержка |
|---|---|---|
| strike_touch | `engine/game/src/combat/strike.cpp:248`, strike/react | combat/react (`combat/rules.cpp:343`) позже producer: тот же тик |
| projectile_hit | projectile.stick_ (`combat/projectile.cpp:233`), projectile/react | combat (`combat/rules.cpp:366`) и vfx (`vfx/vfx.cpp:320`) позже producer: тот же тик; body_push (`combat/push.cpp:54`) раньше producer: следующий тик; Arena debug (`apps/arena/src/app/debug_hud.cpp:530`) при отрисовке панели: текущий доступный кадр |
| projectile_kept | projectile.stick_ pinned=true (`combat/projectile.cpp:251`); let_go_ pinned=false (`:320`), обычно projectile/react | arrow_recovery/intent (`moves/arrow_recovery.cpp:25`) до producer: следующий тик. Pinned оставляет entity, fallen затем уничтожается; consumer различает эти варианты |
| projectile_broken | projectile.break_ (`combat/projectile.cpp:336`), projectile/react | vfx.answer_arrows_ (`vfx/vfx.cpp:336`) позже producer: тот же тик. Payload держит shared_ptr модели (`combat/projectile.cppm:46`), lifetime не ограничивается живой projectile entity |
| blow_outcome | combat.update публикует накопленные landed_ (`combat/rules.cpp:386`), combat/react; land() сам только добавляет outcome (`:330`) | impact (`combat/impact.cpp:56`), resource (`combat/resource.cpp:88`), vfx (`vfx/vfx.cpp:492`): тот же react tick. Brain (`brain/brain.cpp:108`), sword (`moves/sword.cpp:286`), shield (`moves/shield.cpp:82`), unarmed (`moves/unarmed.cpp:74`) в intent раньше producer: следующий тик. HUD remember_blows (`hud/views.cpp:176`, Arena `arena_app.cpp:500`) — после world.update в том же app frame |
| tick_death | combat.update при killed (`combat/rules.cpp:389`), combat/react | vfx (`vfx/vfx.cpp:489`) тот же тик; loot_drop/intent (`drops/loot_drop.cpp:49`) следующий тик |
| interaction_use | interaction.update (`interaction/interaction.cpp:57`), intent | ground_item (`drops/ground.cpp:18`) и chest (`drops/chest.cpp:18`) позже interaction в intent: тот же тик; у каждого свой cursor и проверка типа target |
| tick_chest_open | chest.open (`drops/chest.cpp:107`), штатно chest/intent | Arena app.update (`apps/arena/src/app/arena_app.cpp:513`) после world.update: тот же app frame. Public open может быть вызван вне fixed tick |
| tick_pickup | ground.pick_up (`drops/ground.cpp:39`), штатно ground_item/intent либо arrow_recovery/intent; public API | Production consumer в engine/apps поиском не найден. Frame-stream observer присутствует в `tests/game/drops.test.cpp:497`; это не внедрённый gameplay reader |
| tick_drop | ground.drop (`drops/ground.cpp:182`), public API: loot/chest/arrow recovery intent, toss/scatter и внешние вызовы | Production consumer в engine/apps поиском не найден. Observer в `tests/game/drops.test.cpp:500`; VFX loot glow сканирует dropped components (`vfx/vfx.cpp:421`), а не читает tick_drop |

Итого: десять production-типов каналов, найденных по post_tick_event и
tick_events в engine/apps. Тестовые ring_event/other_event
(`tests/world/tick_events.test.cpp:14`) проверяют механику bus и не являются
ещё двумя игровыми каналами. Animation events_component — другой механизм:
animation очищает/наполняет свои события в pose
(`world/systems/animation_system.cpp:39`); их нельзя случайно продвигать дважды
при перестройке P8 только потому, что таблица выше относится к bus.

Задержка доставки не равна задержке эффекта: impact читает outcome в том же
react tick, но записанный pending_push применяется движением последующего тика
(`combat/impact.cpp:56`). Body_push получает stun projectile blast на следующем
тике после публикации, причём его react идёт уже после physics этого тика;
влияние на физическое движение требует отдельного учёта при P8/P11. Loot
next-intent и VFX same-react читают один death разными курсорами — перенос
публикации только в конец всего тика изменит хотя бы одну из этих задержек.

### Риски доставки, которые должен закрыть P7/P11

- Срок 60 тиков задан в `tick_events/tick_events.cppm:16`; очистка производится
  перед fixed стадиями (`world.cpp:89`). Он не ограничивает burst events/bytes
  за тик и не освобождает peak vector capacity.
- Read молча clamp cursor до first_, не сообщает gap; один cursor не привязан
  к типу или миру. Если next_ выше конца другого существующего канала, subspan
  выходит за свой контракт (`tick_events.cppm:47`).
- Повторный read того же cursor пуст, но несколько потребителей имеют
  независимые cursor. Нельзя очищать общий канал после чтения combat/VFX.
- Span зависит от mutable vector: post/erase могут инвалидировать его. Новые
  sealed batches вводятся по графу каналов; нельзя заменить immediate delivery
  общим seal только в конце react и незаметно добавить combat задержку.
- Debug arrow_cursor живёт вне world (`apps/arena/src/app/debug_hud.cpp:492`)
  и читается только при показе панели. Требуются world-bound reset и явный gap;
  этот optional observer не может удерживать runtime history бесконечно.
- Snapshot overlaps восстанавливает присутствие в зоне, не потерянный damage,
  projectile_hit либо смерть. Ни один пункт этой карты не подтверждает готовые
  bounded buffers, fail-stop или новые publication barriers.

## База проверок и незакрытые задачи P0

| Область | Существующая проверка |
|---|---|
| Слои/codec | `tests/world/collider.test.cpp:63`, `:92`, `:134`, `:187`, `:199`: таблица, roundtrip, первая solid, legacy flags, auto-ensure. Последние два поведения целенаправленно меняются, а не сохраняются как вечный контракт |
| Scene extension | `tests/world/component_codec.test.cpp:63`, `:97`, `:125`: внешний компонент, неизвестный тег, порядок transform/general |
| Proxy и shown | `tests/world/headless.test.cpp:130`, `:229`; `tests/world/shown.test.cpp:254`: collider-only bounds, точный voxel picking относительно проверки моделей, moving-only shown state |
| Fixtures | `tests/world/fixture.test.cpp:98`, `:142`, `:180`, `:245`, `:258`, `:279`, `:297`: seat, occupancy, опора, удаление/стриминг и границы |
| Динамика/толпа | `tests/game/drops.test.cpp:1645`, `:1661`, `:1704`, `:1769`, `:1792`, `:1835`, `:1909`: loose, штабель, толчки/взрыв, driven части, solid role и стена |
| Сундук | `tests/game/drops.test.cpp:2030`, `:2079`, `:2198`, `:2228`: loot, крышка, blocking/support |
| Стрелы/части | `tests/game/projectile.test.cpp:174`, `:202`, `:233`, `:265`, `:300`, `:440`, `:454`, `:490`: terrain, owner/part, shooter exclusion, break/kept и геометрия головки |
| Камера | `tests/game/third_person_camera.test.cpp:154`, `:164`, `:193`, `:207`: стена/край/плечо/потолок |
| Bus и scheduler | `tests/world/tick_events.test.cpp:71`, `:86`, `:101`, `:115`, `:132`; `tests/world/extension.test.cpp:317`, `:336`, `:378`: кадры/ранний reader/курсоры/TTL и стадийность |
| Игра при разном frame length | `tests/game/drops.test.cpp:528`, `:546`, `tests/game/tick.test.cpp:190`, `:203`: воспроизводимость боя, потока событий/чисел урона и тика |
| Mask=0 | `tests/world/grid_voxels.test.cpp:231`: два field-only ray. Должны мигрировать вместе с определением пустой маски |

Эта карта закрывает read-only инвентаризацию источников и граф каналов для P0.
Остальные материалы — числовые бюджеты, schema/fixtures, реестр новых файлов,
исходная сборка/тесты и baseline — сведены в [общем отчёте P0](spatial-p0.md).
Именованные профили по mapping ещё предстоит внедрить в P1/P9;
сейчас таких профилей в runtime нет. Результаты запусков не дублируются здесь.
