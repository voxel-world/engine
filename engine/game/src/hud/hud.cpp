module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.ui;

namespace vw::game {

namespace {

constexpr float32 gap            = 4.0f;
constexpr float32 slot_side      = 24.0f;
constexpr float32 bar_width      = 60.0f;
constexpr float32 bar_height     = 18.0f;
constexpr float32 keycap_height  = 11.0f;
constexpr float32 keycap_width   = 9.0f;
constexpr float32 keycap_overlap = 3.0f;
constexpr float32 dodge_length   = 28.0f;
constexpr float32 dodge_height   = 6.0f;
constexpr float32 dodge_gap      = 2.0f;
constexpr float32 dodge_aside    = 8.0f;
constexpr float32 edge_margin    = 4.0f;
constexpr float32 mark_width     = 28.0f;
constexpr float32 mark_height    = 5.0f;
constexpr float32 mark_lift      = 6.0f;
constexpr float32 own_guard_gap = 2.0f;

constexpr float32 slots_lift = -(edge_margin + keycap_height - keycap_overlap);
constexpr float32 bars_lift  = slots_lift - slot_side - gap;

constexpr color dimmed{150, 150, 164, 255};
constexpr color absent{84, 84, 96, 255};
constexpr color key_text{226, 222, 208, 255};
constexpr color broken_guard{232, 96, 88, 255};

using number_buffer = std::array<char, 32>;

auto whole(number_buffer& into, std::size_t from, float32 value) -> std::size_t {
    const auto rounded = static_cast<int64>(std::lround(value));
    const auto written = std::to_chars(into.data() + from, into.data() + into.size(), rounded);
    return static_cast<std::size_t>(written.ptr - into.data());
}

auto number(number_buffer& into, float32 value, std::string_view lead = {}) -> std::string_view {
    const std::size_t from = lead.copy(into.data(), into.size());
    return {into.data(), whole(into, from, value)};
}

auto pair_of(number_buffer& into, float32 value, float32 most) -> std::string_view {
    constexpr std::string_view between = " / ";
    std::size_t at = whole(into, 0, value);
    at += between.copy(into.data() + at, into.size() - at);
    return {into.data(), whole(into, at, most)};
}

}  // namespace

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

    const auto* waits = w.try_get<cooldown_component>(fighter);
    const auto card   = [&](ability_slot slot, std::string_view icon, float32 cost) {
        ability_card& one = made.abilities[std::to_underlying(slot)];
        one.held          = true;
        one.icon          = icon;
        one.cost          = cost;
        one.affordable    = held == nullptr || cost <= 0.0f || held->get_value() >= cost;
        if (waits != nullptr) {
            one.seconds_left = waits->get_seconds_left(slot);
            one.seconds_full = waits->get_seconds_full(slot);
        }
    };

    const auto* kit = w.try_get<fighter_component>(fighter);
    if (kit != nullptr && kit->get_loadout() == loadout::melee) {
        const sword_tuning& sword = w.system<sword_moves_system>().tuning();
        card(ability_slot::first, "icon_whirl", sword.whirl_cost);
        card(ability_slot::second, "icon_pommel", sword.pommel_cost);
        const auto* hands = w.try_get<equipment_component>(fighter);
        if (hands != nullptr && hands->get_item_entity(hand_side::left).is_valid()) {
            card(ability_slot::third, "icon_charge", -w.system<shield_moves_system>().tuning().charge_gain);
        }
    } else if (kit != nullptr && kit->get_loadout() == loadout::bow) {
        const bow_tuning& bow = w.system<bow_moves_system>().tuning();
        card(ability_slot::first, "icon_volley", bow.volley_cost);
        card(ability_slot::second, "icon_pin", bow.pin_cost);
        card(ability_slot::third, "icon_backstep", bow.backstep_cost);
    }

