module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.ui;

namespace vw::game {

namespace {

constexpr float32 side_pad     = 14.0f;
constexpr float32 top_pad      = 18.0f;
constexpr float32 bottom_pad   = 18.0f;
constexpr float32 slot_side    = 32.0f;
constexpr float32 slot_gap     = 4.0f;
constexpr float32 window_gap   = 10.0f;
constexpr float32 line_height  = 12.0f;
constexpr float32 row_height   = 13.0f;
constexpr float32 button_height = 16.0f;
constexpr float32 worn_width   = 184.0f;
constexpr float32 doll_gap     = 6.0f;
constexpr float32 doll_zoom    = 1.3f;
constexpr float32 doll_yaw_most   = 55.0f;
constexpr float32 doll_pitch_most = 18.0f;
constexpr float32 doll_yaw_reach  = 160.0f;
constexpr float32 doll_pitch_reach = 110.0f;
constexpr float32 stats_width  = 132.0f;
constexpr float32 plate_height = 17.0f;
constexpr float32 plate_pad    = 12.0f;
constexpr float32 tip_pad      = 6.0f;
constexpr float32 tip_aside    = 10.0f;
constexpr float32 model_inset  = 2.0f;
constexpr float32 edge_room    = 4.0f;
constexpr std::size_t worn_columns = 2;
constexpr std::size_t bag_columns  = 4;

constexpr color title_text{250, 224, 136, 255};
constexpr color plain_text{226, 222, 208, 255};
constexpr color faint_text{150, 150, 164, 255};
constexpr color refusal_text{232, 96, 88, 255};
constexpr color empty_hint{70, 66, 82, 255};
constexpr color stripe_light{52, 50, 66, 255};
constexpr color stripe_dark{40, 38, 52, 255};
constexpr std::array<color, item_rarity_count> rarity_tint{
    color{226, 222, 208, 255},
    color{140, 220, 120, 255},
    color{124, 188, 246, 255},
};
constexpr std::array<std::string_view, item_slot_count> empty_icons{
    "item_helmet_heavy_1", "item_chestplate_heavy_1", "item_gloves_heavy_1",
    "item_boots_heavy_1",  "item_sword_1",            "item_shield_1",
    "",
};
constexpr std::size_t worn_rows = (item_slot_count + worn_columns - 1) / worn_columns;

}  // namespace

auto tint_of(item_rarity rarity) -> color {
    return rarity_tint[std::to_underlying(rarity)];
}

// см. docs/ui.md#карточка-вещи
auto item_card_lines(
    const hud_skin& skin, const item_entry& shown, class_kind cls, std::vector<card_line>& into
) -> void {
    if (shown.kind == nullptr) {
        return;
    }
    const auto word = [&](std::string_view key) -> std::string_view {
        return skin.words != nullptr ? skin.words->get(key) : key;
    };
    const std::string_view main_name = word(cls == class_kind::archer ? "stat.agility" : "stat.strength");
    const item& made                 = shown.made;
    const item_template& kind        = *shown.kind;
    const color bonus                = rarity_tint[1];
    into.push_back({std::string{word(std::format("item.{}", kind.id))}, rarity_tint[std::to_underlying(made.rarity)]});
    const bool loose = !kind.is_worn();
    if (loose) {
        into.push_back({std::format("{} {} / {}", word("stat.count"), made.count, kind.stack), faint_text});
    } else {
        into.push_back({
            std::format(
                "{} {} {}", word("stat.tier"), kind.tier, word(std::format("rarity.{}", name_of(made.rarity)))
            ),
            faint_text,
        });
    }
    if (made.damage > 0.0f) {
        into.push_back({std::format("{} {:.0f}", word("stat.damage"), made.damage), plain_text});
    }
    if (made.armor > 0.0f) {
        into.push_back({std::format("{} {:.0f}", word("stat.armor"), made.armor), plain_text});
    }
    if (made.block_durability > 0.0f) {
        into.push_back({
            std::format("{} {:.0f} / {:.0f}", word("stat.block"), made.block_threshold, made.block_durability),
            plain_text,
        });
    }
    if (kind.vitality > 0.0f) {
        into.push_back({std::format("{} {:.0f}", word("stat.vitality"), kind.vitality), plain_text});
    }
    if (kind.capacity > 0) {
        into.push_back({std::format("{} +{}", word("stat.slots"), kind.capacity), plain_text});
    }
    if (made.main_attribute > 0) {
        into.push_back({std::format("+{} {}", made.main_attribute, main_name), bonus});
    }
    if (made.vitality_bonus > 0) {
        into.push_back({std::format("+{} {}", made.vitality_bonus, word("stat.vitality")), bonus});
    }
    if (made.crit_chance > 0.0f) {
        into.push_back({std::format("{} +{:.0f}%", word("stat.crit"), made.crit_chance * 100.0f), bonus});
    }
    const float32 weight = kind.weight * static_cast<float32>(made.count);
    into.push_back({
        loose ? std::format("{} {:.1f}", word("stat.weight"), weight)
              : std::format("{} {:.0f}", word("stat.weight"), weight),
        faint_text,
    });
}

auto item_card_size(
    ui::canvas& on, const hud_skin& skin, std::span<const card_line> lines
) -> vec2f {
    const float32 unit = on.shown().units(1.0f);
    float32 widest     = 0.0f;
    if (skin.glyphs != nullptr) {
        for (const card_line& line : lines) {
            widest = std::max(widest, on.measure(skin.glyphs->source(), line.text).x);
        }
    }
    return {
        widest + (tip_pad * 2.0f * unit),
        ((static_cast<float32>(lines.size()) * line_height) + (tip_pad * 2.0f)) * unit,
    };
}

auto draw_item_card(
    ui::canvas& on, const hud_skin& skin, std::span<const card_line> lines, vec2f low
) -> void {
    if (skin.atlas == nullptr || lines.empty()) {
        return;
    }
    const float32 unit = on.shown().units(1.0f);
    const vec2f size   = item_card_size(on, skin, lines);
    if (const auto* panel = skin.atlas->find("panel")) {
        on.frame(*panel, {low, {low.x + size.x, low.y + size.y}});
    }
    if (skin.glyphs == nullptr) {
        return;
    }
    float32 line_y = low.y + (tip_pad * unit) - unit;
    for (const card_line& line : lines) {
        on.text(
            *skin.glyphs, line.text, {std::round(low.x + (tip_pad * unit)), std::round(line_y)}, {.fill = line.fill}
        );
        line_y += line_height * unit;
    }
}

namespace {

auto grid_width(std::size_t columns) -> float32 {
    const auto count = static_cast<float32>(columns);
    return (count * slot_side) + ((count - 1.0f) * slot_gap);
}

auto grid_height(std::size_t rows) -> float32 {
    return grid_width(rows);
}

}  // namespace

// см. docs/ui.md#экран-снаряжения
auto read_inventory(
    const ecs::world& w, ecs::entity fighter, ecs::entity chest
) -> inventory_view {
    inventory_view made;
    const auto* outfit = w.try_get<outfit_component>(fighter);
    const auto* bag    = w.try_get<inventory_component>(fighter);
    if (outfit == nullptr || bag == nullptr) {
        return made;
    }
    const item_catalog& items = w.system<outfit_system>().catalog();
    const auto entry = [&](const std::optional<item>& held) {
        return held ? item_entry{.kind = &items.kind(held->kind), .made = *held} : item_entry{};
    };
    for (std::size_t index = 0; index < item_slot_count; ++index) {
        made.worn[index] = entry(outfit->get_worn(static_cast<item_slot>(index)));
    }
    const auto slots = bag->get_bag();
    made.bag_open    = slots.size();
    for (std::size_t index = 0; index < slots.size(); ++index) {
        made.bag[index] = entry(slots[index]);
    }
    if (const auto* held = chest.is_valid() ? w.try_get<chest_component>(chest) : nullptr) {
        made.chest_shown = true;
        const auto contents = held->get_contents();
        for (std::size_t index = 0; index < contents.size(); ++index) {
            made.chest[index] = entry(contents[index]);
        }
    }

    made.is_open  = true;
    made.load     = outfit->get_load();
    made.capacity = outfit->get_capacity();
    made.pace     = outfit->get_pace();
    made.vitality = outfit->get_vitality();
    if (const auto* own = w.try_get<class_component>(fighter)) {
        made.cls = own->get_kind();
    }
    if (const auto* vigor = w.try_get<health_component>(fighter)) {
        made.health     = vigor->get_health();
        made.max_health = vigor->get_max_health();
    }
    if (const auto* stats = w.try_get<combat_stats_component>(fighter)) {
        made.damage         = stats->weapon_damage;
        made.main_attribute = stats->main_attribute;
        made.armor          = stats->armor;
        made.crit_chance    = stats->crit_chance;
    }
    return made;
}

// см. docs/ui.md#перетаскивание
auto apply_inventory_choice(
    ecs::world& w, ecs::entity fighter, ecs::entity chest, const inventory_choice& chosen
) -> outfit_system::outcome {
    using place = inventory_cell::place;
    auto& outfit = w.system<outfit_system>();
    auto& drops  = w.system<drop_system>();
    const inventory_cell& from = chosen.from;
    const inventory_cell& to   = chosen.to;
    const auto slot_of         = [](const inventory_cell& cell) { return static_cast<item_slot>(cell.index); };

    switch (chosen.what) {
        case inventory_choice::kind::wear: return outfit.wear(fighter, chosen.bag_index);
        case inventory_choice::kind::take_off: return outfit.take_off(fighter, chosen.slot);
        case inventory_choice::kind::take:
            if (drops.take(fighter, chest, chosen.from.index) == 0) {
                return std::unexpected{wear_refusal::no_room};
            }
            return {};
        case inventory_choice::kind::store:
            if (drops.store(fighter, chosen.from.index, chest) == 0) {
                return std::unexpected{wear_refusal::no_room};
            }
            return {};
        case inventory_choice::kind::throw_away: {
            std::optional<item> gone;
            if (from.where == place::bag) {
                gone = outfit.discard(fighter, from.index);
            } else if (from.where == place::worn) {
                auto stripped = outfit.discard(fighter, slot_of(from));
                if (!stripped) {
                    return std::unexpected{stripped.error()};
                }
                gone = *stripped;
            } else if (from.where == place::chest) {
                gone = drops.take_out(chest, from.index);
            }
            if (gone) {
                static_cast<void>(drops.toss(fighter, *gone));
            }
            return {};
        }
        case inventory_choice::kind::move: break;
        case inventory_choice::kind::none:
        case inventory_choice::kind::toggle_stats: return {};
    }

    if (from.where == place::bag && to.where == place::bag) {
        static_cast<void>(outfit.shift(fighter, from.index, to.index));
    } else if (from.where == place::bag && to.where == place::worn) {
        const auto* bag   = w.try_get<inventory_component>(fighter);
        const auto& there = bag != nullptr && from.index < bag->get_bag().size() ? bag->get_bag()[from.index]
                                                                                : std::optional<item>{};
        if (!there || outfit.catalog().kind(there->kind).slot != slot_of(to)) {
            return std::unexpected{wear_refusal::not_worn};
        }
        return outfit.wear(fighter, from.index);
    } else if (from.where == place::worn && to.where == place::bag) {
        return outfit.take_off(fighter, slot_of(from), to.index);
    } else if (from.where == place::bag && to.where == place::chest) {
        if (drops.store(fighter, from.index, chest, to.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::worn && to.where == place::chest) {
        if (drops.store(fighter, slot_of(from), chest, to.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::chest && to.where == place::bag) {
        if (drops.take(fighter, chest, from.index, to.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::chest && to.where == place::worn) {
        if (drops.take(fighter, chest, from.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::chest && to.where == place::chest) {
        static_cast<void>(drops.shift(chest, from.index, to.index));
    }
    return {};
}

auto read_doll(
    const ecs::world& w, ecs::entity fighter
) -> showcase_shape {
    showcase_shape made;
    const auto* root = w.try_get<ecs::transform_component>(fighter);
    if (root == nullptr) {
        return made;
    }
    const auto upright = math::inverse_matrix(root->get_world_matrix());
    if (!upright) {
        return made;
    }
    std::vector<ecs::entity> waiting{fighter};
    while (!waiting.empty()) {
        const ecs::entity node = waiting.back();
        waiting.pop_back();
        if (const auto* links = w.try_get<ecs::hierarchy_component>(node)) {
            const auto& children = links->get_children();
            waiting.insert(waiting.end(), children.begin(), children.end());
        }
        const auto* placed = w.try_get<ecs::transform_component>(node);
        const auto* shown  = w.try_get<ecs::model_component>(node);
        if (placed == nullptr || shown == nullptr || !shown->has_model() || !shown->is_visible()) {
            continue;
        }
        made.parts.push_back({.model = shown->get_model(), .local = *upright * ecs::model_matrix(*placed, *shown)});
    }
    enclose_showcase(made);
    return made;
}

auto draw_inventory(
    ui::canvas& on, const hud_skin& skin, ui::menu& slots, const ui::menu_input& input,
    const inventory_view& shown, const inventory_look& look
) -> inventory_choice {
    inventory_choice chosen;
    if (skin.atlas == nullptr || !shown.is_open) {
        return chosen;
    }
    const ui::screen& screen = on.shown();
    const float32 unit       = screen.units(1.0f);
    const auto word = [&](std::string_view key) -> std::string_view {
        return skin.words != nullptr ? skin.words->get(key) : key;
    };
    const auto width_of = [&](std::string_view line) {
        return skin.glyphs != nullptr ? on.measure(skin.glyphs->source(), line).x : 0.0f;
    };
    const auto write = [&](std::string_view line, vec2f at, color fill) {
        if (skin.glyphs != nullptr) {
            on.text(*skin.glyphs, line, {std::round(at.x), std::round(at.y)}, {.fill = fill});
        }
    };

    if (const auto* veil = skin.atlas->find("veil")) {
        on.sprite(*veil, {{0.0f, 0.0f}, screen.extent});
    }

    const auto* frame      = skin.atlas->find("window");
    const auto* plate      = skin.atlas->find("title_plate");
    const auto* blank      = skin.atlas->find("blank");
    const auto* knot       = skin.atlas->find("window_knot");
    const auto* plain_slot = skin.atlas->find("slot");
    const auto* focus_slot = skin.atlas->find("slot_focus");

    const auto window = [&](const ui::rect& at, std::string_view title) {
        if (frame != nullptr) {
            on.frame(*frame, at);
        }
        if (knot != nullptr) {
            const vec2f size{unit * static_cast<float32>(knot->size.x), unit * static_cast<float32>(knot->size.y)};
            on.sprite(*knot, ui::place_in(at, ui::anchor::bottom, size, {0.0f, -unit}));
        }
        const float32 wide  = std::round((width_of(title) / unit) + (plate_pad * 2.0f)) * unit;
        const ui::rect head = ui::place_in(
            at, ui::anchor::top, {wide, plate_height * unit}, {0.0f, -std::round(plate_height * 0.5f) * unit}
        );
        if (plate != nullptr) {
            on.frame(*plate, head);
        }
        if (skin.glyphs != nullptr) {
            const vec2f size = on.measure(skin.glyphs->source(), title);
            write(title, ui::place_in(head, ui::anchor::centre, size, {0.0f, -unit}).low, title_text);
        }
    };

    const std::size_t bag_rows = std::max<std::size_t>((shown.bag_open + bag_columns - 1) / bag_columns, 1);
    const std::size_t chest_rows = (shown.chest.size() + bag_columns - 1) / bag_columns;
    const float32 worn_height  = top_pad + grid_height(worn_rows) + bottom_pad;
    const float32 bag_width    = (side_pad * 2.0f) + grid_width(bag_columns);
    const float32 bag_height   = top_pad + grid_height(bag_rows) + bottom_pad;
    const float32 worn_part   = shown.chest_shown ? 0.0f : worn_width + window_gap;
    const float32 whole       = worn_part + bag_width + (shown.chest_shown ? window_gap + bag_width : 0.0f);
    const float32 left        = std::max(
        std::round(((screen.extent.x / unit) - whole) * 0.5f),
        shown.chest_shown ? edge_room : stats_width + window_gap + edge_room
    );
    const float32 top         = std::round(((screen.extent.y / unit) - worn_height) * 0.5f);

    const ui::rect worn_at{{left * unit, top * unit}, {(left + worn_width) * unit, (top + worn_height) * unit}};
    const ui::rect bag_at{
        {(left + worn_part) * unit, top * unit},
        {(left + worn_part + bag_width) * unit, (top + bag_height) * unit},
    };
    const ui::rect chest_at{
        {bag_at.high.x + (window_gap * unit), top * unit},
        {bag_at.high.x + ((window_gap + bag_width) * unit), (top + top_pad + grid_height(chest_rows) + bottom_pad) * unit},
    };
    if (!shown.chest_shown) {
        window(worn_at, word("inventory.worn"));
    }
    window(bag_at, word("inventory.bag"));
    if (shown.chest_shown) {
        window(chest_at, word("inventory.chest"));
    }

    const item_entry* focused = nullptr;
    ui::rect focused_at{};
    const item_entry* lifted  = nullptr;
    std::array<inventory_cell, inventory_cell_count> places{};
    std::size_t registered = 0;

    slots.begin(input);
    const auto slot_at = [&](vec2f origin, std::size_t columns, std::size_t index) {
        const auto column = static_cast<float32>(index % columns);
        const auto row    = static_cast<float32>(index / columns);
        const vec2f low{
            origin.x + (column * (slot_side + slot_gap) * unit), origin.y + (row * (slot_side + slot_gap) * unit)
        };
        return ui::rect{low, {low.x + (slot_side * unit), low.y + (slot_side * unit)}};
    };
    const auto picture = [&](const ui::rect& at, const item_entry& held, std::string_view hint, bool spinning) {
        std::array<char, 64> name{};
        std::string_view icon_name = hint;
        if (held.kind != nullptr) {
            const auto written = std::format_to_n(name.data(), name.size(), "item_{}", held.kind->id);
            icon_name          = {name.data(), static_cast<std::size_t>(written.out - name.data())};
        }
        const showcase_shape* shape = nullptr;
        if (held.kind != nullptr && look.models.pieces != nullptr && held.made.kind < look.models.shapes.size() &&
            !look.models.shapes[held.made.kind].is_empty()) {
            shape = &look.models.shapes[held.made.kind];
        }
        if (shape != nullptr) {
            const float32 inset = model_inset * unit;
            const ui::rect inner{{at.low.x + inset, at.low.y + inset}, {at.high.x - inset, at.high.y - inset}};
            const item_showcase& posed = held.kind->showcase;
            place_showcase(
                *shape,
                {
                    .yaw_degrees   = posed.yaw_degrees + (spinning ? look.models.spin_degrees : 0.0f),
                    .pitch_degrees = posed.pitch_degrees,
                    .roll_degrees  = posed.roll_degrees,
                },
                inner, *look.models.pieces
            );
            on.showcase(inner);
        } else if (const auto* icon = icon_name.empty() ? nullptr : skin.atlas->find(icon_name)) {
            const vec2f size{unit * static_cast<float32>(icon->size.x), unit * static_cast<float32>(icon->size.y)};
            on.sprite(*icon, ui::place_in(at, ui::anchor::centre, size), held.kind != nullptr ? ui::plain_tint : empty_hint);
        }
        if (held.kind != nullptr && held.made.count > 1 && skin.glyphs != nullptr) {
            std::array<char, 12> digits{};
            const auto written = std::format_to_n(digits.data(), digits.size(), "{}", held.made.count);
            const std::string_view amount{digits.data(), static_cast<std::size_t>(written.out - digits.data())};
            const vec2f size = on.measure(skin.glyphs->source(), amount);
            write(amount, {at.high.x - size.x - (3.0f * unit), at.high.y - size.y - unit}, title_text);
        }
    };
    const auto cell = [&](const ui::rect& at, const item_entry& held, std::string_view hint, inventory_cell place) {
        const ui::item_state state = slots.item(at, held.kind != nullptr);
        if (registered < places.size()) {
            places[registered] = place;
        }
        ++registered;
        const auto* around = state.focused && focus_slot != nullptr ? focus_slot : plain_slot;
        if (around != nullptr) {
            on.frame(
                *around, at,
                held.kind != nullptr && !state.lifted ? rarity_tint[std::to_underlying(held.made.rarity)] : ui::plain_tint
            );
        }
        if (state.lifted) {
            lifted = &held;
            picture(at, {}, hint, false);
            return state;
        }
        picture(at, held, hint, state.focused);
        if (state.focused && held.kind != nullptr) {
            focused    = &held;
            focused_at = at;
        }
        return state;
    };

    const vec2f worn_origin{worn_at.low.x + (side_pad * unit), worn_at.low.y + (top_pad * unit)};
    const auto worn_slot = [&](std::size_t index) {
        const float32 left_edge = index % worn_columns == 0 ? worn_origin.x
                                                            : worn_at.high.x - ((side_pad + slot_side) * unit);
        const float32 top_edge = worn_origin.y +
            (static_cast<float32>(index / worn_columns) * (slot_side + slot_gap) * unit);
        return ui::rect{{left_edge, top_edge}, {left_edge + (slot_side * unit), top_edge + (slot_side * unit)}};
    };
    const ui::rect doll_at{
        {worn_origin.x + ((slot_side + doll_gap) * unit), worn_origin.y},
        {worn_at.high.x - ((side_pad + slot_side + doll_gap) * unit), worn_origin.y + (grid_height(3) * unit)},
    };
    if (plain_slot != nullptr && !shown.chest_shown) {
        on.frame(*plain_slot, doll_at);
    }
    if (look.models.doll != nullptr && look.models.pieces != nullptr && !look.models.doll->is_empty() &&
        !shown.chest_shown) {
        const float32 inset = model_inset * unit;
        const ui::rect inner{
            {doll_at.low.x + inset, doll_at.low.y + inset}, {doll_at.high.x - inset, doll_at.high.y - inset}
        };
        const vec2f middle = (doll_at.low + doll_at.high) * 0.5f;
        const float32 aside = std::clamp((input.pointer.x - middle.x) / (doll_yaw_reach * unit), -1.0f, 1.0f);
        const float32 above = std::clamp((middle.y - input.pointer.y) / (doll_pitch_reach * unit), -1.0f, 1.0f);
        place_showcase(
            *look.models.doll,
            {
                .yaw_degrees   = -aside * doll_yaw_most,
                .pitch_degrees = above * doll_pitch_most,
                .zoom          = doll_zoom,
            },
            inner, *look.models.pieces
        );
        on.showcase(inner);
    }

    for (std::size_t index = 0; index < (shown.chest_shown ? 0 : shown.worn.size()); ++index) {
        const ui::item_state state = cell(
            worn_slot(index), shown.worn[index], empty_icons[index], {.where = inventory_cell::place::worn, .index = index}
        );
        if (state.chosen && shown.worn[index].kind != nullptr) {
            chosen.what = inventory_choice::kind::take_off;
            chosen.slot = static_cast<item_slot>(index);
        }
    }

    const float32 last_row = worn_origin.y +
        ((grid_height(worn_rows) - slot_side + std::round((slot_side - button_height) * 0.5f)) * unit);
    const ui::rect stats_button{
        {worn_origin.x + ((slot_side + doll_gap) * unit), last_row},
        {worn_at.high.x - (side_pad * unit), last_row + (button_height * unit)},
    };
    if (!shown.chest_shown) {
        const ui::item_state stats_state = slots.item(stats_button);
        ++registered;
        ui::draw_button(on, *skin.atlas, skin.glyphs, stats_button, word("inventory.stats"), stats_state);
        if (stats_state.chosen) {
            chosen.what = inventory_choice::kind::toggle_stats;
        }
    }

    const vec2f bag_origin{bag_at.low.x + (side_pad * unit), bag_at.low.y + (top_pad * unit)};
    for (std::size_t index = 0; index < std::min(shown.bag_open, shown.bag.size()); ++index) {
        const ui::item_state state = cell(
            slot_at(bag_origin, bag_columns, index), shown.bag[index], {},
            {.where = inventory_cell::place::bag, .index = index}
        );
        if (!state.chosen || shown.bag[index].kind == nullptr) {
            continue;
        }
        if (shown.chest_shown) {
            chosen.what = inventory_choice::kind::store;
            chosen.from = {.where = inventory_cell::place::bag, .index = index};
        } else if (shown.bag[index].kind->is_worn()) {
            chosen.what      = inventory_choice::kind::wear;
            chosen.bag_index = index;
        }
    }
    if (shown.chest_shown) {
        const vec2f chest_origin{chest_at.low.x + (side_pad * unit), chest_at.low.y + (top_pad * unit)};
        for (std::size_t index = 0; index < shown.chest.size(); ++index) {
            const ui::item_state state = cell(
                slot_at(chest_origin, bag_columns, index), shown.chest[index], {},
                {.where = inventory_cell::place::chest, .index = index}
            );
            if (state.chosen && shown.chest[index].kind != nullptr) {
                chosen.what = inventory_choice::kind::take;
                chosen.from = {.where = inventory_cell::place::chest, .index = index};
            }
        }
    }
    slots.end();
    std::vector<ui::rect> windows{bag_at};
    windows.push_back(shown.chest_shown ? chest_at : worn_at);

    const std::string_view main_name = word(shown.cls == class_kind::archer ? "stat.agility" : "stat.strength");

    if (look.stats_open && !shown.chest_shown) {
        const std::array<std::pair<std::string, std::string>, 8> rows{{
            {std::string{word("stat.health")}, std::format("{} / {}", shown.health, shown.max_health)},
            {std::string{word("stat.vitality")}, std::format("{:.0f}", shown.vitality)},
            {std::string{word("stat.armor")}, std::format("{:.0f}", shown.armor)},
            {std::string{word("stat.damage")}, std::format("{:.0f}", shown.damage)},
            {std::string{main_name}, std::format("{:.0f}", shown.main_attribute)},
            {std::string{word("stat.crit")}, std::format("{:.0f}%", shown.crit_chance * 100.0f)},
            {std::string{word("stat.load")}, std::format("{:.0f} / {:.0f}", shown.load, shown.capacity)},
            {std::string{word("stat.pace")}, std::format("{:.0f}%", shown.pace * 100.0f)},
        }};
        const float32 height = top_pad + (static_cast<float32>(rows.size()) * row_height) + bottom_pad;
        const ui::rect stats_at{
            {worn_at.low.x - ((window_gap + stats_width) * unit), worn_at.low.y},
            {worn_at.low.x - (window_gap * unit), worn_at.low.y + (height * unit)},
        };
        window(stats_at, word("inventory.stats"));
        windows.push_back(stats_at);
        for (std::size_t index = 0; index < rows.size(); ++index) {
            const float32 row_top = stats_at.low.y + ((top_pad + (static_cast<float32>(index) * row_height)) * unit);
            const ui::rect row{
                {stats_at.low.x + (side_pad * unit), row_top},
                {stats_at.high.x - (side_pad * unit), row_top + (row_height * unit)},
            };
            if (blank != nullptr) {
                on.sprite(*blank, row, index % 2 == 0 ? stripe_light : stripe_dark);
            }
            const bool warns = index + 1 == rows.size() && shown.pace < 1.0f;
            write(rows[index].first, {row.low.x + (4.0f * unit), row.low.y - unit}, plain_text);
            write(
                rows[index].second, {row.high.x - (4.0f * unit) - width_of(rows[index].second), row.low.y - unit},
                warns ? refusal_text : title_text
            );
        }
    }

    if (const auto drop = slots.dropped(); drop && drop->from >= 0 && static_cast<std::size_t>(drop->from) < places.size()) {
        const auto inside = [&](const ui::rect& at) {
            return input.pointer.x >= at.low.x && input.pointer.x < at.high.x && input.pointer.y >= at.low.y &&
                input.pointer.y < at.high.y;
        };
        chosen.from = places[static_cast<std::size_t>(drop->from)];
        if (drop->to >= 0 && static_cast<std::size_t>(drop->to) < places.size()) {
            chosen.what = inventory_choice::kind::move;
            chosen.to   = places[static_cast<std::size_t>(drop->to)];
        } else if (std::ranges::none_of(windows, inside)) {
            chosen.what = inventory_choice::kind::throw_away;
        }
    }

    if (lifted != nullptr) {
        const float32 half = slot_side * 0.5f * unit;
        const ui::rect carried{
            {std::round(input.pointer.x - half), std::round(input.pointer.y - half)},
            {std::round(input.pointer.x + half), std::round(input.pointer.y + half)},
        };
        picture(carried, *lifted, {}, false);
        return chosen;
    }

    std::vector<card_line> card;
    if (focused != nullptr) {
        item_card_lines(skin, *focused, shown.cls, card);
        if (!look.refusal.empty()) {
            card.push_back({std::string{word(look.refusal)}, refusal_text});
        }
    }

    if (!card.empty()) {
        const vec2f size   = item_card_size(on, skin, card);
        const bool hovered = input.pointer.x >= focused_at.low.x && input.pointer.x < focused_at.high.x &&
            input.pointer.y >= focused_at.low.y && input.pointer.y < focused_at.high.y;
        vec2f low = hovered
            ? vec2f{input.pointer.x + (tip_aside * unit), input.pointer.y + (tip_aside * unit)}
            : vec2f{bag_at.low.x, std::max(worn_at.high.y, bag_at.high.y) + (window_gap * unit)};
        low.x = std::round(std::clamp(low.x, 0.0f, std::max(screen.extent.x - size.x, 0.0f)) / unit) * unit;
        low.y = std::round(std::clamp(low.y, 0.0f, std::max(screen.extent.y - size.y, 0.0f)) / unit) * unit;
        draw_item_card(on, skin, card, low);
    }
    return chosen;
}

}  // namespace vw::game
