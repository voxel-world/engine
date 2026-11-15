#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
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
        auto& placed = world_->edit<transform_component>(target_);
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

class watcher_system final {
public:
    static constexpr std::string_view system_name = "watcher";

    explicit watcher_system(
        world& w
    )
        : world_{&w} {}

    auto watch(
        entity ent
    ) -> void {
        target_ = ent;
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
            seen_shown_x_ = shown_position_of(*world_, target_).x;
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
    return world_matrix_of(w, ent) * vec3f{};
}

auto shown_position(
    world& w, entity ent
) -> vec3f {
    return shown_position_of(w, ent);
}

}  // namespace

TEST_CASE(
    "a node moved on a tick is shown between where it was and where it went", "[world][shown]"
) {
    world w;
    auto& mover    = w.add_system<mover_system>(tick_stage::intent);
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
    auto& mover       = w.add_system<mover_system>(tick_stage::intent);
    const auto parent = make_node(w);
    const auto child  = make_node(w);
    w.system<hierarchy_system>().set_parent(child, parent);
    w.edit<ecs::transform_component>(child).set_position({10.0F, 0.0F, 0.0F});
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

    w.edit<ecs::transform_component>(ent).set_position({0.0F, 0.0F, 40.0F});
    w.update(0.0F);

    REQUIRE(shown_position(w, ent).z == 40.0F);
}

TEST_CASE(
    "a jump longer than the shown step is not smeared", "[world][shown]"
) {
    world w;
    auto& mover    = w.add_system<mover_system>(tick_stage::intent);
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
    auto& mover      = w.add_system<mover_system>(tick_stage::intent);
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
    "a system showing each frame runs once a frame after the places are shown",
    "[world][shown][ext]"
) {
    world w;
    auto& mover    = w.add_system<mover_system>(tick_stage::intent);
    auto& watcher  = w.add_system<watcher_system>(tick_stage::intent);
    const auto ent = make_node(w);
    w.step();
    watcher.watch(ent);
    const uint32 ticks  = watcher.ticks();
    const uint32 frames = watcher.frames();

    mover.place(ent, {16.0F, 0.0F, 0.0F});
    w.step();
    w.update(tick_seconds / 2.0F);
    w.update(0.0F);

    REQUIRE(watcher.ticks() == ticks + 1);
    REQUIRE(watcher.frames() == frames + 3);
    REQUIRE(watcher.seen_shown_x() == Approx(8.0F));
}

TEST_CASE(
    "only what moved on a tick carries a shown pose", "[world][shown]"
) {
    world w;
    auto& mover     = w.add_system<mover_system>(tick_stage::intent);
    const auto kept = make_node(w);
    const auto went = make_node(w);
    w.edit<transform_component>(kept).set_position({4.0F, 0.0F, 0.0F});
    w.step();

    REQUIRE(w.has<world_transform_component>(kept));
    REQUIRE_FALSE(w.has<moving_transform_component>(kept));
    REQUIRE_FALSE(w.has<moving_transform_component>(went));
    REQUIRE(shown_position_of(w, kept).x == 4.0F);

    mover.place(went, {16.0F, 0.0F, 0.0F});
    w.step();
    REQUIRE(w.has<moving_transform_component>(went));
    REQUIRE_FALSE(w.has<moving_transform_component>(kept));
    REQUIRE(shown_position_of(w, kept).x == 4.0F);
}
