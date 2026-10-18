module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.physics;
import vw.gfx;

namespace vw::testbed {

namespace {

auto unit_of(uint32 counter, uint32 lane) -> float32 {
    uint64 mixed = (static_cast<uint64>(counter) * 0x9E3779B97F4A7C15ULL) ^
                   (static_cast<uint64>(lane) * 0xC2B2AE3D27D4EB4FULL);
    mixed ^= mixed >> 30U;
    mixed *= 0xBF58476D1CE4E5B9ULL;
    mixed ^= mixed >> 27U;
    return static_cast<float32>(mixed & 0xFFFFU) / 65535.0f;
}

}  // namespace

physics_pile_scene::physics_pile_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}
    , things_asked_{std::max(args.count("--things", 100), 1U)}
    , tossed_asked_{args.count("--tossed", 10)}
    , walkers_asked_{args.count("--walkers", 10)}
    , particles_asked_{args.count("--particles", 0)}
    , standing_{args.flag("--standing")} {
    tossed_asked_ = std::min(tossed_asked_, things_asked_);
}

auto physics_pile_scene::pile_xz_(
    std::size_t pile
) const -> vec2f {
    return {static_cast<float32>(pile) * 4.0f * pile_radius_(), 0.0f};
}

auto physics_pile_scene::pile_radius_() const -> float32 {
    const auto cells = (things_asked_ + layers - 1) / layers;
    const auto side  = static_cast<float32>(std::ceil(std::sqrt(static_cast<float32>(cells))));
    return std::max(side * thing_spacing * 0.5f, thing_spacing);
}

auto physics_pile_scene::surface_at_(
    const vec2f& at
) const -> std::optional<float32> {
    const auto units   = static_cast<float32>(stand().world_units_per_voxel());
    const auto surface = stand().grid().get_surface_voxel_y(
        static_cast<int32>(std::floor(at.x / units)), static_cast<int32>(std::floor(at.y / units))
    );
    if (!surface) {
        return std::nullopt;
    }
    return static_cast<float32>(*surface + 1) * units;
}

// см. docs/optimization.md#c7-физика-под-нагрузкой
auto physics_pile_scene::spawn_piles_() -> bool {
    const std::size_t piles = 1;
    const float32 reach     = pile_radius_() + walker_extents.x;
    std::vector<float32> highest;
    for (std::size_t pile = 0; pile < piles; ++pile) {
        const vec2f middle = pile_xz_(pile);
        float32 top        = std::numeric_limits<float32>::lowest();
        for (const vec2f corner : {vec2f{-reach, -reach}, vec2f{reach, -reach}, vec2f{-reach, reach},
                                   vec2f{reach, reach}, vec2f{0.0f, 0.0f}}) {
            const auto ground = surface_at_(middle + corner);
            if (!ground) {
                return false;
            }
            top = std::max(top, *ground);
        }
        highest.push_back(top);
    }

    auto& registry = stand().world().resource<asset::model_registry>();
    for (std::size_t shape = 0; shape < shapes.size(); ++shape) {
        const thing_shape& one = shapes[shape];
        models_[shape] = registry.has(one.model) ? registry.get(one.model) : registry.create(one.model, one.size);
        models_[shape]->fill(one.fill);
        models_[shape]->set_pivot({
            static_cast<float32>(one.size.x) * 0.5f, 0.0f, static_cast<float32>(one.size.z) * 0.5f
        });
    }

    const auto cells  = (things_asked_ + layers - 1) / layers;
    const auto side   = static_cast<uint32>(std::ceil(std::sqrt(static_cast<float32>(cells))));
    const float32 mid = static_cast<float32>(side - 1) * 0.5f;
    things_.assign(piles, {});
    for (std::size_t pile = 0; pile < piles; ++pile) {
        const vec2f middle = pile_xz_(pile);
        grounds_.push_back(*surface_at_(middle));
        for (uint32 index = 0; index < things_asked_; ++index) {
            const uint32 cell = index / layers;
            const vec2f at{
                middle.x + ((static_cast<float32>(cell % side) - mid) * thing_spacing) + (unit_of(index, 0) * 4.0f),
                middle.y + ((static_cast<float32>(cell / side) - mid) * thing_spacing) + (unit_of(index, 1) * 4.0f),
            };
            const float32 layer = static_cast<float32>(index % layers) * layer_rise;
            spawn_thing_(pile, index, at, highest[pile] + drop_lift + layer);
        }
        for (uint32 index = 0; index < walkers_asked_; ++index) {
            spawn_walker_(pile, index, highest[pile]);
        }
    }
    log::info(
        "physics-pile: {} piles of {} things, {} tossed, {} walkers each, {} particles",
        piles, things_asked_, tossed_asked_, walkers_asked_, particles_asked_
    );
    return true;
}

