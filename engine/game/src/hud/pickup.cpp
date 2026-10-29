module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.ui;

namespace vw::game {

namespace {

constexpr float32 hint_from_left = 0.64f;
constexpr float32 hint_from_top  = 0.5f;
constexpr float32 hint_line_gap = 3.0f;
constexpr float32 hint_line     = 11.0f;
constexpr color hint_key_text{250, 224, 136, 255};
constexpr color hint_plain_text{226, 222, 208, 255};
constexpr color hint_refusal_text{232, 96, 88, 255};

}  // namespace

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

auto draw_pickup_hint(
    ui::canvas& on, const hud_skin& skin, const pickup_hint& hint
) -> void {
    if (!hint.shown || skin.glyphs == nullptr) {
        return;
    }
    const auto word = [&](std::string_view key) -> std::string_view {
        return skin.words != nullptr ? skin.words->get(key) : key;
    };
    const ui::screen& screen = on.shown();
    const float32 unit       = screen.units(1.0f);
    const float32 prompt_y   = std::round((screen.extent.y * hint_from_top) / unit) * unit;
    const std::string_view interact = skin.keys != nullptr ? std::string_view{skin.keys->interact} : "";
    const auto prompt = [&](float32 left, std::string_view action_key) {
        const std::string key    = interact.empty() ? std::string{} : std::format("[{}] ", interact);
        const std::string action{word(action_key)};
        on.text(*skin.glyphs, key, {left, prompt_y}, {.fill = hint_key_text});
        on.text(
            *skin.glyphs, action, {left + on.measure(skin.glyphs->source(), key).x, prompt_y},
            {.fill = hint_plain_text}
        );
    };
    if (hint.opens) {
        prompt(std::round((screen.extent.x * hint_from_left) / unit) * unit, "hud.open");
        return;
    }

    std::vector<card_line> card;
    item_card_lines(skin, hint.thing, hint.attribute, card);
    const vec2f size     = item_card_size(on, skin, card);
    const float32 above = (hint_line + hint_line_gap) * unit;
    const vec2f low{
        std::round(
            std::clamp(screen.extent.x * hint_from_left, 0.0f, std::max(screen.extent.x - size.x, 0.0f)) / unit
        ) * unit,
        prompt_y + above,
    };
    draw_item_card(on, skin, card, low);
    prompt(low.x, "hud.pick_up");
    if (!hint.fits) {
        on.text(
            *skin.glyphs, word("wear.no_room"), {low.x, low.y + size.y + (hint_line_gap * unit)},
            {.fill = hint_refusal_text}
        );
    }
}

}  // namespace vw::game
