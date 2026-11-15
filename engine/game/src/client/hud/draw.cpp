module vw.game.client;

import std;
import vw.core;
import vw.gfx;

namespace vw::client {
using namespace ::vw::game;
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
constexpr float32 own_guard_gap  = 2.0f;
constexpr float32 number_rise    = 16.0f;
constexpr float32 number_lane    = 7.0f;
constexpr float32 number_fade    = 0.4f;
constexpr float32 slots_lift     = -(edge_margin + keycap_height - keycap_overlap);
constexpr float32 bars_lift      = slots_lift - slot_side - gap;
constexpr color dimmed{150, 150, 164, 255};
constexpr color absent{84, 84, 96, 255};
constexpr color active_frame{250, 224, 136, 255};
constexpr float32 group_gap   = 10.0f;
constexpr float32 sign_column = 12.0f;
constexpr float32 sign_gap    = 2.0f;
constexpr color key_text{226, 222, 208, 255};
constexpr color broken_guard{232, 96, 88, 255};
constexpr color ally_tint{128, 232, 120, 255};
constexpr color number_dealt{246, 248, 252, 255};
constexpr color number_crit{250, 224, 136, 255};
constexpr color number_blocked{150, 150, 164, 255};
constexpr color number_taken{232, 96, 88, 255};
using number_buffer = std::array<char, 32>;
auto whole(
    number_buffer& into, std::size_t from, float32 value
) -> std::size_t {
    const auto rounded = static_cast<int64>(std::lround(value));
    const auto written = std::to_chars(into.data() + from, into.data() + into.size(), rounded);
    return static_cast<std::size_t>(written.ptr - into.data());
}
auto number(
    number_buffer& into, float32 value, std::string_view lead = {}
) -> std::string_view {
    const std::size_t from = lead.copy(into.data(), into.size());
    return {into.data(), whole(into, from, value)};
}
auto pair_of(
    number_buffer& into, float32 value, float32 most
) -> std::string_view {
    constexpr std::string_view between = " / ";
    std::size_t at                     = whole(into, 0, value);
    at += between.copy(into.data() + at, into.size() - at);
    return {into.data(), whole(into, at, most)};
}

}  // namespace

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
        const vec4f clip =
            view.view_projection * vec4f{mark.anchor.x, mark.anchor.y, mark.anchor.z, 1.0f};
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
        if (!mark.has_bars) {
            if (mark.stunned && stun != nullptr) {
                const vec2f sign{
                    unit * static_cast<float32>(stun->size.x),
                    unit * static_cast<float32>(stun->size.y)
                };
                const vec2f low{at.x - std::round(sign.x * 0.5f), bottom - sign.y};
                on.sprite(*stun, {low, {low.x + sign.x, low.y + sign.y}});
            }
            continue;
        }
        const auto row = [&] {
            const ui::rect placed{{left, bottom - size.y}, {left + size.x, bottom}};
            bottom -= size.y - unit;
            return placed;
        };
        if (mark.has_guard && guard != nullptr) {
            on.bar(
                *frame,
                *guard,
                row(),
                mark.guard_share,
                mark.guard_broken ? broken_guard : ui::plain_tint
            );
        }
        const ui::rect over = row();
        if (mark.is_ally && guard != nullptr) {
            on.bar(*frame, *guard, over, mark.health_share, ally_tint);
        } else {
            on.bar(*frame, *health, over, mark.health_share);
        }
        if (mark.stunned && stun != nullptr) {
            const vec2f sign{
                unit * static_cast<float32>(stun->size.x), unit * static_cast<float32>(stun->size.y)
            };
            on.sprite(*stun, ui::place_in(over, ui::anchor::top, sign, {0.0f, -sign.y - unit}));
        }
    }
}