auto physics_pile_scene::spawn_thing_(
    std::size_t pile, uint32 index, const vec2f& at, float32 height
) -> void {
    auto& world             = stand().world();
    const thing_shape& kind = shapes[index % shapes.size()];
    const auto ent          = world.create()
        .with<ecs::hierarchy_component>()
        .with<ecs::transform_component>()
        .with<ecs::spatial_component>()
        .with<ecs::rigid_body_component>()
        .with<ecs::collider_component>()
        .with<ecs::model_component>()
        .get_entity();
    world.system<ecs::model_system>().modify(ent).set_model(models_[index % shapes.size()]);
    const vec3f size{
        static_cast<float32>(kind.size.x), static_cast<float32>(kind.size.y), static_cast<float32>(kind.size.z)
    };
    world.system<ecs::collider_system>()
        .modify(ent)
        .set_body(size, {0.0f, size.y * 0.5f, 0.0f})
        .set_collides_with(
            ecs::spatial_layer::prop | ecs::spatial_layer::fixture | ecs::spatial_layer::character |
            ecs::spatial_layer::limb
        );
    world.system<ecs::physics_system>().make_loose(ent, kind.mass);
    world.system<ecs::spatial_system>().modify(ent).set_layer(ecs::spatial_layer::prop);
    world.system<ecs::transform_system>()
        .modify(ent)
        .set_position({at.x, height, at.y})
        .set_rotation(math::euler_to_quat({0.0f, unit_of(index, 2) * 2.0f * math::pi, 0.0f}));
    things_[pile].push_back(ent);
}

auto physics_pile_scene::spawn_walker_(
    std::size_t pile, uint32 index, float32 height
) -> void {
    auto& world         = stand().world();
    const float32 phase = static_cast<float32>(index) * 2.0f * math::pi / static_cast<float32>(walkers_asked_);
    const vec2f middle  = pile_xz_(pile);
    const float32 ring  = pile_radius_();
    const auto ent      = world.create()
        .with<ecs::hierarchy_component>()
        .with<ecs::transform_component>()
        .with<ecs::spatial_component>()
        .with<ecs::rigid_body_component>()
        .with<ecs::collider_component>()
        .with<ecs::character_controller_component>()
        .get_entity();
    world.system<ecs::spatial_system>().modify(ent).set_layer(ecs::spatial_layer::character);
    world.system<ecs::collider_system>().modify(ent).set_body(walker_extents, {0.0f, walker_extents.y * 0.5f, 0.0f});
    world.system<ecs::transform_system>().modify(ent).set_position({
        middle.x + (std::cos(phase) * ring), height, middle.y + (std::sin(phase) * ring)
    });
    walkers_.push_back({.ent = ent, .pile = pile, .phase = phase});
}

