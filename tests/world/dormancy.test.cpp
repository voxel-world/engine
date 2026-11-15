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

constexpr float32 dormant_tick = 1.0F / 60.0F;

struct runtime_payload {
    explicit runtime_payload(
        int32& released
    )
        : released{&released} {}
    ~runtime_payload() {
        ++*released;
    }
    int32* released;
    int32 progress = 37;
};

struct runtime_state {
    explicit runtime_state(
        int32& released
    )
        : payload{std::make_unique<runtime_payload>(released)} {}
    std::unique_ptr<runtime_payload> payload;
};

struct unsupported_state {
    unsupported_state()                         = default;
    unsupported_state(const unsupported_state&) = delete;
    unsupported_state(unsupported_state&&) noexcept(false) {}
};

class dormant_scene {
public:
    dormant_scene() {
        auto grid = std::make_unique<world_grid>(w, 8);
        grid->register_column({0, 0}, {});
        w.system<world_grid_system>().set_grid(std::move(grid));
        w.system<physics_system>().set_gravity(0.0F);
    }

    auto node(
        vec3f position = {128.0F, 128.0F, 128.0F}
    ) -> entity {
        const entity made =
            w.create()
                .with<hierarchy_component>()
                .with<transform_component>()
                .with<spatial_component>()
                .with<collider_component>()
                .get_entity();
        w.edit<transform_component>(made).set_position(position);
        w.edit<collider_component>(made).set_body({4.0F, 4.0F, 4.0F}, {});
        return made;
    }

    auto child(
        entity parent, vec3f local = {12.0F, 0.0F, 0.0F}
    ) -> entity {
        const entity made = node(local);
        w.system<hierarchy_system>().set_parent(made, parent);
        return made;
    }

    auto dynamic(
        entity owner
    ) -> vw::content::model_ref {
        auto& models = w.system<model_system>();
        auto built   = models.store().create_builder({4, 4, 4});
        REQUIRE(built);
        REQUIRE(built->fill(voxel{7}));
        auto owned = models.store().create_dynamic(std::move(*built));
        REQUIRE(owned);
        const auto ref = owned->reference();
        REQUIRE(models.adopt(owner, models.store(), std::move(*owned)));
        REQUIRE(models.edit(owner, [](auto& access) { access.set_voxel(1, 1, 1, voxel{9}); }));
        return ref;
    }

    auto warm() -> void {
        w.step();
        w.clear_changed();
    }

    auto spatial_owners() -> std::vector<entity> {
        std::vector<entity> result;
        w.system<spatial_system>().query_all(
            spatial::aabb{{-2048.0F, -2048.0F, -2048.0F}, {2048.0F, 2048.0F, 2048.0F}}, result
        );
        std::ranges::sort(result, [](entity a, entity b) { return a < b; });
        return result;
    }

    auto physical_owners() -> std::vector<entity> {
        const auto& space = w.system<physics_system>().space();
        std::vector<physics::body_id> bodies;
        static_cast<void>(space.overlap(
            nullptr,
            physics::upright_box({-2048.0F, -2048.0F, -2048.0F}, {2048.0F, 2048.0F, 2048.0F}),
            physics::every_layer,
            bodies
        ));
        std::vector<entity> result;
        for (const auto body : bodies) {
            result.push_back(physics_system::owner_entity(space.owner_of(body)));
        }
        std::ranges::sort(result, [](entity a, entity b) { return a < b; });
        return result;
    }

    world w;
};

class lifecycle_probe {
public:
    static constexpr std::string_view system_name = "lifecycle_probe";
    explicit lifecycle_probe(
        world& w
    )
        : w{&w} {}
    auto update(
        float32
    ) -> void {
        if (target.is_valid()) {
            const auto result = w->deactivate(target);
            REQUIRE_FALSE(result);
            failure = result.error();
        }
    }
    world* w;
    entity target;
    std::optional<world_dormancy_error> failure;
};

}  // namespace

