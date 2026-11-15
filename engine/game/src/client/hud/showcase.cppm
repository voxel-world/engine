export module vw.game.client:hud.showcase;

import std;

import vw.core;
import vw.world.content;
import vw.gfx;
import vw.game;

namespace vw::client {
using namespace ::vw::game;
}

export namespace vw::client {

struct showcase_piece final {
    ::vw::content::model_resource model;
    mat4f placement;
    mat4f facing;
    ui::rect cell;
};

struct showcase_shape final {
    struct part final {
        ::vw::content::model_resource model;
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

[[nodiscard]] auto shape_showcase(
    const ::vw::content::asset_storage& assets, const item_showcase& shown
) -> showcase_shape;

auto place_showcase(
    const showcase_shape& shape,
    const showcase_view& view,
    const ui::rect& cell,
    std::vector<showcase_piece>& into
) -> void;

}  // namespace vw::client