// см. docs/optimization.md#c7-физика-под-нагрузкой
auto physics_pile_scene::toss_() -> void {
    if (tossed_asked_ == 0) {
        return;
    }
    const uint32 period = std::max(toss_round / tossed_asked_, 1U);
    if (frame_ % period != 0) {
        return;
    }
    const uint32 turn = (frame_ / period) % tossed_asked_;
    auto& world       = stand().world();
    for (std::size_t pile = 0; pile < things_.size(); ++pile) {
        const ecs::entity ent = things_[pile][turn];
        const vec3f at        = world.get<ecs::transform_component>(ent).get_position();
        const vec2f middle    = pile_xz_(pile);
        vec2f inward{middle.x - at.x, middle.y - at.z};
        const float32 away = math::length(inward);
        inward             = away > math::epsilon ? inward * (toss_lean / away) : vec2f{0.0f, 0.0f};
        world.system<ecs::physics_system>().modify(ent).set_velocity({inward.x, toss_speed, inward.y});
    }
}

// см. docs/optimization.md#c7-физика-под-нагрузкой
auto physics_pile_scene::walk_() -> void {
    auto& world         = stand().world();
    auto& physics       = world.system<ecs::physics_system>();
    const float32 ring  = pile_radius_();
    const float32 swing = standing_ ? 0.0f : std::sin(static_cast<float32>(frame_) * arm_swing);
    for (const walker& one : walkers_) {
        const vec3f at     = world.get<ecs::transform_component>(one.ent).get_position();
        const vec2f middle = pile_xz_(one.pile);
        const vec2f out{at.x - middle.x, at.z - middle.y};
        const float32 far = std::max(math::length(out), math::epsilon);
        const vec2f radial = out * (1.0f / far);
        const vec2f along{-radial.y, radial.x};
        const vec2f wish = (along * walker_speed) + (radial * ((ring - far) * walker_pull));
        if (!standing_) {
            const float32 fall = world.get<ecs::rigid_body_component>(one.ent).get_velocity().y;
            physics.modify(one.ent).set_velocity({wish.x, fall, wish.y});
        }

        const vec3f ahead{along.x, 0.0f, along.y};
        const vec3f side{radial.x, 0.0f, radial.y};
        const auto axes   = physics::axes_of(math::quat_look_y(ahead));
        const float32 own = standing_ ? 0.0f : std::sin((static_cast<float32>(frame_) * arm_swing) + one.phase);
        const std::array<physics::oriented_box, ecs::physics_system::most_driven_boxes> limbs{{
            {.center = at + (side * 8.0f) + vec3f{0.0f, 16.0f, 0.0f} + (ahead * (own * 6.0f)), .axes = axes,
             .half = {1.5f, 5.0f, 1.5f}},
            {.center = at - (side * 8.0f) + vec3f{0.0f, 16.0f, 0.0f} - (ahead * (own * 6.0f)), .axes = axes,
             .half = {1.5f, 5.0f, 1.5f}},
            {.center = at + (side * 3.0f) + vec3f{0.0f, 4.0f, 0.0f} - (ahead * (swing * 4.0f)), .axes = axes,
             .half = {2.0f, 4.0f, 2.0f}},
            {.center = at - (side * 3.0f) + vec3f{0.0f, 4.0f, 0.0f} + (ahead * (swing * 4.0f)), .axes = axes,
             .half = {2.0f, 4.0f, 2.0f}},
        }};
        for (std::size_t slot = 0; slot < limbs.size(); ++slot) {
            physics.drive_box(one.ent, slot, limbs[slot], ecs::spatial_layer::limb);
        }
    }
}

auto physics_pile_scene::spray_() -> void {
    if (particles_asked_ == 0) {
        return;
    }
    auto& pool = stand().world().system<ecs::particle_system>().pool();
    if (!spark_) {
        pool.resize(std::max(particles_asked_ + (particles_asked_ / 8U), ecs::particle_pool::default_capacity));
        spark_ = pool.add_recipe({
            .seconds =
                static_cast<float32>(particles_asked_) / (static_cast<float32>(particles_a_frame) * frames_a_second),
            .fade_seconds = 0.5f,
            .size         = 2.0f,
            .meets        = ecs::spatial_layer::prop,
        });
    }
    for (uint32 index = 0; index < particles_a_frame; ++index) {
        const uint32 counter = sprayed_++;
        const std::size_t pile = counter % things_.size();
        const vec2f middle     = pile_xz_(pile);
        const float32 angle    = unit_of(counter, 3) * 2.0f * math::pi;
        const float32 push     = fountain_spread * unit_of(counter, 4);
        pool.spawn(
            *spark_,
            {
                .position = {middle.x, grounds_[pile] + fountain_rise, middle.y},
                .velocity = {std::cos(angle) * push, 80.0f + (120.0f * unit_of(counter, 5)), std::sin(angle) * push},
                .look     = voxel{static_cast<uint8>(1U + (counter % 80U))},
            }
        );
    }
}