TEST_CASE(
    "world dormancy preserves a closed hierarchy and unique dynamic model ownership",
    "[world][dormancy]"
) {
    int32 released = 0;
    dormant_scene scene;
    const entity root     = scene.node();
    const entity child    = scene.child(root);
    const entity tip      = scene.child(child, {8.0F, 0.0F, 0.0F});
    const entity neighbor = scene.node({256.0F, 128.0F, 128.0F});
    scene.w.modify(root).with<runtime_state>(runtime_state{released});
    const auto reference = scene.dynamic(child);
    auto& models         = scene.w.system<model_system>();
    const auto revision  = models.read(child).revision();
    auto retained        = models.capture(child);
    REQUIRE(retained);
    auto* payload = scene.w.get<runtime_state>(root).payload.get();
    scene.warm();
    REQUIRE(scene.spatial_owners().size() == 4);
    REQUIRE(scene.physical_owners().size() == 4);
    for (uint32 cycle = 0; cycle < 3; ++cycle) {
        REQUIRE(scene.w.deactivate(root));
        for (const entity owner : {root, child, tip}) {
            CHECK(scene.w.registry().dormant(owner));
            CHECK_FALSE(scene.w.has<transform_component>(owner));
            CHECK(std::ranges::contains(scene.w.registry().changed<model_component>(), owner));
            CHECK(
                std::ranges::contains(scene.w.registry().changed<model_bounds_component>(), owner)
            );
            CHECK(std::ranges::contains(scene.w.registry().changed<shown_transform>(), owner));
        }
        CHECK(scene.w.destroyed().empty());
        CHECK(scene.spatial_owners() == std::vector{neighbor});
        CHECK(scene.physical_owners() == std::vector{neighbor});
        scene.w.modify(child).without<model_component>();
        for (uint32 tick = 0; tick < 3; ++tick) {
            scene.w.step();
        }
        CHECK(models.store().acquire_read(reference).has_value());
        CHECK(retained->view().get_voxel(1, 1, 1) == voxel{9});
        CHECK(released == 0);
        scene.w.clear_changed();
        REQUIRE(scene.w.reactivate(root));
        CHECK(scene.spatial_owners().size() == 4);
        CHECK(scene.physical_owners().size() == 4);
        CHECK(scene.w.get<hierarchy_component>(root).children == std::vector{child});
        CHECK(scene.w.get<hierarchy_component>(child).parent == root);
        CHECK(scene.w.get<hierarchy_component>(child).children == std::vector{tip});
        CHECK(scene.w.get<hierarchy_component>(tip).parent == child);
        CHECK(models.reference(child) == reference);
        CHECK(models.read(child).revision() == revision);
        CHECK(scene.w.get<model_bounds_component>(child).valid);
        CHECK(scene.w.get<runtime_state>(root).payload.get() == payload);
        CHECK(payload->progress == 37);
        scene.w.clear_changed();
    }
    REQUIRE(models.edit(child, [](auto& access) { access.set_voxel(2, 2, 2, voxel{11}); }));
    CHECK(models.read(child).revision() > revision);
    CHECK(models.read(child).get_voxel(2, 2, 2) == voxel{11});
    CHECK(retained->view().get_voxel(2, 2, 2) == voxel{7});
}

TEST_CASE(
    "world dormancy pauses animation phase and discards previously fired events",
    "[world][dormancy][animation]"
) {
    dormant_scene scene;
    const entity root    = scene.node();
    const entity child   = scene.child(root);
    const entity control = scene.node({256.0F, 128.0F, 128.0F});
    scene.w.modify(child).with<animation_target_component>();
    scene.w.edit<animation_target_component>(child).name = "part";
    auto clip = scene.w.resource<vw::content::animation_clip_registry>().create("dormant_motion");
    vw::content::animation_track track{"part", 60.0F};
    auto channel = vw::content::make_animation_channel<vw::content::animation_property::position>();
    channel.add({0.0F, vec3f{12.0F, 0.0F, 0.0F}});
    channel.add({4.0F, vec3f{12.0F, 4.0F, 0.0F}});
    track.add<vw::content::animation_property::position>(std::move(channel));
    clip->add_track(std::move(track));
    clip->set_events({{0.0F, "start", ""}});
    auto& animation = scene.w.system<animation_system>();
    animation.set_target_fps(60.0F);
    for (const entity owner : {root, control}) {
        scene.w.modify(owner).with<animation_player_component>();
        animation.blend_to(owner, 0, clip);
        auto& layer     = scene.w.edit<animation_player_component>(owner).layer(0);
        layer.loop_mode = vw::content::animation_loop_mode::loop;
        layer.play();
    }
    scene.w.step();
    const float32 phase = scene.w.get<animation_player_component>(root).layer(0).time;
    REQUIRE(phase > 0.0F);
    REQUIRE_FALSE(scene.w.get<animation_events_component>(root).fired.empty());
    const vec3f pose = scene.w.get<transform_component>(child).get_position();
    scene.w.clear_changed();
    REQUIRE(scene.w.deactivate(root));
    for (uint32 tick = 0; tick < 30; ++tick) {
        scene.w.step();
    }
    REQUIRE(scene.w.get<animation_player_component>(control).layer(0).time > phase + 0.25F);
    scene.w.clear_changed();
    REQUIRE(scene.w.reactivate(root));
    CHECK(scene.w.get<animation_player_component>(root).layer(0).time == Approx(phase));
    CHECK(scene.w.get<transform_component>(child).get_position() == pose);
    CHECK(scene.w.get<animation_events_component>(root).fired.empty());
    scene.w.step();
    const float32 resumed = scene.w.get<animation_player_component>(root).layer(0).time;
    CHECK(resumed > phase);
    CHECK(resumed < phase + 0.05F);
    CHECK(scene.w.get<animation_events_component>(root).fired.empty());
}

