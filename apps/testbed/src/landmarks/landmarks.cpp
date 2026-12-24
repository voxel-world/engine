module vw.testbed;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;

namespace vw::testbed {

namespace {

using ::vw::content::placed_object;
using ::vw::content::plan_box;
using ::vw::content::region_id;
using ::vw::content::region_plan;

constexpr int32 side                   = ecs::chunk::size;
constexpr std::string_view shaft_kind  = "draft.shaft";
constexpr std::string_view tower_kind  = "draft.tower";
constexpr std::string_view castle_kind = "draft.castle";

template <typename Look>
class boxed_shape final : public ecs::object_shape {
public:
    boxed_shape(
        plan_box box, Look look
    )
        : box_{box}, look_{std::move(look)} {}

    [[nodiscard]] auto touches(
        vec3i chunk
    ) const -> bool override {
        return box_.meets(chunk * side, (chunk * side) + vec3i{side - 1});
    }

    auto fill(
        ecs::terrain_chunk_draft& chunk
    ) const -> void override {
        const vec3i corner = chunk.coord * side;
        const vec3i last   = corner + vec3i{side - 1};
        static_cast<void>(chunk.cover.clear_box(
            {std::max(box_.low.x, corner.x) - corner.x,
             std::max(box_.low.y, corner.y) - corner.y,
             std::max(box_.low.z, corner.z) - corner.z},
            {std::min(box_.high.x, last.x) - corner.x,
             std::min(box_.high.y, last.y) - corner.y,
             std::min(box_.high.z, last.z) - corner.z}
        ));
        for (int32 y = std::max(box_.low.y, corner.y); y <= std::min(box_.high.y, last.y); ++y) {
            for (int32 z = std::max(box_.low.z, corner.z); z <= std::min(box_.high.z, last.z);
                 ++z) {
                for (int32 x = std::max(box_.low.x, corner.x); x <= std::min(box_.high.x, last.x);
                     ++x) {
                    const vec3i at{x, y, z};
                    if (const std::optional<voxel> value = look_(at - box_.low)) {
                        static_cast<void>(chunk.voxels.set_voxel(at - corner, *value));
                    }
                }
            }
        }
    }

private:
    plan_box box_;
    Look look_;
};

template <typename Look>
auto boxed(
    plan_box box, Look look
) -> std::shared_ptr<const ecs::object_shape> {
    return std::make_shared<const boxed_shape<Look>>(box, std::move(look));
}

auto shaft_look(
    const placed_object&
) {
    return
        [lamp = voxel{color_ids::amber[8], material_ids::lamp}](vec3i at) -> std::optional<voxel> {
            return at.y == 0 ? lamp : voxel{};
        };
}

auto tower_look(
    const placed_object& object
) {
    const vec3i size = object.bounds.high - object.bounds.low + vec3i{1};
    return [size](vec3i at) -> std::optional<voxel> {
        const bool floor = at.y < 2;
        const bool top   = at.y >= size.y - 2;
        const bool wall  = at.x < 2 || at.x >= size.x - 2 || at.z < 2 || at.z >= size.z - 2;
        const bool door  = at.z < 2 && std::abs(at.x - (size.x / 2)) < 3 && at.y < 8 && !floor;
        if (top) {
            return voxel{color_ids::gray[4]};
        }
        return floor || (wall && !door) ? std::optional{voxel{color_ids::gray[10]}} : std::nullopt;
    };
}

struct castle_plan {
    static constexpr int32 wall_thick  = 5;
    static constexpr int32 wall_height = 22;
    static constexpr int32 tower       = 24;
    static constexpr int32 rise        = 40;
    static constexpr int32 keep        = 64;
    static constexpr int32 storey      = 10;
};

auto shell_at(
    vec3i at, vec3i size, int32 thick
) -> bool {
    return at.x < thick || at.z < thick || at.x >= size.x - thick || at.z >= size.z - thick;
}

auto merlon(
    vec3i at
) -> bool {
    return ((at.x + at.z) / 3) % 2 == 0;
}

auto castle_look(
    const placed_object& object
) {
    const vec3i size = object.bounds.high - object.bounds.low + vec3i{1};
    return [size](vec3i at) -> std::optional<voxel> {
        using plan = castle_plan;
        const voxel stone{color_ids::gray[10]};
        const voxel dark{color_ids::gray[6]};
        const voxel floor{color_ids::brown[6]};
        if (at.y == 0) {
            return dark;
        }

        const auto within = [](int32 value, int32 from, int32 length) {
            return value >= from && value < from + length;
        };
        const bool west  = at.x < plan::tower;
        const bool east  = at.x >= size.x - plan::tower;
        const bool north = at.z < plan::tower;
        const bool south = at.z >= size.z - plan::tower;
        if ((west || east) && (north || south)) {
            const vec3i local{
                west ? at.x : at.x - (size.x - plan::tower),
                at.y,
                north ? at.z : at.z - (size.z - plan::tower)
            };
            const bool shell = shell_at(local, {plan::tower, 0, plan::tower}, 3);
            if (at.y > plan::rise + 3 || (at.y > plan::rise && !(shell && merlon(at)))) {
                return std::nullopt;
            }
            const bool door = at.y < 7 && (within(local.x, 10, 4) || within(local.z, 10, 4)) &&
                (west ? local.x > 11 : local.x < 12 || within(local.x, 10, 4)) &&
                (north ? local.z > 11 : local.z < 12 || within(local.z, 10, 4));
            if (shell) {
                return door ? voxel{} : stone;
            }
            return at.y % plan::storey == 0 || at.y == plan::rise ? floor : voxel{};
        }

        if (shell_at(at, size, plan::wall_thick)) {
            const bool gate =
                at.z < plan::wall_thick && std::abs(at.x - (size.x / 2)) < 6 && at.y < 12;
            if (gate) {
                return voxel{};
            }
            if (at.y <= plan::wall_height) {
                return stone;
            }
            const bool rim = shell_at(at, size, 1);
            return at.y <= plan::wall_height + 3 && rim && merlon(at) ?
                std::optional{stone} :
                std::nullopt;
        }

        const vec3i keep_low{(size.x - plan::keep) / 2, 0, (size.z - plan::keep) / 2};
        const vec3i local = at - keep_low;
        if (local.x < 0 || local.z < 0 || local.x >= plan::keep || local.z >= plan::keep) {
            return at.y <= plan::rise ? std::optional{voxel{}} : std::nullopt;
        }
        const vec3i keep_size{plan::keep, 0, plan::keep};
        const int32 top = plan::storey * 5;
        if (at.y > top) {
            const bool rim = shell_at(local, keep_size, 1);
            return at.y <= top + 3 && rim && merlon(at) ? std::optional{stone} : std::nullopt;
        }
        if (shell_at(local, keep_size, 3)) {
            const bool door   = local.z < 3 && std::abs(local.x - (plan::keep / 2)) < 4 && at.y < 9;
            const bool window = at.y % plan::storey > 4 && at.y % plan::storey < 8 &&
                (local.x + local.z) % 12 < 2 && at.y > plan::storey;
            return door || window ? voxel{} : stone;
        }
        if (at.y % plan::storey == 0) {
            const bool stairwell = within(local.x, 6, 8) && within(local.z, 6, 14) && at.y < top;
            return stairwell ? voxel{} : floor;
        }
        const int32 step = at.y % plan::storey;
        const bool stair = within(local.x, 6, 4) && local.z == 6 + step;
        return stair ? floor : voxel{};
    };
}

template <auto Look>
class draft_builder final : public ecs::object_builder {
public:
    [[nodiscard]] auto shape_of(
        const placed_object& object
    ) const -> std::shared_ptr<const ecs::object_shape> override {
        return boxed(object.bounds, Look(object));
    }
};

class landmark_planner final : public ecs::region_planner {
public:
    landmark_planner(
        std::shared_ptr<const ecs::region_planner> base,
        std::shared_ptr<const game::relief_noise> relief,
        landmark_layout layout
    )
        : base_{std::move(base)}, relief_{std::move(relief)}, layout_{layout} {}

