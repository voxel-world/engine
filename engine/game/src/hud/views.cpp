module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.ui;

namespace vw::game {
namespace {

constexpr float32 mark_lift      = 6.0f;
constexpr float32 number_lift   = 4.0f;
auto key_label(std::string_view name, const ui::text_table& words) -> std::string {
    if (name.empty()) {
        return {};
    }
    const std::string named = std::format("key.{}", name);
    if (words.has(named)) {
        return std::string{words.get(named)};
    }
    std::string upper{name};
    for (char& letter : upper) {
        if (letter >= 'a' && letter <= 'z') {
            letter = static_cast<char>(letter - 'a' + 'A');
        }
    }
    return upper;
}

}  // namespace

// см. docs/ui.md#клавиши-из-привязок
auto label_hud_keys(
    const input_bindings& bindings, const ui::text_table& words
) -> hud_keys {
    hud_keys made;
    for (std::size_t slot = 0; slot < ability_slot_count; ++slot) {
        made.abilities[slot] = key_label(bound_input(bindings, action_of(static_cast<ability_slot>(slot))), words);
    }
    for (std::size_t pocket = 0; pocket < outfit_component::pocket_count; ++pocket) {
        made.pockets[pocket] = key_label(bound_input(bindings, outfit_component::pocket_actions[pocket]), words);
    }
    made.interact = key_label(bound_input(bindings, input_action::interact), words);
    return made;
}

// см. docs/ui.md#нижняя-панель
auto read_combat_panel(
    const ecs::world& w, ecs::entity fighter
) -> combat_panel {
    combat_panel made;
    if (const auto* vigor = w.try_get<health_component>(fighter)) {
        made.health     = vigor->get_health();
        made.max_health = vigor->get_max_health();
    }

    const auto* held = w.try_get<resource_component>(fighter);
    if (held != nullptr) {
        made.resource       = held->get_kind();
        made.resource_value = held->get_value();
        made.resource_max   = held->get_max();
    }

    const ability_states states = abilities_of(w, fighter);
    for (std::size_t slot = 0; slot < states.size(); ++slot) {
        const ability_state& state = states[slot];
        if (!state.held) {
            continue;
        }
        ability_card& one = made.abilities[slot];
        one.held          = true;
        one.icon          = ability_def_of(state.id).icon;
        one.cost          = state.cost;
        one.affordable    = state.affordable;
        one.seconds_left  = state.seconds_left;
        one.seconds_full  = state.seconds_full;
        one.active_left   = state.active_left;
    }

    const auto* kit = w.try_get<fighter_component>(fighter);
    if (kit != nullptr && kit->get_loadout() == loadout::bow) {
        made.arrows = w.system<bow_moves_system>().arrows_left(fighter);
        if (const auto* bow_state = w.try_get<bow_moves_component>(fighter)) {
            made.arrows_short = bow_state->get_dry_seconds_left() > 0.0f;
        }
    }

    if (const auto* outfit = w.try_get<outfit_component>(fighter)) {
        const item_catalog& items = w.system<item_system>().catalog();
        made.pockets_open         = outfit->get_open_pockets();
        for (std::size_t index = 0; index < outfit_component::pocket_count; ++index) {
            if (const auto& held = outfit->get_pocket(index)) {
                made.pockets[index] = {.kind = &items.kind(held->kind), .made = *held};
            }
        }
    }

    if (const auto* stamina = w.try_get<stamina_component>(fighter)) {
        const stamina_tuning& tuning = w.system<stamina_system>().tuning();
        made.stamina_segments        = tuning.segments;
        if (tuning.segment > 0.0f) {
            const auto most = static_cast<float32>(tuning.segments);
            made.stamina    = std::clamp(stamina->get_stamina() / tuning.segment, 0.0f, most);
        }
    }
    const auto* own = w.try_get<guard_component>(fighter);
    if (own != nullptr && own->get_max_durability() > 0.0f) {
        made.guard_share  = std::clamp(own->get_durability() / own->get_max_durability(), 0.0f, 1.0f);
        made.guard_broken = own->is_broken();
        made.guard_shown  = own->is_raised() || own->is_broken() || made.guard_share < 1.0f;
    }
    if (const auto* running = w.try_get<effects_component>(fighter)) {
        for (std::size_t index = 0; index < effect_kind_count; ++index) {
            made.effects[index] = running->is_active(static_cast<effect_kind>(index));
        }
    }
    return made;
}

// см. docs/ui.md#полосы-над-существами
auto read_creature_marks(
    ecs::world& w, ecs::entity viewer, std::vector<creature_mark>& into
) -> void {
    into.clear();
    w.for_each<health_component, body_status_component, ecs::transform_component>(
        [&](ecs::entity ent, const health_component& vigor, const body_status_component& body,
            const ecs::transform_component& placed) {
            if (body.is_dead() || vigor.is_spent() || vigor.get_max_health() <= 0) {
                return;
            }
            creature_mark made;
            made.has_bars = ent != viewer;
            const auto* side    = w.try_get<faction_component>(ent);
            const auto* watcher = w.try_get<faction_component>(viewer);
            made.is_ally        = side != nullptr && watcher != nullptr &&
                side->get_faction() == watcher->get_faction();
            made.health_share =
                static_cast<float32>(vigor.get_health()) / static_cast<float32>(vigor.get_max_health());

            const auto* guard = w.try_get<guard_component>(ent);
            if (guard != nullptr && guard->get_max_durability() > 0.0f) {
                made.guard_broken = guard->is_broken();
                made.guard_share  = std::clamp(guard->get_durability() / guard->get_max_durability(), 0.0f, 1.0f);
                made.has_guard    = made.guard_broken || made.guard_share < 1.0f;
            }
            made.stunned = w.system<effects_system>().is_held_still(ent);

            const auto* mind   = w.try_get<brain_component>(ent);
            const bool engaged = mind != nullptr && mind->get_state() != brain_state::idle &&
                mind->get_target().is_valid();
            const bool touched = engaged || made.has_guard || made.health_share < 1.0f;
            if (!made.stunned && (!made.has_bars || !touched)) {
                return;
            }

            float32 top = 0.0f;
            if (const auto* box = ecs::body_box_of(w, ent)) {
                top = box->position.y + (box->size.y * 0.5f);
            }
            made.anchor = placed.get_shown_position() + vec3f{0.0f, top + mark_lift, 0.0f};
            into.push_back(made);
        }
    );
}

// см. docs/ui.md#числа-урона
auto remember_blows(
    ecs::world& w, ecs::entity viewer, hud_memory& memory, float32 delta_time
) -> void {
    for (damage_number& one : memory.numbers) {
        one.age += delta_time;
    }
    std::erase_if(memory.numbers, [](const damage_number& one) { return one.age >= damage_number::life_seconds; });

    for (const blow_outcome& outcome : w.tick_events<blow_outcome>(memory.blow_cursor)) {
        const bool dealt = outcome.attacker == viewer && outcome.target != viewer;
        const bool taken = outcome.target == viewer;
        if ((!dealt && !taken) || outcome.result == blow_result::ignored) {
            continue;
        }
        const bool held_off = outcome.result == blow_result::blocked || outcome.result == blow_result::parried;
        if (outcome.damage <= 0 && !held_off) {
            continue;
        }

        damage_number made;
        made.amount = outcome.damage;
        made.at     = outcome.point + vec3f{0.0f, number_lift, 0.0f};
        if (math::length(outcome.point) <= math::epsilon) {
            if (const auto* placed = w.try_get<ecs::transform_component>(outcome.target)) {
                const auto* box   = ecs::body_box_of(w, outcome.target);
                const float32 top = box != nullptr ? box->position.y + (box->size.y * 0.5f) : 0.0f;
                made.at = placed->get_shown_position() + vec3f{0.0f, top, 0.0f};
            }
        }
        if (held_off && outcome.damage <= 0) {
            made.look = damage_look::blocked;
        } else if (taken) {
            made.look = damage_look::taken;
        } else if (outcome.crit) {
            made.look = damage_look::crit;
        }
        made.lane = static_cast<int32>(memory.shown_count % 3) - 1;
        ++memory.shown_count;
        memory.numbers.push_back(made);
    }
}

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

// см. docs/ui.md#подсказка-подбора
auto read_pickup_hint(
    ecs::world& w, ecs::entity viewer, ecs::entity focus
) -> pickup_hint {
    pickup_hint hint;
    if (focus.is_valid() && w.has<chest_component>(focus)) {
        hint.opens = true;
        hint.shown = true;
        return hint;
    }
    const auto* lying = focus.is_valid() ? w.try_get<dropped_component>(focus) : nullptr;
    if (lying == nullptr) {
        return hint;
    }
    const auto& outfit = w.system<outfit_system>();
    hint.thing         = {.kind = &w.system<item_system>().catalog().kind(lying->get_thing().kind), .made = lying->get_thing()};
    hint.fits          = outfit.room_for(viewer, lying->get_thing()) > 0;
    hint.shown         = true;
    if (const auto* own = w.try_get<class_component>(viewer)) {
        hint.attribute = w.system<fighter_system>().classes().get(own->get_kind()).gear.attribute;
    }
    return hint;
}

}  // namespace vw::game