TEST_CASE(
    "a singleton without hierarchy can be parked and rejects invalid lifecycle states",
    "[world][dormancy]"
) {
    world w;
    const entity singleton = w.create().with<transform_component>().get_entity();
    const auto wrong       = w.reactivate(singleton);
    REQUIRE_FALSE(wrong);
    CHECK(wrong.error() == world_dormancy_error::wrong_state);
    REQUIRE(w.deactivate(singleton));
    const auto repeated = w.deactivate(singleton);
    REQUIRE_FALSE(repeated);
    CHECK(repeated.error() == world_dormancy_error::wrong_state);
    REQUIRE(w.reactivate(singleton));
    const auto invalid = w.deactivate(invalid_entity);
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error() == world_dormancy_error::invalid_entity);
}

TEST_CASE(
    "world dormancy rejects nonroots and malformed hierarchy atomically", "[world][dormancy]"
) {
    dormant_scene scene;
    const entity root  = scene.node();
    const entity child = scene.child(root);
    scene.warm();
    world_dormancy_error expected = world_dormancy_error::malformed_group;
    entity target                 = root;
    SECTION("a child cannot stand in for its root") {
        target   = child;
        expected = world_dormancy_error::not_root;
    }
    SECTION("child parent is not reciprocal") {
        scene.w.registry().get<hierarchy_component>(child).parent = invalid_entity;
    }
    SECTION("a root lists a child twice") {
        scene.w.registry().get<hierarchy_component>(root).children.push_back(child);
    }
    SECTION("a descendant links back to the root") {
        scene.w.registry().get<hierarchy_component>(child).children.push_back(root);
    }
    const auto spatial_before  = scene.spatial_owners();
    const auto physical_before = scene.physical_owners();
    const auto result          = scene.w.deactivate(target);
    REQUIRE_FALSE(result);
    CHECK(result.error() == expected);
    CHECK(scene.w.registry().alive(root));
    CHECK(scene.w.registry().alive(child));
    CHECK(scene.spatial_owners() == spatial_before);
    CHECK(scene.physical_owners() == physical_before);
}

TEST_CASE(
    "world dormancy rejects incoming and outgoing socket and slot references", "[world][dormancy]"
) {
    dormant_scene scene;
    const entity root    = scene.node();
    const entity child   = scene.child(root);
    const entity outside = scene.node({256.0F, 128.0F, 128.0F});
    scene.warm();
    SECTION("incoming socket attachment") {
        scene.w.modify(outside).with(
            socket_component{{socket_point{.name = "hold", .attached = {{.item = child}}}}}
        );
    }
    SECTION("outgoing socket attachment") {
        scene.w.modify(root).with(
            socket_component{{socket_point{.name = "hold", .attached = {{.item = outside}}}}}
        );
    }
    SECTION("incoming slot content") {
        scene.w.modify(outside).with(slot_content_component{child});
    }
    SECTION("outgoing slot content") {
        scene.w.modify(child).with(slot_content_component{outside});
    }
    SECTION("incoming variant content") {
        scene.w.modify(outside).with(variant_slot_component{.content = {child}});
    }
    SECTION("outgoing variant content") {
        scene.w.modify(root).with(variant_slot_component{.content = {outside}});
    }
    const auto before = scene.spatial_owners();
    const auto result = scene.w.deactivate(root);
    REQUIRE_FALSE(result);
    CHECK(result.error() == world_dormancy_error::external_reference);
    CHECK(scene.w.registry().alive(root));
    CHECK(scene.w.registry().alive(child));
    CHECK(scene.spatial_owners() == before);
}

