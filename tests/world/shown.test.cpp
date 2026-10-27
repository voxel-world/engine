#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

using namespace vw;
using namespace vw::ecs;
using Catch::Approx;

namespace {

constexpr float32 tick_seconds = 1.0F / 60.0F;

class mover_system final {
public:
    static constexpr std::string_view system_name = "mover";

    explicit mover_system(
        world& w
    )
        : world_{&w} {}

    auto place(
        entity ent, const vec3f& position
    ) -> void {
        target_   = ent;
        position_ = position;
    }

    auto turn(
        entity ent, const quat& rotation
    ) -> void {
        target_   = ent;
        rotation_ = rotation;
    }

    auto update(
        float32
    ) -> void {
        if (!target_.is_valid()) {
            return;
        }
        auto placed = world_->system<transform_system>().modify(target_);
        if (position_) {
            placed.set_position(*position_);
        }
        if (rotation_) {
            placed.set_rotation(*rotation_);
        }
        target_   = invalid_entity;
        position_ = std::nullopt;
        rotation_ = std::nullopt;
    }

private:
    world* world_;
    entity target_;
    std::optional<vec3f> position_;
    std::optional<quat> rotation_;
};

class turner_system final {
public:
    static constexpr std::string_view system_name = "turner";

    explicit turner_system(
        world& w
    )
        : world_{&w} {}

    auto turn(
        entity ent, float32 yaw_radians, std::vector<entity> kept
    ) -> void {
        target_ = ent;
        yaw_    = yaw_radians;
        kept_   = std::move(kept);
    }

    auto update(
        float32
    ) -> void {
        ++ticks_;
    }

    auto show(
        float32
    ) -> void {
        ++frames_;
        if (target_.is_valid()) {
            seen_shown_x_ = world_->get<transform_component>(target_).get_shown_position().x;
            world_->system<transform_system>().turn_shown(target_, yaw_, kept_);
        }
    }

    [[nodiscard]] auto ticks() const -> uint32 {
        return ticks_;
    }

    [[nodiscard]] auto frames() const -> uint32 {
        return frames_;
    }

    [[nodiscard]] auto seen_shown_x() const -> float32 {
        return seen_shown_x_;
    }

private:
    world* world_;
    entity target_;
    float32 yaw_ = 0.0F;
    std::vector<entity> kept_;
    uint32 ticks_         = 0;
    uint32 frames_        = 0;
    float32 seen_shown_x_ = 0.0F;
};

auto make_node(
    world& w
) -> entity {
    return w.create().with<transform_component>().with<hierarchy_component>().get_entity();
}

auto world_position(
    world& w, entity ent
) -> vec3f {
    return w.get<transform_component>(ent).get_world_matrix() * vec3f{};
}

auto shown_position(
    world& w, entity ent
) -> vec3f {
    return w.get<transform_component>(ent).get_shown_position();
}

}  // namespace

TEST_CASE(
    "a node moved on a tick is shown between where it was and where it went", "[world][shown]"
) {
    world w;
    auto& mover    = w.add_system<mover_system>(tick_stage::before_engine);
    const auto ent = make_node(w);
    w.step();

    mover.place(ent, {16.0F, 0.0F, 0.0F});
    w.step();
    REQUIRE(world_position(w, ent).x == 16.0F);
    REQUIRE(shown_position(w, ent).x == 0.0F);

    w.update(tick_seconds / 2.0F);
    REQUIRE(w.into_tick() == Approx(0.5F));
    REQUIRE(world_position(w, ent).x == 16.0F);
    REQUIRE(shown_position(w, ent).x == Approx(8.0F));

    w.update(tick_seconds / 2.0F);
    REQUIRE(shown_position(w, ent).x == 16.0F);
}

TEST_CASE(
    "a child turned with its parent stays at its distance between ticks", "[world][shown]"
) {
    world w;
    auto& mover       = w.add_system<mover_system>(tick_stage::before_engine);
    const auto parent = make_node(w);
    const auto child  = make_node(w);
    w.system<hierarchy_system>().modify(child).set_parent(parent);
    w.system<transform_system>().modify(child).set_position({10.0F, 0.0F, 0.0F});
    w.step();

    mover.turn(parent, math::quat_look_y({1.0F, 0.0F, 0.0F}));
    w.step();
    w.update(tick_seconds / 2.0F);

    const vec3f between = shown_position(w, child);
    const vec3f settled = world_position(w, child);
    REQUIRE(math::length(between) == Approx(10.0F));
    REQUIRE(math::length(settled) == Approx(10.0F));
    REQUIRE(math::dot(between, vec3f{1.0F, 0.0F, 0.0F}) == Approx(10.0F * std::sqrt(0.5F)));
}

