module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.ui;

namespace vw::game {

namespace {

constexpr float32 window_pad   = 12.0f;
constexpr float32 part_gap     = 20.0f;
constexpr float32 divider_width = 2.0f;
constexpr float32 row_gap      = 8.0f;
constexpr float32 pair_gap     = 12.0f;
constexpr float32 bag_drop     = 10.0f;
constexpr float32 load_height  = 18.0f;
constexpr float32 load_room    = 1.25f;
constexpr float32 sign_column  = 12.0f;
constexpr float32 sign_gap     = 2.0f;
constexpr float32 tab_width    = 12.0f;
constexpr float32 tab_height   = 22.0f;
constexpr float32 tab_drop     = 8.0f;
constexpr float32 scroll_width = 3.0f;
constexpr float32 scroll_gap   = 2.0f;
constexpr float32 slot_side    = 32.0f;
constexpr float32 slot_gap     = 4.0f;
constexpr float32 window_gap   = 10.0f;
constexpr float32 line_height  = 12.0f;
constexpr float32 row_height   = 13.0f;
constexpr float32 doll_gap     = 6.0f;
constexpr float32 doll_zoom    = 1.3f;
constexpr float32 doll_turns_across = 1.0f;
constexpr float32 doll_pitch_most = 18.0f;
constexpr float32 doll_pitch_reach = 0.3f;
constexpr float32 stats_width  = 132.0f;
constexpr float32 tip_pad      = 6.0f;
constexpr float32 tip_aside    = 10.0f;
constexpr float32 model_inset  = 2.0f;
constexpr float32 edge_room    = 4.0f;
constexpr std::size_t armour_rows = 3;
constexpr std::size_t bag_columns  = 4;

constexpr color title_text{250, 224, 136, 255};
constexpr color plain_text{226, 222, 208, 255};
constexpr color faint_text{150, 150, 164, 255};
constexpr color refusal_text{232, 96, 88, 255};
constexpr color empty_hint{70, 66, 82, 255};
constexpr color locked_pocket{84, 84, 96, 255};
constexpr color locked_sign{150, 150, 164, 255};
constexpr color divider{56, 54, 70, 255};
constexpr color load_tick{16, 14, 20, 255};
constexpr color stripe_light{52, 50, 66, 255};
constexpr color stripe_dark{40, 38, 52, 255};
constexpr std::array<color, item_rarity_count> rarity_tint{
    color{226, 222, 208, 255},
    color{140, 220, 120, 255},
    color{124, 188, 246, 255},
};
constexpr std::array<std::string_view, item_slot_count> empty_icons{
    "slot_head", "slot_body", "slot_hands", "slot_feet", "slot_weapon", "slot_offhand", "slot_back",
};
constexpr std::array<item_slot, item_slot_count> worn_order{
    item_slot::head, item_slot::body, item_slot::hands, item_slot::back,
    item_slot::feet, item_slot::weapon, item_slot::offhand,
};
constexpr std::string_view pocket_hint = "slot_pocket";

}  // namespace

auto tint_of(item_rarity rarity) -> color {
    return rarity_tint[std::to_underlying(rarity)];
}

// см. docs/ui.md#карточка-вещи
auto item_card_lines(
    const hud_skin& skin, const item_entry& shown, attribute_kind wearer, std::vector<card_line>& into
) -> void {
    if (shown.kind == nullptr) {
        return;
    }
    const auto word = [&](std::string_view key) -> std::string_view {
        return skin.words != nullptr ? skin.words->get(key) : key;
    };
    const item& made                 = shown.made;
    const bool agile                 = made.attribute == attribute_kind::agility;
    const std::string_view main_name = word(agile ? "stat.agility" : "stat.strength");
    const bool foreign = wearer != attribute_kind::none && (wearer == attribute_kind::agility) != agile;
    const item_template& kind        = *shown.kind;
    const color bonus                = rarity_tint[1];
    into.push_back({std::string{word(std::format("item.{}", kind.id))}, rarity_tint[std::to_underlying(made.rarity)]});
    const bool loose = !kind.is_worn();
    if (loose) {
        into.push_back({std::format("{} {} / {}", word("stat.count"), made.count, kind.stack.bag), faint_text});
    } else {
        into.push_back({
            std::format(
                "{} {} {}", word("stat.tier"), kind.stats.tier, word(std::format("rarity.{}", name_of(made.rarity)))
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
    if (kind.stats.vitality > 0.0f) {
        into.push_back({std::format("{} {:.0f}", word("stat.vitality"), kind.stats.vitality), plain_text});
    }
    if (kind.wear.capacity > 0) {
        into.push_back({std::format("{} +{}", word("stat.slots"), kind.wear.capacity), plain_text});
    }
    if (made.main_attribute > 0) {
        const color tint = foreign ? faint_text : bonus;
        into.push_back({std::format("+{} {}", made.main_attribute, main_name), tint});
    }
    if (made.vitality_bonus > 0) {
        into.push_back({std::format("+{} {}", made.vitality_bonus, word("stat.vitality")), bonus});
    }
    if (made.crit_chance > 0.0f) {
        into.push_back({std::format("{} +{:.0f}%", word("stat.crit"), made.crit_chance * 100.0f), bonus});
    }
    const float32 weight = kind.stats.weight * static_cast<float32>(made.count);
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

auto draw_item_picture(
    ui::canvas& on, const hud_skin& skin, const inventory_models& models, const ui::rect& at, const item_entry& held,
    std::string_view hint, bool spinning
) -> void {
    if (skin.atlas == nullptr) {
        return;
    }
    const float32 unit = on.shown().units(1.0f);
    std::array<char, 64> name{};
    std::string_view icon_name = hint;
    if (held.kind != nullptr) {
        const auto written = std::format_to_n(name.data(), name.size(), "item_{}", held.kind->id);
        icon_name          = {name.data(), static_cast<std::size_t>(written.out - name.data())};
    }
    const showcase_shape* shape = nullptr;
    if (held.kind != nullptr && models.pieces != nullptr && held.made.kind < models.shapes.size() &&
        !models.shapes[held.made.kind].is_empty()) {
        shape = &models.shapes[held.made.kind];
    }
    if (shape != nullptr) {
        const float32 inset = model_inset * unit;
        const ui::rect inner{{at.low.x + inset, at.low.y + inset}, {at.high.x - inset, at.high.y - inset}};
        const item_showcase& posed = held.kind->looks.showcase;
        place_showcase(
            *shape,
            {
                .yaw_degrees   = posed.yaw_degrees + (spinning ? models.spin_degrees : 0.0f),
                .pitch_degrees = posed.pitch_degrees,
                .roll_degrees  = posed.roll_degrees,
            },
            inner, *models.pieces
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
        on.text(
            *skin.glyphs, amount,
            {std::round(at.high.x - size.x - (3.0f * unit)), std::round(at.high.y - size.y - unit)},
            {.fill = title_text}
        );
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

constexpr float32 weapons_width = (4.0f * slot_side) + (2.0f * slot_gap) + pair_gap;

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
    const item_catalog& items = w.system<item_system>().catalog();
    const auto entry = [&](const std::optional<item>& held) {
        return held ? item_entry{.kind = &items.kind(held->kind), .made = *held} : item_entry{};
    };
    for (std::size_t index = 0; index < item_slot_count; ++index) {
        made.worn[index] = entry(outfit->get_worn(static_cast<item_slot>(index)));
    }
    made.pockets_open = outfit->get_open_pockets();
    for (std::size_t index = 0; index < outfit_component::pocket_count; ++index) {
        made.pockets[index] = entry(outfit->get_pocket(index));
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
    made.loaded_from = w.system<item_system>().character().loaded_from;
    made.pace     = outfit->get_pace();
    made.vitality = outfit->get_vitality();
    if (const auto* own = w.try_get<class_component>(fighter)) {
        made.attribute = w.system<fighter_system>().classes().get(own->get_kind()).gear.attribute;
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
    auto& chests = w.system<chest_system>();
    const inventory_cell& from = chosen.from;
    const inventory_cell& to   = chosen.to;
    const auto slot_of         = [](const inventory_cell& cell) { return static_cast<item_slot>(cell.index); };

    switch (chosen.what) {
        case inventory_choice::kind::wear: return outfit.wear(fighter, chosen.bag_index);
        case inventory_choice::kind::take_off: return outfit.take_off(fighter, chosen.slot);
        case inventory_choice::kind::take:
            if (chests.take(fighter, chest, chosen.from.index) == 0) {
                return std::unexpected{wear_refusal::no_room};
            }
            return {};
        case inventory_choice::kind::store:
            if (chests.store(fighter, chosen.from.index, chest) == 0) {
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
                gone = chests.take_out(chest, from.index);
            } else if (from.where == place::pocket) {
                gone = outfit.discard_pocket(fighter, from.index);
            }
            if (gone) {
                static_cast<void>(w.system<ground_item_system>().toss(fighter, *gone));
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
        if (!there || w.system<item_system>().catalog().kind(there->kind).wear.slot != slot_of(to)) {
            return std::unexpected{wear_refusal::not_worn};
        }
        return outfit.wear(fighter, from.index);
    } else if (from.where == place::worn && to.where == place::bag) {
        return outfit.take_off(fighter, slot_of(from), to.index);
    } else if (from.where == place::bag && to.where == place::chest) {
        if (chests.store(fighter, from.index, chest, to.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::worn && to.where == place::chest) {
        if (chests.store(fighter, slot_of(from), chest, to.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::chest && to.where == place::bag) {
        if (chests.take(fighter, chest, from.index, to.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::chest && to.where == place::worn) {
        if (chests.take(fighter, chest, from.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::chest && to.where == place::chest) {
        static_cast<void>(chests.shift(chest, from.index, to.index));
    } else if (from.where == place::bag && to.where == place::pocket) {
        return outfit.stow(fighter, from.index, to.index);
    } else if (from.where == place::pocket && to.where == place::bag) {
        return outfit.unstow(fighter, from.index, to.index);
    } else if (from.where == place::pocket && to.where == place::pocket) {
        return outfit.shift_pocket(fighter, from.index, to.index);
    } else if (from.where == place::worn && to.where == place::pocket) {
        return std::unexpected{wear_refusal::not_pocketable};
    } else if (from.where == place::pocket && to.where == place::worn) {
        return std::unexpected{wear_refusal::not_worn};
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
    chosen.stats_first = look.stats_first;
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
    const auto inside = [&](const ui::rect& at) {
        return input.pointer.x >= at.low.x && input.pointer.x < at.high.x && input.pointer.y >= at.low.y &&
            input.pointer.y < at.high.y;
    };
    const auto sprite_size = [&](const ui::region& one) {
        return vec2f{unit * static_cast<float32>(one.size.x), unit * static_cast<float32>(one.size.y)};
    };

    if (const auto* veil = skin.atlas->find("veil")) {
        on.sprite(*veil, {{0.0f, 0.0f}, screen.extent});
    }

    const auto* frame      = skin.atlas->find("window");
    const auto* blank      = skin.atlas->find("blank");
    const auto* knot       = skin.atlas->find("window_knot");
    const auto* plain_slot = skin.atlas->find("slot");
    const auto* focus_slot = skin.atlas->find("slot_focus");

    const auto window = [&](const ui::rect& at) {
        if (frame != nullptr) {
            on.frame(*frame, at);
        }
        if (knot != nullptr) {
            on.sprite(*knot, ui::place_in(at, ui::anchor::bottom, sprite_size(*knot), {0.0f, -unit}));
        }
    };

    const bool gear              = !shown.chest_shown;
    const std::size_t chest_rows = (shown.chest.size() + bag_columns - 1) / bag_columns;
    const float32 gear_height    = grid_height(armour_rows) + row_gap + slot_side + row_gap + load_height;
    const float32 carry_width    = grid_width(bag_columns);
    const float32 carry_most     = slot_side + bag_drop + grid_height(shown.bag.size() / bag_columns);
    const float32 inner_width    = gear ? (weapons_width * 2.0f) + part_gap : carry_width;
    const float32 inner_height   = gear ? std::max(gear_height, carry_most) : carry_most;
    const float32 window_width   = inner_width + (window_pad * 2.0f);
    const float32 window_height  = inner_height + (window_pad * 2.0f);
    const float32 chest_width    = carry_width + (window_pad * 2.0f);
    const float32 chest_height   = grid_height(chest_rows) + (window_pad * 2.0f);
    const float32 whole          = window_width + (gear ? 0.0f : window_gap + chest_width);
    const float32 left           = std::max(
        std::round(((screen.extent.x / unit) - whole) * 0.5f),
        gear ? stats_width + tab_width + edge_room : edge_room
    );
    const float32 top = std::round(((screen.extent.y / unit) - std::max(window_height, gear ? 0.0f : chest_height)) * 0.5f);

    const ui::rect window_at{{left * unit, top * unit}, {(left + window_width) * unit, (top + window_height) * unit}};
    const ui::rect chest_at{
        {window_at.high.x + (window_gap * unit), top * unit},
        {window_at.high.x + ((window_gap + chest_width) * unit), (top + chest_height) * unit},
    };
    const ui::rect stats_at{
        {window_at.low.x - (stats_width * unit), window_at.low.y}, {window_at.low.x, window_at.high.y}
    };
    window(window_at);
    if (!gear) {
        window(chest_at);
    }

    const vec2f gear_origin{window_at.low.x + (window_pad * unit), window_at.low.y + (window_pad * unit)};
    const vec2f carry_origin{
        gear_origin.x + (gear ? std::round(weapons_width + part_gap + ((weapons_width - carry_width) * 0.5f)) * unit : 0.0f),
        gear_origin.y
    };
    if (gear && blank != nullptr) {
        const float32 middle = gear_origin.x + std::round(weapons_width + ((part_gap - divider_width) * 0.5f)) * unit;
        on.sprite(
            *blank, {{middle, gear_origin.y}, {middle + (divider_width * unit), window_at.high.y - (window_pad * unit)}},
            divider
        );
    }

    const item_entry* focused = nullptr;
    ui::rect focused_at{};
    const item_entry* lifted  = nullptr;
    std::array<inventory_cell, inventory_cell_count> places{};
    std::size_t registered = 0;

    slots.begin(input);
    const auto slot_at = [&](vec2f origin, std::size_t columns, std::size_t index, float32 between) {
        const auto column = static_cast<float32>(index % columns);
        const auto row    = static_cast<float32>(index / columns);
        const vec2f low{
            origin.x + (column * (slot_side + between) * unit), origin.y + (row * (slot_side + between) * unit)
        };
        return ui::rect{low, {low.x + (slot_side * unit), low.y + (slot_side * unit)}};
    };
    const auto picture = [&](const ui::rect& at, const item_entry& held, std::string_view hint, bool spinning) {
        draw_item_picture(on, skin, look.models, at, held, hint, spinning);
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

    if (gear) {
        const ui::rect tab{
            {(look.stats_open ? stats_at.low.x : window_at.low.x) - (tab_width * unit), window_at.low.y + (tab_drop * unit)},
            {look.stats_open ? stats_at.low.x : window_at.low.x, window_at.low.y + ((tab_drop + tab_height) * unit)},
        };
        const ui::item_state tab_state = slots.item(tab);
        ++registered;
        ui::draw_button(on, *skin.atlas, skin.glyphs, tab, {}, tab_state);
        if (const auto* arrow = skin.atlas->find(look.stats_open ? "arrow_right" : "arrow_left")) {
            on.sprite(*arrow, ui::place_in(tab, ui::anchor::centre, sprite_size(*arrow)));
        }
        if (tab_state.chosen) {
            chosen.what = inventory_choice::kind::toggle_stats;
        }

        const float32 down = slot_side + slot_gap;
        const float32 far  = weapons_width - slot_side;
        const float32 pair = std::round((weapons_width - grid_width(2)) * 0.5f);
        const float32 arms = grid_height(armour_rows) + row_gap;
        const auto worn_spot = [&](item_slot one) -> vec2f {
            switch (one) {
            case item_slot::head: return {0.0f, 0.0f};
            case item_slot::body: return {0.0f, down};
            case item_slot::hands: return {0.0f, down * 2.0f};
            case item_slot::back: return {far, 0.0f};
            case item_slot::feet: return {far, down};
            case item_slot::weapon: return {pair, arms};
            case item_slot::offhand: return {pair + down, arms};
            default: return {0.0f, 0.0f};
            }
        };

        const ui::rect doll_at{
            {gear_origin.x + ((slot_side + doll_gap) * unit), gear_origin.y},
            {gear_origin.x + ((far - doll_gap) * unit), gear_origin.y + (grid_height(armour_rows) * unit)},
        };
        if (plain_slot != nullptr) {
            on.frame(*plain_slot, doll_at);
        }
        if (look.models.doll != nullptr && look.models.pieces != nullptr && !look.models.doll->is_empty()) {
            const float32 inset = model_inset * unit;
            const ui::rect inner{
                {doll_at.low.x + inset, doll_at.low.y + inset}, {doll_at.high.x - inset, doll_at.high.y - inset}
            };
            const vec2f middle  = (doll_at.low + doll_at.high) * 0.5f;
            const float32 aside = (input.pointer.x - middle.x) / screen.extent.x;
            const float32 above = std::clamp((middle.y - input.pointer.y) / (doll_pitch_reach * screen.extent.y), -1.0f, 1.0f);
            place_showcase(
                *look.models.doll,
                {
                    .yaw_degrees   = -aside * doll_turns_across * 360.0f,
                    .pitch_degrees = above * doll_pitch_most,
                    .zoom          = doll_zoom,
                },
                inner, *look.models.pieces
            );
            on.showcase(inner);
        }

        for (const item_slot one : worn_order) {
            const auto index  = static_cast<std::size_t>(std::to_underlying(one));
            const vec2f spot  = worn_spot(one);
            const vec2f low{gear_origin.x + (spot.x * unit), gear_origin.y + (spot.y * unit)};
            const ui::item_state state = cell(
                {low, {low.x + (slot_side * unit), low.y + (slot_side * unit)}}, shown.worn[index], empty_icons[index],
                {.where = inventory_cell::place::worn, .index = index}
            );
            if (state.chosen && shown.worn[index].kind != nullptr) {
                chosen.what = inventory_choice::kind::take_off;
                chosen.slot = one;
            }
        }

        const float32 load_top = gear_origin.y + ((arms + slot_side + row_gap) * unit);
        const ui::rect load_at{
            {gear_origin.x + ((sign_column + sign_gap) * unit), load_top},
            {gear_origin.x + (weapons_width * unit), load_top + (load_height * unit)},
        };
        if (const auto* sign = skin.atlas->find("icon_weight")) {
            on.sprite(*sign, ui::place_in(load_at, ui::anchor::left, sprite_size(*sign), {-sprite_size(*sign).x - (sign_gap * unit), 0.0f}));
        }
        const float32 share     = shown.capacity > 0.0f ? shown.load / shown.capacity : 0.0f;
        const bool overloaded   = share > 1.0f;
        const float32 limit_at  = 1.0f / load_room;
        const auto* load_frame  = skin.atlas->find("bar");
        const auto* load_fill   = skin.atlas->find(
            overloaded ? "fill_health" : (share > shown.loaded_from ? "fill_rage" : "fill_load")
        );
        if (load_frame != nullptr && load_fill != nullptr) {
            on.bar(*load_frame, *load_fill, load_at, std::min(share * limit_at, 1.0f));
            if (blank != nullptr) {
                const ui::rect inner = load_at.shrunk(
                    unit * static_cast<float32>(load_frame->border.left), unit * static_cast<float32>(load_frame->border.top),
                    unit * static_cast<float32>(load_frame->border.right),
                    unit * static_cast<float32>(load_frame->border.bottom)
                );
                const float32 at = inner.low.x + (std::round(inner.width() * limit_at / unit) * unit);
                on.sprite(*blank, {{at, inner.low.y}, {at + unit, inner.high.y}}, load_tick);
            }
        }
        if (skin.glyphs != nullptr) {
            const std::string amount = std::format("{:.0f} / {:.0f}", shown.load, shown.capacity);
            const vec2f size         = on.measure(skin.glyphs->source(), amount);
            on.text(*skin.glyphs, amount, ui::place_in(load_at, ui::anchor::centre, size).low, {});
        }
    }

    for (std::size_t index = 0; index < outfit_component::pocket_count; ++index) {
        const ui::rect at = slot_at(carry_origin, outfit_component::pocket_count, index, slot_gap);
        if (index >= shown.pockets_open) {
            if (plain_slot != nullptr) {
                on.frame(*plain_slot, at, locked_pocket);
            }
            if (const auto* lock = skin.atlas->find("icon_lock")) {
                on.sprite(*lock, ui::place_in(at, ui::anchor::centre, sprite_size(*lock)), locked_sign);
            }
            continue;
        }
        const ui::item_state state =
            cell(at, shown.pockets[index], pocket_hint, {.where = inventory_cell::place::pocket, .index = index});
        if (state.chosen && shown.pockets[index].kind != nullptr) {
            chosen.what = inventory_choice::kind::move;
            chosen.from = {.where = inventory_cell::place::pocket, .index = index};
            chosen.to   = {.where = inventory_cell::place::bag, .index = shown.bag_open};
        }
    }

    const vec2f bag_origin{carry_origin.x, carry_origin.y + ((slot_side + bag_drop) * unit)};
    for (std::size_t index = 0; index < std::min(shown.bag_open, shown.bag.size()); ++index) {
        const ui::item_state state = cell(
            slot_at(bag_origin, bag_columns, index, slot_gap), shown.bag[index], {},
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
        } else if (shown.bag[index].kind->stack.pocket > 0) {
            std::optional<std::size_t> pocket;
            for (std::size_t one = 0; one < shown.pockets_open && !pocket; ++one) {
                const item_entry& there = shown.pockets[one];
                if (there.kind == shown.bag[index].kind && there.made.count < there.kind->stack.pocket) {
                    pocket = one;
                }
            }
            for (std::size_t one = 0; one < shown.pockets_open && !pocket; ++one) {
                if (shown.pockets[one].kind == nullptr) {
                    pocket = one;
                }
            }
            if (pocket) {
                chosen.what = inventory_choice::kind::move;
                chosen.from = {.where = inventory_cell::place::bag, .index = index};
                chosen.to   = {.where = inventory_cell::place::pocket, .index = *pocket};
            }
        }
    }
    if (shown.chest_shown) {
        const vec2f chest_origin{chest_at.low.x + (window_pad * unit), chest_at.low.y + (window_pad * unit)};
        for (std::size_t index = 0; index < shown.chest.size(); ++index) {
            const ui::item_state state = cell(
                slot_at(chest_origin, bag_columns, index, slot_gap), shown.chest[index], {},
                {.where = inventory_cell::place::chest, .index = index}
            );
            if (state.chosen && shown.chest[index].kind != nullptr) {
                chosen.what = inventory_choice::kind::take;
                chosen.from = {.where = inventory_cell::place::chest, .index = index};
            }
        }
    }
    slots.end();
    std::vector<ui::rect> windows{window_at};
    if (!gear) {
        windows.push_back(chest_at);
    }

    // см. docs/ui.md#характеристики
    if (look.stats_open && gear) {
        const std::string_view main_name = word(shown.attribute == attribute_kind::agility ? "stat.agility" : "stat.strength");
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
        window(stats_at);
        windows.push_back(stats_at);

        const float32 list_height = (stats_at.height() / unit) - (window_pad * 2.0f);
        const auto fits = static_cast<std::size_t>(std::max(std::floor(list_height / row_height), 1.0f));
        const std::size_t most_first = rows.size() > fits ? rows.size() - fits : 0;
        auto first = static_cast<int64>(std::min(look.stats_first, most_first));
        if (inside(stats_at) && input.wheel != 0.0f) {
            first -= static_cast<int64>(std::lround(input.wheel));
        }
        chosen.stats_first = static_cast<std::size_t>(std::clamp<int64>(first, 0, static_cast<int64>(most_first)));
        const bool scrolls = most_first > 0;

        const ui::rect list{
            {stats_at.low.x + (window_pad * unit), stats_at.low.y + (window_pad * unit)},
            {stats_at.high.x - ((window_pad + (scrolls ? scroll_width + scroll_gap : 0.0f)) * unit),
             stats_at.high.y - (window_pad * unit)},
        };
        const std::size_t last = std::min(rows.size(), chosen.stats_first + fits);
        for (std::size_t index = chosen.stats_first; index < last; ++index) {
            const float32 row_top =
                list.low.y + (static_cast<float32>(index - chosen.stats_first) * row_height * unit);
            const ui::rect row{{list.low.x, row_top}, {list.high.x, row_top + (row_height * unit)}};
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
        if (scrolls && blank != nullptr) {
            const ui::rect track{
                {list.high.x + (scroll_gap * unit), list.low.y}, {list.high.x + ((scroll_gap + scroll_width) * unit), list.high.y}
            };
            on.sprite(*blank, track, stripe_dark);
            const float32 whole_rows = static_cast<float32>(rows.size());
            const float32 thumb_top  = std::round(track.height() * static_cast<float32>(chosen.stats_first) / whole_rows / unit) * unit;
            const float32 thumb_tall = std::round(track.height() * static_cast<float32>(fits) / whole_rows / unit) * unit;
            on.sprite(*blank, {{track.low.x, track.low.y + thumb_top}, {track.high.x, track.low.y + thumb_top + thumb_tall}}, faint_text);
        }
    }

    if (const auto drop = slots.dropped(); drop && drop->from >= 0 && static_cast<std::size_t>(drop->from) < places.size()) {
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
        item_card_lines(skin, *focused, shown.attribute, card);
        if (!look.refusal.empty()) {
            card.push_back({std::string{word(look.refusal)}, refusal_text});
        }
    }

    if (!card.empty()) {
        const vec2f size   = item_card_size(on, skin, card);
        const bool hovered = inside(focused_at);
        if (slots.by_pointer() && !hovered) {
            return chosen;
        }
        vec2f low = hovered
            ? vec2f{input.pointer.x + (tip_aside * unit), input.pointer.y + (tip_aside * unit)}
            : vec2f{window_at.low.x, std::max(window_at.high.y, gear ? 0.0f : chest_at.high.y) + (window_gap * unit)};
        low.x = std::round(std::clamp(low.x, 0.0f, std::max(screen.extent.x - size.x, 0.0f)) / unit) * unit;
        low.y = std::round(std::clamp(low.y, 0.0f, std::max(screen.extent.y - size.y, 0.0f)) / unit) * unit;
        draw_item_card(on, skin, card, low);
    }
    return chosen;
}

}  // namespace vw::game