TEST_CASE(
    "world resume rechecks references added by active entities while a unit is dormant",
    "[world][dormancy]"
) {
    dormant_scene scene;
    const entity root    = scene.node();
    const entity child   = scene.child(root);
    const entity outside = scene.node({256.0F, 128.0F, 128.0F});
    scene.warm();
    REQUIRE(scene.w.deactivate(root));
    SECTION("incoming hierarchy child") {
        scene.w.registry().get<hierarchy_component>(outside).children.push_back(child);
    }
    SECTION("incoming socket attachment") {
        scene.w.modify(outside).with(
            socket_component{{socket_point{.name = "hold", .attached = {{.item = child}}}}}
        );
    }
    SECTION("incoming variant content") {
        scene.w.modify(outside).with(variant_slot_component{.content = {child}});
    }
    SECTION("incoming slot content") {
        scene.w.modify(outside).with(slot_content_component{child});
    }
    const auto blocked = scene.w.reactivate(root);
    REQUIRE_FALSE(blocked);
    CHECK(blocked.error() == world_dormancy_error::external_reference);
    CHECK(scene.w.registry().dormant(root));
    CHECK(scene.w.registry().dormant(child));
    CHECK(scene.spatial_owners() == std::vector{outside});
    CHECK(scene.physical_owners() == std::vector{outside});
    scene.w.registry().get<hierarchy_component>(outside).children.clear();
    scene.w.modify(outside)
        .without<socket_component>()
        .without<variant_slot_component>()
        .without<slot_content_component>();
    REQUIRE(scene.w.reactivate(root));
    CHECK(scene.w.registry().alive(root));
    CHECK(scene.w.registry().alive(child));
    CHECK(scene.spatial_owners().size() == 3);
    CHECK(scene.physical_owners().size() == 3);
}

TEST_CASE(
    "unsupported world lifetimes leave model ownership and queries untouched", "[world][dormancy]"
) {
    dormant_scene scene;
    const entity root    = scene.node();
    const entity child   = scene.child(root);
    const auto reference = scene.dynamic(child);
    scene.warm();
    SECTION("fixture") {
        scene.w.modify(root).with<fixture_component>();
    }
    SECTION("world grid payload") {
        scene.w.modify(child).with<world_grid_component>();
    }
    SECTION("viewer") {
        scene.w.modify(root).with<world_view_component>();
    }
    SECTION("direct fixed body") {
        static_cast<void>(scene.w.system<physics_system>().add_fixed_box(
            root,
            {.center = {128.0F, 128.0F, 128.0F}, .half = {1.0F, 1.0F, 1.0F}},
            physics::every_layer
        ));
    }
    SECTION("component that cannot be moved without throwing") {
        scene.w.modify(child).with<unsupported_state>();
    }
    const auto spatial_before  = scene.spatial_owners();
    const auto physical_before = scene.physical_owners();
    const auto result          = scene.w.deactivate(root);
    REQUIRE_FALSE(result);
    CHECK(result.error() == world_dormancy_error::unsupported_component);
    CHECK(scene.w.registry().alive(root));
    CHECK(scene.w.registry().alive(child));
    CHECK(scene.w.system<model_system>().reference(child) == reference);
    CHECK(scene.spatial_owners() == spatial_before);
    CHECK(scene.physical_owners() == physical_before);
    CHECK(scene.w.destroyed().empty());
}

TEST_CASE(
    "world lifecycle sealing ends only when change tracking is cleared", "[world][dormancy]"
) {
    dormant_scene scene;
    const entity root = scene.node();
    scene.warm();
    scene.w.seal_lifecycle_changes();
    const auto sealed = scene.w.deactivate(root);
    REQUIRE_FALSE(sealed);
    CHECK(sealed.error() == world_dormancy_error::busy);
    CHECK(scene.w.registry().alive(root));
    scene.w.clear_changed();
    REQUIRE(scene.w.deactivate(root));
    scene.w.seal_lifecycle_changes();
    const auto sealed_resume = scene.w.reactivate(root);
    REQUIRE_FALSE(sealed_resume);
    CHECK(sealed_resume.error() == world_dormancy_error::busy);
    CHECK(scene.w.registry().dormant(root));
    scene.w.clear_changed();
    REQUIRE(scene.w.reactivate(root));
}

