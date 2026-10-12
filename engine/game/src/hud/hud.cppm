export module vw.game:hud;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.ui;
import :combat.resource;

// см. docs/ui.md#нижняя-панель
export namespace vw::game {

struct ability_card final {
    std::string_view icon;
    float32 cost         = 0.0f;
    float32 seconds_left = 0.0f;
    float32 seconds_full = 0.0f;
    bool held            = false;
    bool affordable      = true;

    [[nodiscard]] auto is_cooling() const -> bool {
        return seconds_left > 0.0f;
    }

    [[nodiscard]] auto share_left() const -> float32 {
        return seconds_full > 0.0f ? std::clamp(seconds_left / seconds_full, 0.0f, 1.0f) : 0.0f;
    }
};

struct combat_panel final {
    int32 health            = 0;
    int32 max_health        = 0;
    resource_kind resource  = resource_kind::none;
    float32 resource_value  = 0.0f;
    float32 resource_max    = 0.0f;
    std::array<ability_card, ability_slot_count> abilities{};
    uint32 dodge_charges     = 0;
    uint32 most_dodge_charges = 0;
    float32 dodge_recharge_share = 0.0f;
};

[[nodiscard]] auto read_combat_panel(const ecs::world& w, ecs::entity fighter) -> combat_panel;

struct hud_skin final {
    const ui::atlas* atlas  = nullptr;
    ui::glyph_sheet* glyphs = nullptr;
    std::array<std::string_view, ability_slot_count> keys{"Q", "E", "R"};
};

auto draw_combat_panel(ui::canvas& on, const hud_skin& skin, const combat_panel& shown) -> void;

}  // namespace vw::game