auto draw_damage_numbers(
    ui::canvas& on,
    const hud_skin& skin,
    const hud_view& view,
    std::span<const damage_number> numbers
) -> void {
    if (skin.glyphs == nullptr) {
        return;
    }
    const ui::screen& screen = on.shown();
    const float32 unit       = screen.units(1.0f);
    number_buffer digits{};
    for (const damage_number& one : numbers) {
        const vec4f clip = view.view_projection * vec4f{one.at.x, one.at.y, one.at.z, 1.0f};
        if (clip.w <= 0.01f) {
            continue;
        }
        const vec2f across{clip.x / clip.w, clip.y / clip.w};
        if (std::abs(across.x) > 1.1f || std::abs(across.y) > 1.1f) {
            continue;
        }

        const float32 lived  = std::clamp(one.age / damage_number::life_seconds, 0.0f, 1.0f);
        const float32 risen  = 1.0f - ((1.0f - lived) * (1.0f - lived));
        const float32 fading = lived <= 1.0f - number_fade ? 1.0f : (1.0f - lived) / number_fade;
        const auto alpha = static_cast<uint8>(std::lround(255.0f * std::clamp(fading, 0.0f, 1.0f)));

        std::string_view line;
        ui::text_style style;
        color fill = number_dealt;
        if (one.look == damage_look::blocked) {
            line = skin.blocked_word;
            fill = number_blocked;
        } else if (one.look == damage_look::taken) {
            line = number(digits, static_cast<float32>(one.amount), "-");
            fill = number_taken;
        } else if (one.look == damage_look::crit) {
            const std::string_view written = number(digits, static_cast<float32>(one.amount));
            digits[written.size()]         = '!';
            line                           = {digits.data(), written.size() + 1};
            fill                           = number_crit;
            style.bold                     = true;
        } else {
            line = number(digits, static_cast<float32>(one.amount));
        }
        style.fill    = color{(fill.value & 0xFFFFFF00U) | alpha};
        style.outline = color{(ui::dark_outline.value & 0xFFFFFF00U) | alpha};

        const vec2f size = on.measure(skin.glyphs->source(), line, style);
        const vec2f low{
            std::round(
                (((across.x * 0.5f) + 0.5f) * screen.extent.x) - (size.x * 0.5f) +
                (static_cast<float32>(one.lane) * number_lane * unit)
            ),
            std::round(
                (((across.y * 0.5f) + 0.5f) * screen.extent.y) - size.y -
                (number_rise * risen * unit)
            ),
        };
        on.text(*skin.glyphs, line, low, style);
    }
}

auto draw_crosshair(
    ui::canvas& on, const hud_skin& skin
) -> void {
    const auto* cross = skin.atlas != nullptr ? skin.atlas->find("crosshair") : nullptr;
    if (cross == nullptr) {
        return;
    }
    const ui::screen& screen = on.shown();
    on.sprite(
        *cross,
        screen.place(
            ui::anchor::centre,
            {static_cast<float32>(cross->size.x), static_cast<float32>(cross->size.y)}
        )
    );
}