auto physics_pile_scene::settled_count_() const -> uint32 {
    const auto& physics = stand().world().system<ecs::physics_system>();
    uint32 settled      = 0;
    for (const auto& pile : things_) {
        for (std::size_t index = tossed_asked_; index < pile.size(); ++index) {
            const physics::body_id body = physics.body_of(pile[index]);
            settled += physics.space().contains(body) && physics.space().is_asleep(body) ? 1U : 0U;
        }
    }
    return settled;
}

auto physics_pile_scene::has_settled_() const -> bool {
    const auto still = static_cast<float32>(things_.size() * (things_asked_ - tossed_asked_));
    return static_cast<float32>(settled_count_()) >= still * settled_share ||
        frame_ - spawned_frame_ >= most_settle_frames;
}

auto physics_pile_scene::is_ready() const -> bool {
    const auto alive = stand().world().system<ecs::particle_system>().pool().stats().alive;
    return walking_ && alive * 20U >= particles_asked_ * 19U;
}

// см. docs/optimization.md#c7-физика-под-нагрузкой
auto physics_pile_scene::tick(float32) -> void {
    auto& world = stand().world();
    if (!spawned_) {
        if (!spawn_piles_()) {
            return;
        }
        spawned_       = true;
        spawned_frame_ = frame_;
    }

    ++frame_;
    toss_();
    spray_();
    if (!walking_ && has_settled_()) {
        walking_ = true;
        if (frame_ - spawned_frame_ >= most_settle_frames) {
            log::warn("physics-pile: the pile did not settle in {} frames, measuring it anyway", most_settle_frames);
        }
    }
    if (walking_) {
        walk_();
    }
    if (is_ready()) {
        const auto& report = world.system<ecs::physics_system>().solver_report();
        ++counted_frames_;
        awake_sum_ += report.awake;
        contacts_sum_ += report.contacts;
        swept_sum_ += report.swept;
    }
}

auto physics_pile_scene::collect_report(gfx::report& out) const -> void {
    const auto& report  = stand().world().system<ecs::physics_system>().solver_report();
    const auto counted  = static_cast<float64>(std::max<uint64>(counted_frames_, 1));
    out.section(name())
        .value("things", static_cast<int64>(things_asked_))
        .value("tossed", static_cast<int64>(tossed_asked_))
        .value("walkers", static_cast<int64>(walkers_asked_))
        .value("zones", static_cast<int64>(things_.size()))
        .value("standing", standing_ ? "yes" : "no")
        .value("awake", static_cast<float64>(awake_sum_) / counted, 1)
        .value("asleep", static_cast<int64>(report.asleep))
        .value("frozen", static_cast<int64>(report.frozen))
        .value("contacts", static_cast<float64>(contacts_sum_) / counted, 1)
        .value("swept", static_cast<float64>(swept_sum_) / counted, 2)
        .value("particles", static_cast<int64>(stand().world().system<ecs::particle_system>().pool().stats().alive));
}

auto physics_pile_scene::ui() -> void {
    const auto& report = stand().world().system<ecs::physics_system>().solver_report();
    ImGui::Text(
        "physics-pile: %u things, %u walkers, awake %u, asleep %u, frozen %u, contacts %u", things_asked_,
        walkers_asked_, report.awake, report.asleep, report.frozen, report.contacts
    );
}

}  // namespace vw::testbed
