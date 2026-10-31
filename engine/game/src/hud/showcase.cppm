export module vw.game:hud.showcase;

import std;

import vw.core;
import vw.asset;
import vw.ui;
import :items;

// см. docs/architecture/ui.md#интерфейс-игры
export namespace vw::game {

struct showcase_piece final {
    std::shared_ptr<asset::model> model;
    mat4f placement;
    mat4f facing;
    ui::rect cell;
};

struct showcase_shape final {
    struct part final {
        std::shared_ptr<asset::model> model;
        mat4f local;
    };

    std::vector<part> parts;
    vec3f centre{0.0f, 0.0f, 0.0f};
    float32 radius = 0.0f;

    [[nodiscard]] auto is_empty() const -> bool {
        return parts.empty() || radius <= 0.0f;
    }
};

struct showcase_view final {
    float32 yaw_degrees   = 0.0f;
    float32 pitch_degrees = 0.0f;
    float32 roll_degrees  = 0.0f;
    float32 zoom          = 1.0f;
};

auto enclose_showcase(showcase_shape& shape) -> void;

[[nodiscard]] auto shape_showcase(const asset::asset_storage& assets, const item_showcase& shown)
    -> showcase_shape;

auto place_showcase(
    const showcase_shape& shape, const showcase_view& view, const ui::rect& cell,
    std::vector<showcase_piece>& into
) -> void;

}  // namespace vw::game