TEST_CASE(
    "a node placed outside a tick is shown there at once", "[world][shown]"
) {
    world w;
    const auto ent = make_node(w);
    w.step();

    w.system<transform_system>().modify(ent).set_position({0.0F, 0.0F, 40.0F});
    w.update(0.0F);

    REQUIRE(shown_position(w, ent).z == 40.0F);
}

TEST_CASE(
    "a jump longer than the shown step is not smeared", "[world][shown]"
) {
    world w;
    auto& mover    = w.add_system<mover_system>(tick_stage::before_engine);
    const auto ent = make_node(w);
    w.step();

    const float32 far = transform_system::longest_shown_step *
        static_cast<float32>(default_world_units_per_voxel) * 2.0F;
    mover.place(ent, {far, 0.0F, 0.0F});
    w.step();
    w.update(tick_seconds / 2.0F);

    REQUIRE(shown_position(w, ent).x == far);
}

TEST_CASE(
    "a frame without a tick reports only what it showed", "[world][shown]"
) {
    world w;
    auto& mover      = w.add_system<mover_system>(tick_stage::before_engine);
    const auto ent   = make_node(w);
    const auto still = make_node(w);
    w.step();
    w.clear_changed();

    mover.place(ent, {16.0F, 0.0F, 0.0F});
    w.step();
    w.clear_changed();

    w.update(tick_seconds / 4.0F);
    const auto& shown = w.changed<shown_transform>();
    REQUIRE(std::ranges::contains(shown, ent));
    REQUIRE_FALSE(std::ranges::contains(shown, still));
    REQUIRE(w.changed<transform_component>().empty());
}

TEST_CASE(
    "a system showing each frame runs once a frame after the places are shown", "[world][shown][ext]"
) {
    world w;
    auto& mover    = w.add_system<mover_system>(tick_stage::before_engine);
    auto& turner   = w.add_system<turner_system>(tick_stage::before_engine);
    const auto ent = make_node(w);
    w.step();
    turner.turn(ent, 0.0F, {});
    const uint32 ticks  = turner.ticks();
    const uint32 frames = turner.frames();

    mover.place(ent, {16.0F, 0.0F, 0.0F});
    w.step();
    w.update(tick_seconds / 2.0F);
    w.update(0.0F);

    REQUIRE(turner.ticks() == ticks + 1);
    REQUIRE(turner.frames() == frames + 3);
    REQUIRE(turner.seen_shown_x() == Approx(8.0F));
}

TEST_CASE(
    "a node turned for the show turns its children but not the kept ones, for that frame only",
    "[world][shown]"
) {
    world w;
    auto& turner      = w.add_system<turner_system>(tick_stage::before_engine);
    const auto parent = make_node(w);
    const auto turned = make_node(w);
    const auto kept   = make_node(w);
    w.system<hierarchy_system>().modify(turned).set_parent(parent);
    w.system<hierarchy_system>().modify(kept).set_parent(parent);
    w.system<transform_system>().modify(parent).set_position({5.0F, 0.0F, 0.0F});
    w.system<transform_system>().modify(turned).set_position({10.0F, 0.0F, 0.0F});
    w.system<transform_system>().modify(kept).set_position({0.0F, 0.0F, 10.0F});
    w.step();

    turner.turn(parent, std::numbers::pi_v<float32> * 0.5F, {kept});
    w.update(0.0F);
    const vec3f turned_at = shown_position(w, turned);
    const vec3f kept_at   = shown_position(w, kept);
    REQUIRE(turned_at.x == Approx(5.0F));
    REQUIRE(turned_at.z == Approx(-10.0F));
    REQUIRE(kept_at.x == Approx(5.0F));
    REQUIRE(kept_at.z == Approx(10.0F));
    REQUIRE(shown_position(w, parent).x == Approx(5.0F));
    REQUIRE(world_position(w, turned).x == Approx(15.0F));

    turner.turn(invalid_entity, 0.0F, {});
    w.update(0.0F);
    REQUIRE(shown_position(w, turned).x == Approx(15.0F));
    REQUIRE(shown_position(w, turned).z == Approx(0.0F).margin(1e-4));
}
