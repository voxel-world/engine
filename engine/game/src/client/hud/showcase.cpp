module vw.game.client;

import std;
import vw.core;
import vw.world.content;
import vw.gfx;

namespace vw::client {
using namespace ::vw::game;

namespace {

auto node_matrix(
    const ::vw::content::vox_entity_data& node
) -> mat4f {
    std::array<float32, 9> values{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
    if (!::vw::content::parse_floats(node.value_of("transform"), values)) {
        return math::identity_matrix();
    }
    transform placed;
    placed.set_position({values[0], values[1], values[2]});
    placed.set_rotation_euler({values[3], values[4], values[5]});
    placed.set_scale({values[6], values[7], values[8]});
    return placed.calc_matrix();
}

auto chain_matrix(
    const ::vw::content::vox_prefab_data& prefab, const ::vw::content::vox_entity_data& node
) -> mat4f {
    mat4f made         = node_matrix(node);
    const auto* walked = &node;
    for (std::size_t depth = 0; depth < prefab.entities.size() && !walked->parent_name.empty();
         ++depth) {
        const auto parent = std::ranges::find(
            prefab.entities, walked->parent_name, &::vw::content::vox_entity_data::name
        );
        if (parent == prefab.entities.end()) {
            break;
        }
        made   = node_matrix(*parent) * made;
        walked = &*parent;
    }
    return made;
}

auto box_corner(
    const vec3i& size, uint32 corner
) -> vec3f {
    return {
        (corner & 1u) != 0u ? static_cast<float32>(size.x) : 0.0f,
        (corner & 2u) != 0u ? static_cast<float32>(size.y) : 0.0f,
        (corner & 4u) != 0u ? static_cast<float32>(size.z) : 0.0f,
    };
}

template <typename Visit>
auto each_corner(
    const showcase_shape& shape, Visit&& visit
) -> void {
    for (const showcase_shape::part& part : shape.parts) {
        if (!part.model.valid()) {
            continue;
        }
        const vec3i size = part.model.read()->size();
        for (uint32 corner = 0; corner < 8; ++corner) {
            visit(part.local * box_corner(size, corner));
        }
    }
}

}  // namespace

auto enclose_showcase(
    showcase_shape& shape
) -> void {
    shape.centre = {0.0f, 0.0f, 0.0f};
    shape.radius = 0.0f;
    if (shape.parts.empty()) {
        return;
    }
    constexpr float32 far = std::numeric_limits<float32>::max();
    vec3f low{far, far, far};
    vec3f high{-far, -far, -far};
    each_corner(shape, [&](const vec3f& at) {
        low  = {std::min(low.x, at.x), std::min(low.y, at.y), std::min(low.z, at.z)};
        high = {std::max(high.x, at.x), std::max(high.y, at.y), std::max(high.z, at.z)};
    });
    if (low.x == far) {
        return;
    }
    shape.centre = (low + high) * 0.5f;
    each_corner(shape, [&](const vec3f& at) {
        shape.radius = std::max(shape.radius, math::length(at - shape.centre));
    });
}

auto shape_showcase(
    const ::vw::content::asset_storage& assets, const item_showcase& shown
) -> showcase_shape {
    showcase_shape made;
    for (const showcase_part& part : shown.parts) {
        const ::vw::content::vox_prefab_data* prefab = assets.get_prefab(part.prefab);
        if (prefab == nullptr) {
            continue;
        }
        const mat4f arranged = math::translation_matrix(part.at) *
            math::rotation_matrix({
                math::radians(part.turn_degrees.x),
                math::radians(part.turn_degrees.y),
                math::radians(part.turn_degrees.z),
            }) *
            math::scale_matrix({part.mirror ? -1.0f : 1.0f, 1.0f, 1.0f});
        for (const ::vw::content::vox_entity_data& node : prefab->entities) {
            if (node.find("model") == nullptr) {
                continue;
            }
            auto volume = assets.get_model(part.prefab, node.name);
            if (!volume.valid()) {
                continue;
            }
            const mat4f local = arranged * chain_matrix(*prefab, node) *
                math::translation_matrix(-volume.read()->pivot());
            made.parts.push_back({.model = std::move(volume), .local = local});
        }
    }
    enclose_showcase(made);
    return made;
}

auto place_showcase(
    const showcase_shape& shape,
    const showcase_view& view,
    const ui::rect& cell,
    std::vector<showcase_piece>& into
) -> void {
    if (shape.is_empty()) {
        return;
    }
    const float32 half  = std::min(cell.width(), cell.height()) * 0.5f;
    const float32 scale = (half / shape.radius) * view.zoom;
    const vec2f middle  = (cell.low + cell.high) * 0.5f;
    const mat4f turned  = math::rotation_matrix_z(math::radians(view.roll_degrees)) *
        math::rotation_matrix_x(math::radians(view.pitch_degrees)) *
        math::rotation_matrix_y(math::radians(view.yaw_degrees));
    const mat4f framed = math::translation_matrix({middle.x, middle.y, 0.5f}) *
        math::scale_matrix({scale, -scale, -0.5f / shape.radius}) * turned *
        math::translation_matrix(-shape.centre);
    for (const showcase_shape::part& part : shape.parts) {
        if (!part.model.valid()) {
            continue;
        }
        into.push_back({
            .model     = part.model,
            .placement = framed * part.local,
            .facing    = turned * part.local,
            .cell      = cell,
        });
    }
}

}  // namespace vw::client