    [[nodiscard]] auto plan(
        region_id region
    ) const -> region_plan override {
        region_plan made = base_->plan(region);
        const auto cell  = game::region_registry::cell_of(region);
        if (!cell) {
            return made;
        }
        if (*cell == vec2i{0, 0}) {
            add_shaft_(made);
            add_tower_(made);
            add_castle_(made, layout_.home_castle);
        } else if (const auto corner = tile_corner_in_(region, *cell)) {
            add_castle_(made, *corner);
        }
        return made;
    }

private:
    auto add_shaft_(
        region_plan& plan
    ) const -> void {
        const vec2i low = layout_.shaft_low;
        const int32 far = layout_.shaft_side - 1;
        int32 top       = std::numeric_limits<int32>::lowest();
        for (const vec2i corner : {vec2i{0, 0}, vec2i{far, 0}, vec2i{0, far}, vec2i{far, far}}) {
            top = std::max(
                top, relief_->surface_height_at(low.x + corner.x, low.y + corner.y).value_or(top)
            );
        }
        if (top <= layout_.shaft_bottom) {
            return;
        }
        plan.objects.push_back({
            .kind   = std::string{shaft_kind},
            .bounds = {
                .low  = {low.x, layout_.shaft_bottom, low.y},
                .high = {low.x + far, top + 24, low.y + far}
            },
        });
        plan.ground.push_back({.low = low - vec2i{4, 4}, .high = low + vec2i{far + 4, far + 4}});
    }