    if (const auto* dodge = w.try_get<dodge_component>(fighter)) {
        const dodge_tuning& tuning = w.system<dodge_system>().tuning();
        made.most_dodge_charges    = tuning.dodge_charges;
        made.dodge_charges         = std::min(dodge->get_dodge_charges(), tuning.dodge_charges);
        const float32 left         = dodge->get_dodge_recharge_left();
        if (left > 0.0f && tuning.dodge_recharge_seconds > 0.0f) {
            made.dodge_recharge_share = std::clamp(1.0f - (left / tuning.dodge_recharge_seconds), 0.0f, 1.0f);
        }
    }
    const auto* own = w.try_get<guard_component>(fighter);
    if (own != nullptr && own->get_max_durability() > 0.0f) {
        made.guard_share  = std::clamp(own->get_durability() / own->get_max_durability(), 0.0f, 1.0f);
        made.guard_broken = own->is_broken();
        made.guard_shown  = own->is_raised() || own->is_broken() || made.guard_share < 1.0f;
    }
    return made;
}

// см. docs/ui.md#полосы-над-существами
auto read_creature_marks(
    ecs::world& w, ecs::entity viewer, std::vector<creature_mark>& into
) -> void {
    into.clear();
    w.for_each<health_component, humanoid_component, ecs::transform_component>(
        [&](ecs::entity ent, const health_component& vigor, const humanoid_component& body,
            const ecs::transform_component& placed) {
            if (ent == viewer || body.is_dead() || vigor.is_spent() || vigor.get_max_health() <= 0) {
                return;
            }
            creature_mark made;
            made.health_share =
                static_cast<float32>(vigor.get_health()) / static_cast<float32>(vigor.get_max_health());

            const auto* guard = w.try_get<guard_component>(ent);
            if (guard != nullptr && guard->get_max_durability() > 0.0f) {
                made.guard_broken = guard->is_broken();
                made.guard_share  = std::clamp(guard->get_durability() / guard->get_max_durability(), 0.0f, 1.0f);
                made.has_guard    = made.guard_broken || made.guard_share < 1.0f;
            }
            made.stunned = body.get_stun_seconds_left() > 0.0f;

            const auto* mind   = w.try_get<brain_component>(ent);
            const bool engaged = mind != nullptr && mind->get_state() != brain_state::idle &&
                mind->get_target().is_valid();
            if (!engaged && !made.has_guard && !made.stunned && made.health_share >= 1.0f) {
                return;
            }

            float32 top = 0.0f;
            if (const auto* box = w.try_get<ecs::box_collider_component>(ent)) {
                top = box->get_offset().y + (box->get_extents().y * 0.5f);
            }
            made.anchor = placed.get_shown_position() + vec3f{0.0f, top + mark_lift, 0.0f};
            into.push_back(made);
        }
    );
}

auto draw_creature_marks(
    ui::canvas& on, const hud_skin& skin, const hud_view& view, std::span<const creature_mark> marks
) -> void {
    if (skin.atlas == nullptr) {
        return;
    }
    const auto* frame  = skin.atlas->find("mark_bar");
    const auto* health = skin.atlas->find("mark_health");
    const auto* guard  = skin.atlas->find("mark_guard");
    const auto* stun   = skin.atlas->find("icon_stun");
    if (frame == nullptr || health == nullptr) {
        return;
    }

    const ui::screen& screen = on.shown();
    const float32 unit       = screen.units(1.0f);
    const vec2f size{mark_width * unit, mark_height * unit};
    for (const creature_mark& mark : marks) {
        if (math::length(mark.anchor - view.eye) > view.reach) {
            continue;
        }
        const vec4f clip = view.view_projection * vec4f{mark.anchor.x, mark.anchor.y, mark.anchor.z, 1.0f};
        if (clip.w <= 0.01f) {
            continue;
        }
        const vec2f across{clip.x / clip.w, clip.y / clip.w};
        if (std::abs(across.x) > 1.1f || std::abs(across.y) > 1.1f) {
            continue;
        }
        const vec2f at{
            std::round(((across.x * 0.5f) + 0.5f) * screen.extent.x),
            std::round(((across.y * 0.5f) + 0.5f) * screen.extent.y),
        };

        const float32 left = at.x - std::round(size.x * 0.5f);
        float32 bottom     = at.y;
        const auto row     = [&] {
            const ui::rect placed{{left, bottom - size.y}, {left + size.x, bottom}};
            bottom -= size.y - unit;
            return placed;
        };
        if (mark.has_guard && guard != nullptr) {
            on.bar(*frame, *guard, row(), mark.guard_share, mark.guard_broken ? broken_guard : ui::plain_tint);
        }
        const ui::rect over = row();
        on.bar(*frame, *health, over, mark.health_share);
        if (mark.stunned && stun != nullptr) {
            const vec2f sign{unit * static_cast<float32>(stun->size.x), unit * static_cast<float32>(stun->size.y)};
            on.sprite(*stun, ui::place_in(over, ui::anchor::top, sign, {0.0f, -sign.y - unit}));
        }
    }
}