TEST_CASE(
    "installed extension systems reject lifecycle changes and running stages report busy",
    "[world][dormancy]"
) {
    world w;
    auto& probe       = w.add_system<lifecycle_probe>(tick_stage::react);
    const entity root = w.create().with<transform_component>().get_entity();
    const auto result = w.deactivate(root);
    REQUIRE_FALSE(result);
    CHECK(result.error() == world_dormancy_error::unsupported_system);
    probe.target = root;
    w.step();
    REQUIRE(probe.failure.has_value());
    CHECK(*probe.failure == world_dormancy_error::busy);
    CHECK(w.registry().alive(root));
}

TEST_CASE(
    "world teardown destroys a still dormant unit before its resources disappear",
    "[world][dormancy]"
) {
    struct lifetime_marker {
        explicit lifetime_marker(
            bool& alive
        )
            : alive{&alive} {
            alive = true;
        }
        ~lifetime_marker() {
            *alive = false;
        }
        bool* alive;
    };
    struct teardown_observations {
        std::array<int32, 2> destroyed{};
        int32 with_resource  = 0;
        int32 after_resource = 0;
    };
    struct parked_value {
        bool* alive;
        teardown_observations* observed;
        uint32 token;
        ~parked_value() {
            ++observed->destroyed[token];
            if (*alive) {
                ++observed->with_resource;
            } else {
                ++observed->after_resource;
            }
        }
    };
    struct parked_runtime {
        parked_runtime(
            bool& alive, teardown_observations& observed, uint32 token
        )
            : value{std::make_unique<parked_value>(&alive, &observed, token)} {}
        parked_runtime(const parked_runtime&)                    = delete;
        parked_runtime(parked_runtime&&) noexcept                = default;
        auto operator=(const parked_runtime&) -> parked_runtime& = delete;
        auto operator=(parked_runtime&&) -> parked_runtime&      = delete;
        std::unique_ptr<parked_value> value;
    };
    bool resource_alive = false;
    teardown_observations observed;
    {
        dormant_scene scene;
        scene.w.add_resource<lifetime_marker>(resource_alive);
        const entity root  = scene.node();
        const entity child = scene.child(root);
        scene.w.modify(root).with(parked_runtime{resource_alive, observed, 0});
        scene.w.modify(child).with(parked_runtime{resource_alive, observed, 1});
        const auto reference = scene.dynamic(child);
        scene.warm();
        REQUIRE(resource_alive);
        REQUIRE(scene.w.deactivate(root));
        REQUIRE(scene.w.registry().dormant(root));
        REQUIRE(scene.w.registry().dormant(child));
        CHECK(scene.w.system<model_system>().store().acquire_read(reference).has_value());
        CHECK(observed.destroyed == std::array<int32, 2>{0, 0});
    }
    CHECK_FALSE(resource_alive);
    CHECK(observed.destroyed == std::array<int32, 2>{1, 1});
    CHECK(observed.with_resource == 2);
    CHECK(observed.after_resource == 0);
}

TEST_CASE(
    "destroying any dormant member destroys the whole unit and releases dynamic ownership",
    "[world][dormancy]"
) {
    int32 released = 0;
    dormant_scene scene;
    const entity root  = scene.node();
    const entity child = scene.child(root);
    const entity tip   = scene.child(child);
    scene.w.modify(root).with<runtime_state>(runtime_state{released});
    const auto reference = scene.dynamic(child);
    auto retained        = scene.w.system<model_system>().capture(child);
    REQUIRE(retained);
    scene.warm();
    REQUIRE(scene.w.deactivate(root));
    entity destroyed = child;
    SECTION("destroy root") {
        destroyed = root;
    }
    SECTION("destroy descendant") {}
    scene.w.destroy(destroyed);
    for (const entity member : {root, child, tip}) {
        CHECK_FALSE(scene.w.registry().exists(member));
        CHECK(std::ranges::contains(scene.w.destroyed(), member));
    }
    CHECK(released == 1);
    CHECK_FALSE(scene.w.system<model_system>().store().acquire_read(reference));
    CHECK(retained->view().get_voxel(1, 1, 1) == voxel{9});
    CHECK(scene.spatial_owners().empty());
    CHECK(scene.physical_owners().empty());
    const auto replacements = scene.w.registry().batch_create(3);
    for (const entity replacement : replacements) {
        CHECK_FALSE(scene.w.has<model_component>(replacement));
        CHECK_FALSE(scene.w.has<runtime_state>(replacement));
    }
    const auto stale = scene.w.reactivate(root);
    REQUIRE_FALSE(stale);
    CHECK(stale.error() == world_dormancy_error::invalid_entity);
}