    auto add_tower_(
        region_plan& plan
    ) const -> void {
        const vec3i low{layout_.tower_low.x, layout_.tower_base, layout_.tower_low.y};
        plan.objects.push_back({
            .kind   = std::string{tower_kind},
            .bounds = {.low = low, .high = low + layout_.tower_size - vec3i{1}},
        });
    }

    auto add_castle_(
        region_plan& plan, vec2i centre
    ) const -> void {
        const auto ground = relief_->surface_height_at(centre.x, centre.y);
        if (!ground) {
            return;
        }
        const int32 half = layout_.castle_side / 2;
        const vec3i low{centre.x - half, *ground, centre.y - half};
        const plan_box box{
            .low  = low,
            .high = low +
                vec3i{
                    layout_.castle_side - 1, (castle_plan::storey * 5) + 3, layout_.castle_side - 1
                },
        };
        std::erase_if(plan.objects, [&](const placed_object& other) {
            return other.kind == game::cave_object &&
                other.bounds.meets(box.low - vec3i{32, 64, 32}, box.high + vec3i{32});
        });
        plan.objects.push_back({.kind = std::string{castle_kind}, .bounds = box});
        plan.ground.push_back({
            .low   = {box.low.x, box.low.z},
            .high  = {box.high.x, box.high.z},
            .level = *ground,
            .blend = 24,
        });
    }

    [[nodiscard]] auto tile_corner_in_(
        region_id region, vec2i cell
    ) const -> std::optional<vec2i> {
        constexpr int32 tile        = ::vw::content::tile_side_voxels;
        const auto& regions         = relief_->get_regions();
        const auto [site_x, site_z] = regions.map().site_of(cell);
        const vec2i corner{
            static_cast<int32>(std::lround(site_x / tile)) * tile,
            static_cast<int32>(std::lround(site_z / tile)) * tile,
        };
        const int32 reach = (layout_.castle_side / 2) + 32;
        for (int32 z = -reach; z <= reach; z += 16) {
            for (int32 x = -reach; x <= reach; x += 16) {
                const auto here = regions.region_at(
                    static_cast<float64>(corner.x + x), static_cast<float64>(corner.y + z)
                );
                if (here != region) {
                    return std::nullopt;
                }
            }
        }
        return corner;
    }

    std::shared_ptr<const ecs::region_planner> base_;
    std::shared_ptr<const game::relief_noise> relief_;
    landmark_layout layout_;
};

}  // namespace

auto add_testbed_landmarks(
    ecs::generation_levels& levels,
    std::shared_ptr<const game::relief_noise> relief,
    landmark_layout layout
) -> void {
    levels.planner =
        std::make_shared<const landmark_planner>(levels.planner, std::move(relief), layout);
    levels.objects.add(
        std::string{shaft_kind}, std::make_shared<const draft_builder<shaft_look>>()
    );
    levels.objects.add(
        std::string{tower_kind}, std::make_shared<const draft_builder<tower_look>>()
    );
    levels.objects.add(
        std::string{castle_kind}, std::make_shared<const draft_builder<castle_look>>()
    );
}

}  // namespace vw::testbed