auto draw_combat_panel(
    ui::canvas& on, const hud_skin& skin, const combat_panel& shown, const inventory_models& models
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

    const auto centred =
        [&](std::string_view line, const ui::rect& within, const ui::text_style& style) {
            if (skin.glyphs == nullptr) {
                return;
            }
            const vec2f size = on.measure(skin.glyphs->source(), line, style);
            on.text(*skin.glyphs, line, ui::place_in(within, ui::anchor::centre, size).low, style);
        };
    const auto share = [](float32 value, float32 most) {
        return most > 0.0f ? value / most : 0.0f;
    };

    number_buffer digits{};
    const float32 unit      = screen.units(1.0f);
    const bool has_resource = shown.resource != resource_kind::none;
    const auto sign_before  = [&](const ui::rect& at, std::string_view name) {
        if (const auto* sign = skin.atlas->find(name)) {
            const vec2f size{
                unit * static_cast<float32>(sign->size.x), unit * static_cast<float32>(sign->size.y)
            };
            on.sprite(
                *sign, ui::place_in(at, ui::anchor::left, size, {-size.x - (sign_gap * unit), 0.0f})
            );
        }
    };

    const float32 bar_part   = sign_column + sign_gap + bar_width;
    const float32 bars_left  = -(has_resource ? (bar_part * 2.0f) + group_gap : bar_part) * 0.5f;
    const float32 bar_centre = sign_column + sign_gap + (bar_width * 0.5f);

    const auto* health_fill  = skin.atlas->find("fill_health");
    const ui::rect health_at = screen.place(
        ui::anchor::bottom, {bar_width, bar_height}, {bars_left + bar_centre, bars_lift}
    );
    if (bar != nullptr && health_fill != nullptr) {
        const ui::rect& at = health_at;
        const auto health  = static_cast<float32>(shown.health);
        const auto most    = static_cast<float32>(shown.max_health);
        on.bar(*bar, *health_fill, at, share(health, most));
        centred(pair_of(digits, health, most), at, {});
        sign_before(at, "icon_health");
    }

    const bool rage            = shown.resource == resource_kind::rage;
    const auto* resource_fill  = skin.atlas->find(rage ? "fill_rage" : "fill_energy");
    const ui::rect resource_at = screen.place(
        ui::anchor::bottom,
        {bar_width, bar_height},
        {bars_left + bar_part + group_gap + bar_centre, bars_lift}
    );
    if (bar != nullptr && resource_fill != nullptr && has_resource) {
        const ui::rect& at = resource_at;
        on.bar(*bar, *resource_fill, at, share(shown.resource_value, shown.resource_max));
        centred(pair_of(digits, shown.resource_value, shown.resource_max), at, {});
        sign_before(at, rage ? "icon_rage" : "icon_energy");
    }

    if (shown.arrows && skin.glyphs != nullptr) {
        const ui::rect& beside = has_resource ? resource_at : health_at;
        float32 left           = beside.high.x + (group_gap * unit);
        if (const auto* sign = skin.atlas->find("icon_arrows")) {
            const vec2f size{
                unit * static_cast<float32>(sign->size.x), unit * static_cast<float32>(sign->size.y)
            };
            const ui::rect room{{left, beside.low.y}, {left + size.x, beside.high.y}};
            on.sprite(*sign, ui::place_in(room, ui::anchor::centre, size));
            left += size.x + (sign_gap * unit);
        }
        const bool empty = *shown.arrows == 0 || shown.arrows_short;
        const ui::text_style style{.fill = empty ? broken_guard : ui::plain_tint};
        const std::string_view count = number(digits, static_cast<float32>(*shown.arrows));
        const vec2f size             = on.measure(skin.glyphs->source(), count, style);
        const ui::rect room{{left, beside.low.y}, {left + size.x, beside.high.y}};
        on.text(*skin.glyphs, count, ui::place_in(room, ui::anchor::centre, size).low, style);
    }

    constexpr std::size_t weapon_slots = 3;
    const std::size_t pockets_shown    = std::min(shown.pockets_open, shown.pockets.size());
    const bool class_shown = shown.abilities[std::to_underlying(ability_slot::class_ability)].held;
    const auto run         = [](std::size_t count) {
        return count == 0 ? 0.0f : (static_cast<float32>(count) * (slot_side + gap)) - gap;
    };
    const float32 pockets_run = pockets_shown > 0 ? run(pockets_shown) + group_gap : 0.0f;
    const float32 row_left =
        -(pockets_run + run(weapon_slots) + (class_shown ? group_gap + slot_side : 0.0f)) * 0.5f;
    const auto slot_at = [&](float32 from_left) {
        return screen.place(
            ui::anchor::bottom,
            {slot_side, slot_side},
            {row_left + from_left + (slot_side * 0.5f), slots_lift}
        );
    };

    for (std::size_t index = 0; index < shown.abilities.size(); ++index) {
        const ability_card& card = shown.abilities[index];
        const bool of_class      = index == std::to_underlying(ability_slot::class_ability);
        const ui::rect at        = slot_at(
            pockets_run +
            (of_class ? run(weapon_slots) + group_gap :
                               static_cast<float32>(index) * (slot_side + gap))
        );
        const bool usable =
            card.held && (card.is_active() || (card.affordable && !card.is_cooling()));
        if (!card.held && of_class) {
            continue;
        }
        if (slot != nullptr) {
            on.frame(
                *slot,
                at,
                !card.held ? absent :
                             (card.is_active() ? active_frame : (usable ? ui::plain_tint : dimmed))
            );
        }
        if (!card.held) {
            continue;
        }

        if (const auto* icon = skin.atlas->find(card.icon)) {
            const vec2f size{
                unit * static_cast<float32>(icon->size.x), unit * static_cast<float32>(icon->size.y)
            };
            on.sprite(
                *icon, ui::place_in(at, ui::anchor::centre, size), usable ? ui::plain_tint : dimmed
            );
        }

        if (card.is_active()) {
            centred(number(digits, std::ceil(card.active_left)), at, {.fill = active_frame});
        } else if (card.is_cooling()) {
            if (veil != nullptr && slot != nullptr) {
                const ui::rect inside = at.shrunk(
                    unit * static_cast<float32>(slot->border.left),
                    unit * static_cast<float32>(slot->border.top),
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

        const std::string_view key =
            skin.keys != nullptr ? std::string_view{skin.keys->abilities[index]} : "";
        if (keycap != nullptr && skin.glyphs != nullptr && !key.empty()) {
            const ui::text_style plain{.fill = usable ? key_text : dimmed, .outlined = false};
            const float32 wide = std::max(
                keycap_width,
                std::ceil(on.measure(skin.glyphs->source(), key, plain).x / unit) + 2.0f
            );
            const ui::rect cap = ui::place_in(
                at,
                ui::anchor::bottom,
                {wide * unit, keycap_height * unit},
                {0.0f, (keycap_height - keycap_overlap) * unit}
            );
            on.frame(*keycap, cap);
            centred(key, cap, plain);
        }
    }

    const auto keycap_under = [&](const ui::rect& at, std::string_view key, bool usable) {
        if (keycap == nullptr || skin.glyphs == nullptr || key.empty()) {
            return;
        }
        const ui::text_style plain{.fill = usable ? key_text : dimmed, .outlined = false};
        const float32 wide = std::max(
            keycap_width, std::ceil(on.measure(skin.glyphs->source(), key, plain).x / unit) + 2.0f
        );
        const ui::rect cap = ui::place_in(
            at,
            ui::anchor::bottom,
            {wide * unit, keycap_height * unit},
            {0.0f, (keycap_height - keycap_overlap) * unit}
        );
        on.frame(*keycap, cap);
        centred(key, cap, plain);
    };
    for (std::size_t index = 0; index < pockets_shown; ++index) {
        const ui::rect at = slot_at(static_cast<float32>(index) * (slot_side + gap));
        const bool filled = shown.pockets[index].kind != nullptr;
        if (slot != nullptr) {
            on.frame(*slot, at, filled ? ui::plain_tint : dimmed);
        }
        if (filled) {
            draw_item_picture(on, skin, models, at, shown.pockets[index], {}, false);
        }
        keycap_under(
            at, skin.keys != nullptr ? std::string_view{skin.keys->pockets[index]} : "", filled
        );
    }

    const auto* own_frame = skin.atlas->find("mark_bar");
    const auto* own_guard = skin.atlas->find("mark_guard");
    if (shown.guard_shown && own_frame != nullptr && own_guard != nullptr) {
        const ui::rect at = ui::place_in(
            health_at,
            ui::anchor::top,
            {bar_width * unit, mark_height * unit},
            {0.0f, -(mark_height + own_guard_gap) * unit}
        );
        on.bar(
            *own_frame,
            *own_guard,
            at,
            shown.guard_share,
            shown.guard_broken ? broken_guard : ui::plain_tint
        );
        sign_before(at, "icon_guard");
    }

    const ui::rect& effects_over = has_resource ? resource_at : health_at;
    const float32 effects_lift =
        has_resource ? own_guard_gap : (own_guard_gap * 2.0f) + mark_height;
    float32 effects_right = effects_over.high.x;
    std::array<const ui::region*, effect_kind_count> effects_drawn{};
    std::size_t effects_count = 0;
    for (std::size_t index = 0; index < effect_kind_count; ++index) {
        if (!shown.effects[index] || effect_defs[index].icon.empty()) {
            continue;
        }
        const auto* sign = skin.atlas->find(effect_defs[index].icon);
        if (sign == nullptr || std::ranges::contains(effects_drawn, sign)) {
            continue;
        }
        effects_drawn[effects_count++] = sign;
        const vec2f size{
            unit * static_cast<float32>(sign->size.x), unit * static_cast<float32>(sign->size.y)
        };
        const float32 bottom = effects_over.low.y - (effects_lift * unit);
        on.sprite(*sign, {{effects_right - size.x, bottom - size.y}, {effects_right, bottom}});
        effects_right -= size.x + (sign_gap * unit);
    }

    const auto most       = static_cast<float32>(shown.stamina_segments);
    const bool recharging = shown.stamina_segments > 0 && shown.stamina < most;
    if (pip != nullptr && pip_fill != nullptr && recharging) {
        const ui::rect first     = slot_at(0.0f);
        const ui::rect whole_bar = ui::place_in(
            first,
            ui::anchor::left,
            {dodge_length * unit, dodge_height * unit},
            {-(dodge_length + dodge_aside) * unit, 0.0f}
        );
        const float32 segment = std::floor((dodge_length - ((most - 1.0f) * dodge_gap)) / most);
        for (uint32 index = 0; index < shown.stamina_segments; ++index) {
            const auto place     = static_cast<float32>(index);
            const float32 from   = whole_bar.low.x + (place * (segment + dodge_gap) * unit);
            const float32 filled = std::clamp(shown.stamina - place, 0.0f, 1.0f);
            on.bar(
                *pip,
                *pip_fill,
                {{from, whole_bar.low.y}, {from + (segment * unit), whole_bar.high.y}},
                filled
            );
        }
        if (const auto* sign = skin.atlas->find("icon_dodge")) {
            const vec2f size{
                unit * static_cast<float32>(sign->size.x), unit * static_cast<float32>(sign->size.y)
            };
            on.sprite(
                *sign,
                ui::place_in(
                    whole_bar, ui::anchor::left, size, {-size.x - (dodge_gap * unit), 0.0f}
                )
            );
        }
    }
}

}  // namespace vw::client
