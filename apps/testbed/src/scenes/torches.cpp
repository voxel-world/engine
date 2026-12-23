module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.world.content;
import vw.gfx;

namespace vw::testbed {
namespace {

constexpr log::log_category lc_{"torches"};

constexpr vec3i torch_size{2, 12, 2};
constexpr vec3f torch_flame{1.0F, 11.5F, 1.0F};
constexpr vec3i post_size{3, 28, 3};
constexpr vec3f post_flame{1.5F, 27.5F, 1.5F};
constexpr float32 bare_flame_lift   = 2.5F;
constexpr int32 flank_spacing       = 2;
constexpr int32 flank_cluster       = 4;
constexpr int32 flank_side          = 6;
constexpr int32 flank_posts         = 8;
constexpr int32 flank_post_gap      = 5;
constexpr int32 flank_post_tall     = 4;
constexpr int32 flank_rock          = 4;
constexpr int32 flank_height        = 18;
constexpr int32 canopy_low          = 5;
constexpr int32 canopy_half         = 7;
constexpr int32 canopy_torch_lift   = 2;
constexpr int32 lit_floor_height    = 10;
constexpr float32 flank_circle      = 1.5F;
constexpr float32 flank_turn_spread = 0.7F;
constexpr float32 flank_side_pace   = 0.5F;
constexpr float32 flank_side_sweep  = 4.0F;
constexpr int32 slope_half          = 24;
constexpr int32 slope_run           = 1;
constexpr int32 slope_ring          = 6;
constexpr int32 slope_depth         = 4;
constexpr int32 slope_clear         = 24;
constexpr float32 slope_lift        = 1.5F;
constexpr float32 slope_back        = 9.0F;
constexpr float32 slope_rise        = 6.0F;
constexpr float32 slope_swing       = 50.0F;
constexpr float32 pan_step          = 0.05F;
constexpr vec3i brazier_size{16, 10, 16};
constexpr vec3f brazier_flame{8.0F, 12.0F, 8.0F};
constexpr vec3i body_size{10, 24, 6};
constexpr vec3i arm_size{4, 4, 14};
constexpr vec3f shoulder{8.0F, 19.0F, 4.0F};
constexpr vec3f hand{0.0F, 2.0F, 12.0F};
constexpr float32 brazier_range = 16.0F;

auto fill(
    vw::content::model_draft& draft, vec3i low, vec3i high, voxel value
) -> void {
    for (int32 y = low.y; y <= high.y; ++y) {
        for (int32 z = low.z; z <= high.z; ++z) {
            for (int32 x = low.x; x <= high.x; ++x) {
                draft.set_voxel({x, y, z}, value).value();
            }
        }
    }
}

auto canopy_voxel(
    vec3i at
) -> voxel {
    uint32 mixed = (static_cast<uint32>(at.x) * 73856093U) ^
        (static_cast<uint32>(at.y) * 19349663U) ^ (static_cast<uint32>(at.z) * 83492791U);
    mixed            = ((mixed ^ (mixed >> 13U)) * 2654435761U) >> 16U;
    const int32 tint = mixed % 4U == 0 ? -1 : (mixed % 7U == 1 ? 1 : 0);
    return {color_ids::green[4 + tint], material_ids::leaves};
}

auto layout_name(
    torch_layout layout
) -> std::string_view {
    switch (layout) {
        case torch_layout::room:
            return "torch-room";
        case torch_layout::street:
            return "torch-street";
        case torch_layout::crowd:
            return "torch-crowd";
    }
    return "torch-room";
}

auto bare_flame_at(
    vec3i foot, vec2f within = {0.5F, 0.5F}
) -> vec3f {
    return {
        static_cast<float32>(foot.x) + within.x,
        static_cast<float32>(foot.y) + bare_flame_lift,
        static_cast<float32>(foot.z) + within.y,
    };
}

}  // namespace

torch_scene::torch_scene(
    testbed_app& stand, const arg_reader& args, torch_layout layout
)
    : scene{stand}
    , layout_{layout}
    , view_{args.text("--torch-view").value_or("room")}
    , torches_wanted_{args.count(
          "--torches",
          view_ == "leaves"                 ? 1U :
              layout == torch_layout::crowd ? 20U :
                                              64U
      )}
    , bodies_wanted_{args.count("--bodies", 8)}
    , walk_{args.flag("--torch-walk")}
    , bare_{args.flag("--bare-torches")}
    , field_spacing_{std::max(args.integer("--torch-field", 0), 0)}
    , door_cycles_{!args.flag("--door-still")}
    , slope_turn_{args.real("--slope-turn", 0.1F)}
    , station_{args.integer("--sides-station", -1)}
    , pillars_{args.text("--sides-object").value_or("body") == "pillar"}
    , lit_floor_{args.text("--torch-floor").value_or("")}
    , torch_posts_{args.flag("--torch-posts")}
    , torch_blocks_{torch_posts_ || args.flag("--torch-blocks")}
    , drift_{std::max(args.real("--torch-drift", 0.0F), 0.0F)}
    , pan_{std::max(args.real("--torch-pan", 0.0F), 0.0F)} {
    if (view_ != "room" && view_ != "door" && view_ != "brazier" && view_ != "slope" &&
        view_ != "pillar" && view_ != "flank" && view_ != "foot" && view_ != "carpet" &&
        view_ != "leaves" && view_ != "sides") {
        throw std::runtime_error(
            std::format(
                "unknown --torch-view '{}'; known: room, door, brazier, slope, pillar, flank, "
                "foot, carpet, leaves, sides",
                view_
            )
        );
    }
    if (!lit_floor_.empty() && lit_floor_ != "torches" && lit_floor_ != "lava") {
        throw std::runtime_error(
            std::format("unknown --torch-floor '{}'; known: torches, lava", lit_floor_)
        );
    }
    if (torch_blocks_ &&
        (layout_ != torch_layout::room || !is_flank_() || view_ == "leaves" ||
         !lit_floor_.empty())) {
        throw std::runtime_error(
            "--torch-blocks and --torch-posts work with torch-room --torch-view=flank, foot or "
            "carpet, without --torch-floor"
        );
    }
}

auto torch_scene::name() const -> std::string_view {
    return layout_name(layout_);
}

auto torch_scene::default_camera() const -> camera_hint {
    return framing_.value_or(camera_hint{});
}

auto torch_scene::is_ready() const -> bool {
    return built_ || failed_;
}

auto torch_scene::is_flank_() const -> bool {
    return view_ == "flank" || view_ == "foot" || view_ == "carpet" || view_ == "leaves";
}

auto torch_scene::world_at_(
    vec3f voxels
) const -> vec3f {
    return voxels * static_cast<float32>(stand().world_units_per_voxel());
}

auto torch_scene::torch_light_(
    bool reserved
) const -> ecs::light_component {
    return {
        .range    = torch_range,
        .reserved = reserved,
    };
}

auto torch_scene::publish_models_() -> void {
    auto& models = stand().world().system<ecs::model_system>();
    const voxel wood{color_ids::brown[3]};
    const voxel flame{color_ids::amber[9], material_ids::fire};
    const voxel stone{color_ids::gray[5]};

    auto torch = vw::content::model_draft::create(torch_size).value();
    fill(torch, {0, 0, 0}, {1, 8, 1}, wood);
    fill(torch, {0, 9, 0}, {1, 11, 1}, flame);
    torch_model_ = models.publish_static(std::move(torch)).value();

    auto post = vw::content::model_draft::create(post_size).value();
    fill(post, {0, 0, 0}, {2, 24, 2}, wood);
    fill(post, {0, 25, 0}, {2, 27, 2}, flame);
    post_model_ = models.publish_static(std::move(post)).value();

    auto brazier = vw::content::model_draft::create(brazier_size).value();
    fill(brazier, {5, 0, 5}, {10, 3, 10}, stone);
    fill(brazier, {1, 4, 1}, {14, 5, 14}, stone);
    fill(brazier, {1, 6, 1}, {14, 8, 1}, stone);
    fill(brazier, {1, 6, 14}, {14, 8, 14}, stone);
    fill(brazier, {1, 6, 1}, {1, 8, 14}, stone);
    fill(brazier, {14, 6, 1}, {14, 8, 14}, stone);
    fill(brazier, {2, 6, 2}, {13, 7, 13}, flame);
    brazier_model_ = models.publish_static(std::move(brazier)).value();

    auto body = vw::content::model_draft::create(body_size).value();
    fill(body, {1, 0, 1}, {3, 11, 4}, voxel{color_ids::blue[4]});
    fill(body, {6, 0, 1}, {8, 11, 4}, voxel{color_ids::blue[4]});
    fill(body, {0, 12, 0}, {9, 19, 5}, voxel{color_ids::blue[7]});
    fill(body, {2, 20, 1}, {7, 23, 4}, voxel{color_ids::amber[3]});
    body_model_ = models.publish_static(std::move(body)).value();

    auto arm = vw::content::model_draft::create(arm_size).value();
    fill(arm, {0, 0, 0}, {3, 3, 13}, voxel{color_ids::blue[9]});
    arm_model_ = models.publish_static(std::move(arm)).value();
}

auto torch_scene::place_torch_on_post_(
    vec3i foot, vec2f within
) -> void {
    auto& world = stand().world();
    const auto torch =
        world.create()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .with<ecs::model_component>()
            .with<ecs::light_component>()
            .get_entity();
    world.system<ecs::model_system>().assign_static(torch, post_model_).value();
    world.edit<ecs::transform_component>(torch).set_position(world_at_(
        {static_cast<float32>(foot.x) + within.x,
         static_cast<float32>(foot.y),
         static_cast<float32>(foot.z) + within.y}
    ));
    auto light   = torch_light_(false);
    light.offset = post_flame - world.get<ecs::model_component>(torch).get_pivot();
    world.edit<ecs::light_component>(torch) = light;
    ++torches_;
}

auto torch_scene::place_bare_torch_(
    vec3i foot, vec2f within
) -> ecs::entity {
    auto& world = stand().world();
    const auto torch =
        world.create().with<ecs::transform_component>().with<ecs::light_component>().get_entity();
    world.edit<ecs::transform_component>(torch).set_position(
        world_at_(bare_flame_at(foot, within))
    );
    world.edit<ecs::light_component>(torch) = torch_light_(false);
    ++torches_;
    return torch;
}

auto torch_scene::drift_flank_() -> void {
    if (drift_ <= 0.0F || drifters_.empty() || !stand().is_bench_ready()) {
        return;
    }
    auto& world         = stand().world();
    const float32 phase = static_cast<float32>(drift_frames_++) * drift_;
    for (std::size_t i = 0; i < drifters_.size(); ++i) {
        const drifter& one = drifters_[i];
        vec3f at           = one.home;
        if (one.side) {
            at.z += std::sin(phase * flank_side_pace) * flank_side_sweep;
        } else {
            const float32 turn = phase + (static_cast<float32>(i) * flank_turn_spread);
            at.x += std::cos(turn) * flank_circle;
            at.z += std::sin(turn) * flank_circle;
        }
        world.edit<ecs::transform_component>(one.light).set_position(world_at_(at));
    }
}

auto torch_scene::flank_foot_(
    uint32 index
) const -> vec3i {
    const int32 spacing = field_spacing_ > 0 ?
        field_spacing_ :
        lit_floor_.empty() ?
        flank_spacing :
        1;
    const auto side     = static_cast<int32>(
        std::ceil(std::sqrt(static_cast<float32>(std::max(torches_wanted_, 1U))))
    );
    const auto row    = static_cast<int32>(index) / side;
    const auto column = static_cast<int32>(index) % side;
    return {
        -flank_cluster - (column * spacing), floor_, (row * spacing) - (((side - 1) * spacing) / 2)
    };
}

auto torch_scene::build_flank_() -> bool {
    auto& grid   = stand().grid();
    int32 lowest = std::numeric_limits<int32>::max();
    for (int32 z = -room_half_z - 2; z <= room_half_z + 2; z += 4) {
        for (int32 x = room_low_x - 2; x <= chamber_high_x + 2; x += 4) {
            const auto surface = grid.get_surface_voxel_y(x, z);
            if (!surface) {
                return false;
            }
            lowest = std::min(lowest, *surface);
        }
    }
    const int32 ceiling = lowest - flank_rock;
    floor_              = ceiling - (lit_floor_.empty() ? flank_height : lit_floor_height);
    {
        auto edit = grid.begin_edit();
        if (!edit) {
            return false;
        }
        const auto count = [this](std::expected<uint32, ecs::world_edit_error> written) -> bool {
            if (!written) {
                return false;
            }
            voxels_ += *written;
            return true;
        };
        const voxel stone{color_ids::gray[8]};
        if (!count(edit->fill_voxels(
                {room_low_x - 2, floor_ - 2, -room_half_z - 2},
                {chamber_high_x + 2, ceiling + 1, room_half_z + 2},
                stone
            ))) {
            return false;
        }
        if (!count(edit->carve(
                {room_low_x, floor_, -room_half_z}, {chamber_high_x, ceiling - 1, room_half_z}
            ))) {
            return false;
        }
        for (int32 z = -canopy_half; view_ == "leaves" && z <= canopy_half; ++z) {
            for (int32 x = -canopy_half; x <= canopy_half; ++x) {
                const int32 mixed = ((x * 7) + (z * 13) + (x * z * 5)) & 15;
                if (mixed < 5) {
                    continue;
                }
                const int32 low = floor_ + canopy_low + (mixed & 1);
                for (int32 y = low; y <= low + (mixed >> 3); ++y) {
                    if (!count(edit->fill_voxels({x, y, z}, {x, y, z}, canopy_voxel({x, y, z})))) {
                        return false;
                    }
                }
            }
        }
        for (int32 z = -flank_posts; view_ != "leaves" && z <= flank_posts; z += flank_post_gap) {
            if (!count(
                    edit->fill_voxels({0, floor_, z}, {1, floor_ + flank_post_tall, z + 2}, stone)
                )) {
                return false;
            }
        }
        const voxel lava{color_ids::red[8], material_ids::lava};
        for (uint32 i = 0; lit_floor_ == "lava" && i < torches_wanted_; ++i) {
            const vec3i foot = flank_foot_(i);
            if (!count(edit->fill_voxels(foot, foot, lava))) {
                return false;
            }
        }
        const voxel fire{color_ids::amber[9], material_ids::fire};
        for (uint32 i = 0; torch_blocks_ && i <= torches_wanted_; ++i) {
            const vec3i foot  = i < torches_wanted_ ? flank_foot_(i) : vec3i{flank_side, floor_, 0};
            const vec3f flame = bare_flame_at(foot);
            const vec3i cell{
                static_cast<int32>(std::floor(flame.x)),
                static_cast<int32>(std::floor(flame.y)),
                static_cast<int32>(std::floor(flame.z))
            };
            if (torch_posts_ &&
                !count(
                    edit->fill_voxels({cell.x, floor_, cell.z}, {cell.x, cell.y - 1, cell.z}, stone)
                )) {
                return false;
            }
            if (!count(edit->fill_voxels(cell, cell, fire))) {
                return false;
            }
            ++fire_blocks_;
        }
        if (!edit->commit()) {
            return false;
        }
    }
    if (lit_floor_ == "lava") {
        return true;
    }
    if (lit_floor_ == "torches") {
        auto& world = stand().world();
        for (uint32 i = 0; i < torches_wanted_; ++i) {
            const vec3i foot = flank_foot_(i);
            const vec3f at{
                static_cast<float32>(foot.x) + 0.5F,
                static_cast<float32>(foot.y) + 0.5F,
                static_cast<float32>(foot.z) + 0.5F
            };
            const auto light =
                world.create()
                    .with<ecs::transform_component>()
                    .with<ecs::light_component>()
                    .get_entity();
            world.edit<ecs::transform_component>(light).set_position(world_at_(at));
            world.edit<ecs::light_component>(light) = {.range = lava_range};
            ++torches_;
        }
        return true;
    }
    if (torch_blocks_) {
        return true;
    }

    if (view_ == "leaves") {
        for (uint32 i = 0; i < torches_wanted_; ++i) {
            const vec3i foot =
                flank_foot_(i) + vec3i{flank_cluster, canopy_low + canopy_torch_lift, 0};
            drifters_.push_back({place_bare_torch_(foot), bare_flame_at(foot), false});
        }
        return true;
    }
    for (uint32 i = 0; i < torches_wanted_; ++i) {
        const vec3i foot = flank_foot_(i);
        drifters_.push_back({place_bare_torch_(foot), bare_flame_at(foot), false});
    }
    const vec3i side_foot{flank_side, floor_, 0};
    drifters_.push_back({place_bare_torch_(side_foot), bare_flame_at(side_foot), true});
    return true;
}

auto torch_scene::place_brazier_(
    vec3i foot
) -> void {
    auto& world = stand().world();
    const auto brazier =
        world.create()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .with<ecs::model_component>()
            .with<ecs::placed_light_component>()
            .get_entity();
    world.system<ecs::model_system>().assign_static(brazier, brazier_model_).value();
    world.edit<ecs::transform_component>(brazier).set_position(world_at_(
        {static_cast<float32>(foot.x), static_cast<float32>(foot.y), static_cast<float32>(foot.z)}
    ));
    world.edit<ecs::placed_light_component>(brazier) = {
        .range  = brazier_range,
        .offset = brazier_flame - world.get<ecs::model_component>(brazier).get_pivot(),
    };
    ++braziers_;
}

auto torch_scene::place_lantern_(
    vec3i at
) -> ecs::entity {
    auto& world = stand().world();
    const auto lantern =
        world.create().with<ecs::transform_component>().with<ecs::light_component>().get_entity();
    world.edit<ecs::transform_component>(lantern).set_position(world_at_(
        {static_cast<float32>(at.x) + 0.5F,
         static_cast<float32>(at.y) + 0.5F,
         static_cast<float32>(at.z) + 0.5F}
    ));
    world.edit<ecs::light_component>(lantern) = {.range = torch_range};
    ++lanterns_;
    return lantern;
}

auto torch_scene::place_hero_(
    vec3i foot
) -> ecs::entity {
    auto& world     = stand().world();
    auto& models    = world.system<ecs::model_system>();
    auto& hierarchy = world.system<ecs::hierarchy_system>();

    const auto body =
        world.create()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .with<ecs::model_component>()
            .get_entity();
    models.assign_static(body, body_model_).value();
    world.edit<ecs::transform_component>(body).set_position(world_at_(
        {static_cast<float32>(foot.x), static_cast<float32>(foot.y), static_cast<float32>(foot.z)}
    ));
    world.edit<ecs::transform_component>(body).set_rotation(
        math::euler_to_quat({0.0F, math::radians(90.0F), 0.0F})
    );

    arm_ =
        world.create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .with<ecs::model_component>()
            .get_entity();
    models.assign_static(arm_, arm_model_).value();
    world.edit<ecs::transform_component>(arm_).set_position(shoulder);
    hierarchy.set_parent(arm_, body);

    const auto torch =
        world.create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .with<ecs::model_component>()
            .with<ecs::light_component>()
            .get_entity();
    models.assign_static(torch, torch_model_).value();
    world.edit<ecs::transform_component>(torch).set_position(hand);
    hierarchy.set_parent(torch, arm_);
    auto light   = torch_light_(true);
    light.offset = torch_flame - world.get<ecs::model_component>(torch).get_pivot();
    world.edit<ecs::light_component>(torch) = light;
    ++torches_;
    swing_arm_();
    return torch;
}

auto torch_scene::swing_arm_() -> void {
    if (arm_ == ecs::invalid_entity) {
        return;
    }
    const float32 phase = static_cast<float32>(frames_) * 0.02F;
    const float32 lift  = -20.0F + (35.0F * std::sin(phase));
    const float32 turn  = 25.0F * std::sin(phase * 0.6F);
    stand().world().edit<ecs::transform_component>(arm_).set_rotation(
        math::euler_to_quat({math::radians(lift), math::radians(turn), 0.0F})
    );
}

auto torch_scene::set_door_(
    bool shut
) -> void {
    auto edit = stand().grid().begin_edit();
    if (!edit) {
        return;
    }
    const auto done = shut ?
        edit->fill_voxels(door_low_, door_high_, voxel{color_ids::brown[5]}) :
        edit->carve(door_low_, door_high_);
    if (done && edit->commit()) {
        door_shut_ = shut;
    }
}

auto torch_scene::build_room_() -> bool {
    auto& grid = stand().grid();

    int32 lowest = std::numeric_limits<int32>::max();
    for (int32 z = -room_half_z - 2; z <= room_half_z + 2; z += 4) {
        for (int32 x = room_low_x - 2; x <= chamber_high_x + 2; x += 4) {
            const auto surface = grid.get_surface_voxel_y(x, z);
            if (!surface) {
                return false;
            }
            lowest = std::min(lowest, *surface);
        }
    }
    const int32 ceiling = lowest - rock_above;
    floor_              = ceiling - room_height;
    const int32 top     = ceiling - 1;

    {
        auto edit = grid.begin_edit();
        if (!edit) {
            return false;
        }
        const auto count = [this](std::expected<uint32, ecs::world_edit_error> written) -> bool {
            if (!written) {
                return false;
            }
            voxels_ += *written;
            return true;
        };
        const voxel stone{color_ids::gray[8]};
        if (!count(edit->fill_voxels(
                {room_low_x - 2, floor_ - 2, -room_half_z - 2},
                {chamber_high_x + 2, ceiling + 1, room_half_z + 2},
                stone
            )) ||
            !count(
                edit->carve({room_low_x, floor_, -room_half_z}, {wall_x - 1, top, room_half_z})
            ) ||
            !count(
                edit->carve({wall_x + 1, floor_, -room_half_z}, {chamber_high_x, top, room_half_z})
            ) ||
            !count(edit->fill_voxels({4, floor_, 4}, {5, top, 5}, stone))) {
            return false;
        }
        if (view_ == "pillar" &&
            !count(edit->fill_voxels(
                {4, floor_ + 1, -3},
                {4, floor_ + 1, -3},
                voxel{color_ids::amber[8], material_ids::lamp}
            ))) {
            return false;
        }
        if (!edit->commit()) {
            return false;
        }
    }

    door_low_  = {wall_x, floor_, -1};
    door_high_ = {wall_x, floor_ + 4, 1};
    set_door_(false);

    place_brazier_({-9, floor_, 3});
    if (view_ == "pillar") {
        return true;
    }
    static_cast<void>(place_hero_({2, floor_, -3}));
    place_lantern_({17, floor_ + 4, 6});
    place_lantern_({room_low_x + 1, floor_ + 6, -room_half_z + 1});
    return true;
}

auto torch_scene::build_street_() -> bool {
    auto& grid       = stand().grid();
    const int32 half = (street_columns / 2) * street_spacing;
    for (uint32 i = 0; i < torches_wanted_; ++i) {
        const int32 column = static_cast<int32>(i % street_columns);
        const int32 row    = static_cast<int32>(i / street_columns);
        const int32 x      = (column * street_spacing) - half + (street_spacing / 2);
        const int32 z      = (row * street_spacing) + 8;
        const auto surface = grid.get_surface_voxel_y(x, z);
        if (!surface) {
            return false;
        }
        place_torch_on_post_({x, *surface + 1, z});
    }
    const auto ground = grid.get_surface_voxel_y(0, 0);
    floor_            = ground ? *ground + 1 : 0;
    return true;
}

auto torch_scene::crowd_place_(
    uint32 index, uint32 count
) -> vec2f {
    uint32 row     = 0;
    float32 radius = static_cast<float32>(crowd_radius);
    auto room      = static_cast<uint32>(2.0F * math::pi * radius / crowd_gap);
    while (index >= room) {
        index -= room;
        count -= room;
        ++row;
        radius += crowd_gap;
        room = static_cast<uint32>(2.0F * math::pi * radius / crowd_gap);
    }
    const auto turn     = static_cast<float32>(index) + (0.5F * static_cast<float32>(row % 2));
    const float32 angle = 2.0F * math::pi * turn / static_cast<float32>(std::min(count, room));
    const float32 sway  = 0.2F * std::sin(static_cast<float32>((index * 7) + (row * 13)));
    return {std::cos(angle) * (radius + sway), std::sin(angle) * (radius + sway)};
}

auto torch_scene::build_crowd_() -> bool {
    auto& grid    = stand().grid();
    auto& world   = stand().world();
    auto& models  = world.system<ecs::model_system>();
    const auto at = grid.get_surface_voxel_y(0, 0);
    if (!at) {
        return false;
    }
    floor_ = *at + 1;

    const auto side = static_cast<int32>(
        std::ceil(std::sqrt(static_cast<float32>(std::max(torches_wanted_, 1U))))
    );
    for (uint32 i = 0; i < torches_wanted_; ++i) {
        int32 x = 0;
        int32 z = 0;
        std::optional<vec2f> within;
        if (field_spacing_ > 0) {
            const auto row    = static_cast<int32>(i) / side;
            const auto column = static_cast<int32>(i) % side;
            x                 = (column * field_spacing_) - (((side - 1) * field_spacing_) / 2);
            z                 = (row * field_spacing_) - (((side - 1) * field_spacing_) / 2);
        } else if (torches_wanted_ > crowd_sparse) {
            const vec2f spot = crowd_place_(i, torches_wanted_);
            x                = static_cast<int32>(std::floor(spot.x));
            z                = static_cast<int32>(std::floor(spot.y));
            within           = vec2f{
                std::clamp(spot.x - std::floor(spot.x), 0.15F, 0.6F),
                std::clamp(spot.y - std::floor(spot.y), 0.15F, 0.6F)
            };
        } else {
            const float32 angle = 2.0F * math::pi * static_cast<float32>(i) /
                static_cast<float32>(std::max(torches_wanted_, 1U));
            x = static_cast<int32>(std::lround(std::cos(angle) * crowd_radius));
            z = static_cast<int32>(std::lround(std::sin(angle) * crowd_radius));
        }
        const auto surface = grid.get_surface_voxel_y(x, z);
        if (!surface) {
            return false;
        }
        if (bare_) {
            const vec3i foot{x, *surface + 1, z};
            const vec2f inside = within.value_or(vec2f{0.5F, 0.5F});
            drifters_.push_back(
                {place_bare_torch_(foot, inside), bare_flame_at(foot, inside), false}
            );
        } else {
            place_torch_on_post_({x, *surface + 1, z}, within.value_or(vec2f{0.3F, 0.3F}));
        }
    }

    for (uint32 i = 0; i < bodies_wanted_; ++i) {
        const auto body =
            world.create()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .with<ecs::model_component>()
                .get_entity();
        models.assign_static(body, body_model_).value();
        walkers_.push_back({
            .body  = body,
            .phase = 2.0F * math::pi * static_cast<float32>(i) /
                static_cast<float32>(std::max(bodies_wanted_, 1U)),
            .radius = 3.0F + static_cast<float32>(i % 3) * 2.0F,
        });
    }
    move_walkers_();
    return true;
}

auto torch_scene::move_walkers_() -> void {
    auto& world = stand().world();
    auto& grid  = stand().grid();
    for (const walker& each : walkers_) {
        const float32 angle = each.phase + (static_cast<float32>(frames_) * 0.01F);
        const float32 x     = std::cos(angle) * each.radius;
        const float32 z     = std::sin(angle) * each.radius;
        const auto surface  = grid.get_surface_voxel_y(
            static_cast<int32>(std::floor(x)), static_cast<int32>(std::floor(z))
        );
        const float32 y = static_cast<float32>(surface ? *surface + 1 : floor_);
        world.edit<ecs::transform_component>(each.body).set_position(world_at_({x, y, z}));
        world.edit<ecs::transform_component>(each.body).set_rotation(
            math::euler_to_quat({0.0F, -angle, 0.0F})
        );
    }
}

auto torch_scene::build_slope_() -> bool {
    auto& grid    = stand().grid();
    int32 highest = std::numeric_limits<int32>::min();
    for (int32 z = -slope_half; z <= slope_half; z += 4) {
        for (int32 x = -slope_half; x <= slope_half; x += 4) {
            const auto surface = grid.get_surface_voxel_y(x, z);
            if (!surface) {
                return false;
            }
            highest = std::max(highest, *surface);
        }
    }
    floor_ = highest + 1;

    const auto height = [this](int32 x, int32 z) -> int32 {
        return floor_ + (((2 * slope_half) + x + z) / slope_run);
    };
    {
        auto edit = grid.begin_edit();
        if (!edit) {
            return false;
        }
        const int32 top = height(slope_half, slope_half) + slope_clear;
        if (!edit->carve(
                {-slope_half, floor_ - slope_depth, -slope_half}, {slope_half, top, slope_half}
            )) {
            return false;
        }
        const voxel ground{color_ids::green[8]};
        for (int32 z = -slope_half; z <= slope_half; ++z) {
            for (int32 x = -slope_half; x <= slope_half; ++x) {
                const auto written =
                    edit->fill_voxels({x, floor_ - slope_depth, z}, {x, height(x, z), z}, ground);
                if (!written) {
                    return false;
                }
                voxels_ += *written;
            }
        }
        if (!edit->commit()) {
            return false;
        }
    }

    const vec3i foot{0, height(0, 0) + 1, 0};
    place_torch_on_post_(foot);
    for (const vec2i around :
         {vec2i{slope_ring, 0},
          vec2i{-slope_ring, 0},
          vec2i{0, slope_ring},
          vec2i{0, -slope_ring}}) {
        place_torch_on_post_({around.x, height(around.x, around.y) + 1, around.y});
    }
    slope_torch_ = {
        static_cast<float32>(foot.x) + 0.5F,
        static_cast<float32>(foot.y) + slope_lift,
        static_cast<float32>(foot.z) + 0.5F,
    };
    return true;
}

auto torch_scene::slope_pose_() const -> camera_hint {
    const float32 span   = 2.0F * slope_swing;
    const float32 along  = std::fmod(static_cast<float32>(frames_) * slope_turn_, 2.0F * span);
    const float32 swing  = (along < span ? along : (2.0F * span) - along) - slope_swing;
    const float32 around = math::radians(225.0F + swing);
    const vec3f back{std::cos(around) * slope_back, slope_rise, std::sin(around) * slope_back};
    const vec3f eye = world_at_(slope_torch_ + back);
    return camera_hint{
        .offset = eye,
        .pitch  = math::degrees(std::atan2(-back.y, slope_back)),
        .yaw    = math::degrees(std::atan2(-back.x, -back.z)),
        .target = eye,
    };
}

auto torch_scene::swing_camera_() -> void {
    if (pan_ > 0.0F && framing_) {
        const float32 turn = std::sin(static_cast<float32>(frames_) * pan_step);
        const float32 yaw  = math::radians(framing_->yaw);
        const vec3f side =
            world_at_({std::cos(yaw) * turn * pan_, 0.0F, -std::sin(yaw) * turn * pan_});
        auto& moved = stand().camera();
        moved.set_position(framing_->offset + side - world_at_({0.0F, 0.0F, 0.0F}));
        moved.set_rotation(framing_->pitch, framing_->yaw);
        return;
    }
    if (layout_ != torch_layout::crowd || view_ != "slope" || slope_turn_ <= 0.0F) {
        return;
    }
    const camera_hint pose = slope_pose_();
    auto& camera           = stand().camera();
    camera.set_position(pose.offset);
    camera.set_rotation(pose.pitch, pose.yaw);
}

auto torch_scene::walk_camera_() -> void {
    if (!walk_) {
        return;
    }
    const float32 rows =
        static_cast<float32>((torches_wanted_ + street_columns - 1) / street_columns);
    const float32 along = static_cast<float32>(frames_ % 1200) / 1200.0F;
    const vec3f eye     = walk_from_ + world_at_({0.0F, 0.0F, along * rows * street_spacing});
    auto& camera        = stand().camera();
    camera.set_position(eye);
    camera.set_rotation(-20.0F, walk_yaw_);
}

auto torch_scene::on_world_ready() -> void {
    publish_models_();

    bool done = false;
    switch (layout_) {
        case torch_layout::room:
            if (view_ == "sides") {
                done = build_sides_();
            } else {
                done = is_flank_() ? build_flank_() : build_room_();
            }
            break;
        case torch_layout::street:
            done = build_street_();
            break;
        case torch_layout::crowd:
            done = view_ == "slope" ? build_slope_() : build_crowd_();
            break;
    }
    if (!done) {
        failed_ = true;
        log::error(lc_, "{} could not be built", name());
        return;
    }
    built_ = true;

    vec3f eye{};
    float32 pitch = -8.0F;
    float32 yaw   = 90.0F;
    switch (layout_) {
        case torch_layout::room:
            if (view_ == "door") {
                eye = {20.5F, static_cast<float32>(floor_ + 5), 0.5F};
                yaw = -90.0F;
            } else if (view_ == "pillar") {
                eye   = {5.0F, static_cast<float32>(floor_ + 9), 10.0F};
                pitch = -80.0F;
                yaw   = 180.0F;
            } else if (!lit_floor_.empty()) {
                eye   = {-7.5F, static_cast<float32>(floor_ + 5), 9.0F};
                pitch = 0.0F;
                yaw   = 180.0F;
            } else if (view_ == "carpet") {
                eye   = {1.5F, static_cast<float32>(floor_ + 9), 0.5F};
                pitch = -50.0F;
                yaw   = -90.0F;
            } else if (view_ == "flank") {
                eye   = {18.0F, static_cast<float32>(floor_ + 14), 0.5F};
                pitch = -38.0F;
                yaw   = -90.0F;
            } else if (view_ == "foot") {
                eye   = {7.0F, static_cast<float32>(floor_) + 4.5F, -6.0F};
                pitch = -42.0F;
                yaw   = -90.0F;
            } else if (view_ == "leaves") {
                eye   = {12.0F, static_cast<float32>(floor_) + 3.8F, 0.5F};
                pitch = -10.0F;
                yaw   = -90.0F;
            } else if (view_ == "brazier") {
                eye   = {-1.5F, static_cast<float32>(floor_ + 6), 3.5F};
                pitch = -25.0F;
                yaw   = -90.0F;
            } else {
                eye = {-12.5F, static_cast<float32>(floor_ + 5), 0.5F};
            }
            break;
        case torch_layout::street:
            eye   = {0.5F, static_cast<float32>(floor_ + 22), -10.0F};
            pitch = -20.0F;
            yaw   = 0.0F;
            break;
        case torch_layout::crowd:
            eye   = {0.5F, static_cast<float32>(floor_ + 16), -24.0F};
            pitch = -28.0F;
            yaw   = 0.0F;
            break;
    }
    const vec3f at = world_at_(eye);
    framing_       = camera_hint{.offset = at, .pitch = pitch, .yaw = yaw, .target = at};
    if (layout_ == torch_layout::crowd && view_ == "slope") {
        framing_ = slope_pose_();
    }
    if (layout_ == torch_layout::room && view_ == "sides") {
        framing_ = sides_pose_();
    }
    walk_from_ = at;
    walk_yaw_  = yaw;
}

auto torch_scene::tick(
    float32
) -> void {
    if (!built_) {
        return;
    }
    ++frames_;
    swing_arm_();
    move_walkers_();
    walk_camera_();
    swing_camera_();
    drift_flank_();
    drift_sides_();
    if (layout_ == torch_layout::room && !is_flank_() && view_ != "sides" && door_cycles_ &&
        frames_ % door_period == 0) {
        set_door_(!door_shut_);
    }
}

auto torch_scene::collect_report(
    gfx::report& out
) const -> void {
    out.section(name())
        .value("built", built_)
        .value("view", view_)
        .value("torches", static_cast<uint64>(torches_))
        .value("bare", bare_)
        .value("lit_floor", lit_floor_)
        .value("fire_blocks", static_cast<uint64>(fire_blocks_))
        .value("field_spacing", static_cast<int64>(field_spacing_))
        .value("lanterns", static_cast<uint64>(lanterns_))
        .value("braziers", static_cast<uint64>(braziers_))
        .value("bodies", static_cast<uint64>(walkers_.size()))
        .value("walk", walk_)
        .value("door_shut", door_shut_)
        .value("voxels_written", voxels_)
        .value("floor_voxel", static_cast<int64>(floor_));
}

auto torch_scene::ui() -> void {
    ImGui::Text(
        "%s: %s, %u torches, %u lanterns, %u braziers",
        std::string{name()}.c_str(),
        built_ ? "built" : (failed_ ? "failed" : "waiting"),
        torches_,
        lanterns_,
        braziers_
    );
    if (layout_ == torch_layout::room && built_) {
        if (ImGui::Button(door_shut_ ? "open the door" : "shut the door")) {
            set_door_(!door_shut_);
        }
        ImGui::Checkbox("door cycles", &door_cycles_);
    }
}

}  // namespace vw::testbed