auto draw_combat_panel(
    ui::canvas& on, const hud_skin& skin, const combat_panel& shown
) -> void {
    if (skin.atlas == nullptr) {
        return;
    }
    const ui::screen& screen = on.shown();
    const auto* bar          = skin.atlas->find("bar");
    const auto* slot         = skin.atlas->find("slot");
    const auto* veil         = skin.atlas->find("veil");
    const auto* keycap       = skin.atlas->find("keycap");
    const auto* pip          = skin.atlas->find("pip");
    const auto* pip_fill     = skin.atlas->find("pip_fill");

    const auto centred = [&](std::string_view line, const ui::rect& within, const ui::text_style& style) {
        if (skin.glyphs == nullptr) {
            return;
        }
        const vec2f size = on.measure(skin.glyphs->source(), line, style);
        on.text(*skin.glyphs, line, ui::place_in(within, ui::anchor::centre, size).low, style);
    };
    const auto share = [](float32 value, float32 most) { return most > 0.0f ? value / most : 0.0f; };

    number_buffer digits{};
    const float32 bar_aside = (bar_width + gap) * 0.5f;
    const bool has_resource = shown.resource != resource_kind::none;

    const auto* health_fill = skin.atlas->find("fill_health");
    const ui::rect health_at = screen.place(
        ui::anchor::bottom, {bar_width, bar_height}, {has_resource ? -bar_aside : 0.0f, bars_lift}
    );
    if (bar != nullptr && health_fill != nullptr) {
        const ui::rect& at = health_at;
        const auto health = static_cast<float32>(shown.health);
        const auto most   = static_cast<float32>(shown.max_health);
        on.bar(*bar, *health_fill, at, share(health, most));
        centred(pair_of(digits, health, most), at, {});
    }

    const auto* resource_fill =
        skin.atlas->find(shown.resource == resource_kind::rage ? "fill_rage" : "fill_energy");
    if (bar != nullptr && resource_fill != nullptr && has_resource) {
        const ui::rect at = screen.place(ui::anchor::bottom, {bar_width, bar_height}, {bar_aside, bars_lift});
        on.bar(*bar, *resource_fill, at, share(shown.resource_value, shown.resource_max));
        centred(pair_of(digits, shown.resource_value, shown.resource_max), at, {});
    }

    const float32 unit = screen.units(1.0f);
    for (std::size_t index = 0; index < shown.abilities.size(); ++index) {
        const ability_card& card = shown.abilities[index];
        const float32 aside      = (static_cast<float32>(index) - 1.0f) * (slot_side + gap);
        const ui::rect at        = screen.place(ui::anchor::bottom, {slot_side, slot_side}, {aside, slots_lift});
        const bool usable        = card.held && card.affordable && !card.is_cooling();
        if (slot != nullptr) {
            on.frame(*slot, at, !card.held ? absent : (usable ? ui::plain_tint : dimmed));
        }
        if (!card.held) {
            continue;
        }

        if (const auto* icon = skin.atlas->find(card.icon)) {
            const vec2f size{unit * static_cast<float32>(icon->size.x), unit * static_cast<float32>(icon->size.y)};
            on.sprite(*icon, ui::place_in(at, ui::anchor::centre, size), usable ? ui::plain_tint : dimmed);
        }

        if (card.is_cooling()) {
            if (veil != nullptr && slot != nullptr) {
                const ui::rect inside = at.shrunk(
                    unit * static_cast<float32>(slot->border.left), unit * static_cast<float32>(slot->border.top),
                    unit * static_cast<float32>(slot->border.right),
                    unit * static_cast<float32>(slot->border.bottom)
                );
                const float32 drawn = std::round(inside.height() * card.share_left() / unit) * unit;
                if (drawn > 0.0f) {
                    on.sprite(*veil, {{inside.low.x, inside.high.y - drawn}, inside.high});
                }
            }
            centred(number(digits, std::ceil(card.seconds_left)), at, {});
        }

        const std::string_view key = skin.keys[index];
        if (keycap != nullptr && skin.glyphs != nullptr && !key.empty()) {
            const ui::text_style plain{.fill = usable ? key_text : dimmed, .outlined = false};
            const float32 wide = std::max(
                keycap_width, std::ceil(on.measure(skin.glyphs->source(), key, plain).x / unit) + 2.0f
            );
            const ui::rect cap = ui::place_in(
                at, ui::anchor::bottom, {wide * unit, keycap_height * unit},
                {0.0f, (keycap_height - keycap_overlap) * unit}
            );
            on.frame(*keycap, cap);
            centred(key, cap, plain);
        }
    }

    const auto* own_frame = skin.atlas->find("mark_bar");
    const auto* own_guard = skin.atlas->find("mark_guard");
    if (shown.guard_shown && own_frame != nullptr && own_guard != nullptr) {
        const ui::rect at = ui::place_in(
            health_at, ui::anchor::top, {bar_width * unit, mark_height * unit},
            {0.0f, -(mark_height + own_guard_gap) * unit}
        );
        on.bar(*own_frame, *own_guard, at, shown.guard_share, shown.guard_broken ? broken_guard : ui::plain_tint);
        if (const auto* sign = skin.atlas->find("icon_guard")) {
            const vec2f size{unit * static_cast<float32>(sign->size.x), unit * static_cast<float32>(sign->size.y)};
            on.sprite(*sign, ui::place_in(at, ui::anchor::left, size, {-size.x - (own_guard_gap * unit), 0.0f}));
        }
    }

    const bool recharging = shown.most_dodge_charges > 0 && shown.dodge_charges < shown.most_dodge_charges;
    if (pip != nullptr && pip_fill != nullptr && recharging) {
        const ui::rect first = screen.place(
            ui::anchor::bottom, {slot_side, slot_side}, {-(slot_side + gap), slots_lift}
        );
        const ui::rect whole_bar = ui::place_in(
            first, ui::anchor::left, {dodge_length * unit, dodge_height * unit},
            {-(dodge_length + dodge_aside) * unit, 0.0f}
        );
        const auto count      = static_cast<float32>(shown.most_dodge_charges);
        const float32 segment = std::floor((dodge_length - ((count - 1.0f) * dodge_gap)) / count);
        for (uint32 index = 0; index < shown.most_dodge_charges; ++index) {
            const float32 from   = whole_bar.low.x + (static_cast<float32>(index) * (segment + dodge_gap) * unit);
            const float32 filled = index < shown.dodge_charges
                ? 1.0f
                : (index == shown.dodge_charges ? shown.dodge_recharge_share : 0.0f);
            on.bar(*pip, *pip_fill, {{from, whole_bar.low.y}, {from + (segment * unit), whole_bar.high.y}}, filled);
        }
        if (const auto* sign = skin.atlas->find("icon_dodge")) {
            const vec2f size{unit * static_cast<float32>(sign->size.x), unit * static_cast<float32>(sign->size.y)};
            on.sprite(*sign, ui::place_in(whole_bar, ui::anchor::left, size, {-size.x - (dodge_gap * unit), 0.0f}));
        }
    }
}

}  // namespace vw::game
