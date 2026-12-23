#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game;

using namespace vw;

namespace {

constexpr float32 tick_seconds = 1.0F / 60.0F;
constexpr int32 cell_units     = 4;
constexpr int32 reach_columns  = 4;

struct range {
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.system<vw::ecs::model_system>().store(), world.catalog(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};
    vw::content::model arrow;
    std::vector<game::projectile_hit> seen;
    ecs::tick_event_cursor hit_cursor;
    ecs::world_grid* grid = nullptr;

    explicit range(
        float32 held_at = 4.0F
    ) {
        game::install_systems(world, assets);
        auto draft = vw::content::model_draft::create({1, 1, 8}).value();
        draft.fill(color_ids::brown[5]).value();
        draft.set_pivot({0.5F, 0.5F, held_at}).value();
        arrow = world.system<ecs::model_system>().publish_static(std::move(draft)).value();

        auto made = std::make_unique<ecs::world_grid>(world, cell_units);
        grid      = made.get();
        world.system<ecs::world_grid_system>().set_grid(std::move(made));
        for (int32 x = -reach_columns; x <= reach_columns; ++x) {
            for (int32 z = -reach_columns; z <= reach_columns; ++z) {
                grid->register_column({x, z}, {-1, 0});
            }
        }
    }

    [[nodiscard]] auto shots() -> game::projectile_system& {
        return world.system<game::projectile_system>();
    }

    auto wall(
        const vec3f& at, const vec3i& size
    ) -> void {
        const vec3f half{
            static_cast<float32>(size.x) * 0.5F,
            static_cast<float32>(size.y) * 0.5F,
            static_cast<float32>(size.z) * 0.5F,
        };
        const auto cell = [](float32 units) {
            return static_cast<int32>(std::floor(units / static_cast<float32>(cell_units)));
        };
        const vec3i low{cell(at.x - half.x), cell(at.y - half.y), cell(at.z - half.z)};
        const vec3i high{cell(at.x + half.x) - 1, cell(at.y + half.y) - 1, cell(at.z + half.z) - 1};
        const auto chunk = [](int32 at_cell) {
            return at_cell >= 0 ?
                at_cell / ecs::chunk::size :
                ((at_cell + 1) / ecs::chunk::size) - 1;
        };
        for (int32 cy = chunk(low.y); cy <= chunk(high.y); ++cy) {
            for (int32 cz = chunk(low.z); cz <= chunk(high.z); ++cz) {
                for (int32 cx = chunk(low.x); cx <= chunk(high.x); ++cx) {
                    if (!grid->has_chunk({cx, cy, cz})) {
                        auto empty =
                            world.system<ecs::model_system>()
                                .publish_static(
                                    vw::content::model_draft::create(vec3i{ecs::chunk::size})
                                        .value()
                                )
                                .value();
                        static_cast<void>(grid->place_chunk(
                            {cx, cy, cz}, std::make_shared<vw::content::chunk_volume>(empty)
                        ));
                    }
                }
            }
        }
        REQUIRE(grid->fill_voxels(low, high, color_ids::gray[9]) > 0);
    }

    [[nodiscard]] auto part(
        const vec3f& at,
        const vec3i& size,
        ecs::entity owner    = {},
        game::body_zone zone = game::body_zone::torso
    ) -> ecs::entity {
        const auto ent = block(at, size, ecs::spatial_layer::character);
        world.modify(ent).with(game::hurtbox_component{owner.is_valid() ? owner : ent, zone});
        return ent;
    }

    [[nodiscard]] auto block(
        const vec3f& at, const vec3i& size, ecs::layer_mask layer
    ) -> ecs::entity {
        auto model = vw::content::model_draft::create(size);
        REQUIRE(model->fill(color_ids::gray[9]));
        REQUIRE(model->set_pivot({
            static_cast<float32>(size.x) * 0.5F,
            static_cast<float32>(size.y) * 0.5F,
            static_cast<float32>(size.z) * 0.5F,
        }));

        const auto ent =
            world.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .with<ecs::model_component>()
                .get_entity();
        world.system<ecs::model_system>().replace_content(ent, std::move(*model)).value();
        world.edit<ecs::spatial_component>(ent).layer = layer;
        world.edit<ecs::transform_component>(ent).set_position(at);
        return ent;
    }

    auto tick() -> void {
        world.step();
        for (const auto& hit : world.tick_events<game::projectile_hit>(hit_cursor)) {
            seen.push_back(hit);
        }
    }

    auto run_for(
        float32 seconds
    ) -> void {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += tick_seconds) {
            tick();
        }
    }

    [[nodiscard]] auto loose(
        const vec3f& from, const vec3f& velocity, ecs::entity owner = {}, float32 keep = 1.0F
    ) -> ecs::entity {
        return shots().launch({
            .model          = arrow,
            .position       = from,
            .velocity       = velocity,
            .owner          = owner,
            .leaves         = 0U,
            .keep_in_ground = keep,
            .keep_in_body   = keep,
        });
    }

    [[nodiscard]] auto at(
        ecs::entity ent
    ) const -> vec3f {
        return world.get<ecs::transform_component>(ent).get_position();
    }

    [[nodiscard]] auto alive(
        ecs::entity ent
    ) -> bool {
        return world.registry().alive(ent);
    }
};

}  // namespace

TEST_CASE(
    "an arrow flies in an arc: steady ahead, faster and faster down", "[game][projectile]"
) {
    range r;
    r.shots().tuning().gravity_scale = 0.5F;
    const float32 pull               = r.world.system<ecs::physics_system>().get_gravity() * 0.5F;
    REQUIRE(pull < 0.0F);

    const auto shot = r.loose({0.0F, 100.0F, 0.0F}, {300.0F, 0.0F, 0.0F});
    r.run_for(0.5F);
    const vec3f half_way = r.at(shot);
    r.run_for(0.5F);
    const vec3f landed = r.at(shot);

    REQUIRE(half_way.x == Catch::Approx(150.0F).epsilon(0.03));
    REQUIRE(landed.x == Catch::Approx(300.0F).epsilon(0.03));
    REQUIRE(100.0F - half_way.y == Catch::Approx(-pull * 0.125F).epsilon(0.08));
    REQUIRE(100.0F - landed.y == Catch::Approx(-pull * 0.5F).epsilon(0.08));

    const auto& flying = r.world.get<game::projectile_component>(shot);
    REQUIRE_FALSE(flying.stuck);
    REQUIRE(flying.velocity.y == Catch::Approx(pull).epsilon(0.03));
    REQUIRE(r.shots().get_flying_count() == 1);
}

TEST_CASE(
    "an arrow sticks in the first voxel on its way and stays there", "[game][projectile]"
) {
    range r;
    r.shots().tuning().gravity_scale = 0.0F;
    r.wall({200.0F, 0.0F, 0.0F}, {8, 64, 64});
    r.tick();

    const auto shot = r.loose({0.0F, 0.0F, 0.0F}, {600.0F, 0.0F, 0.0F});
    r.run_for(1.0F);

    const auto& stuck = r.world.get<game::projectile_component>(shot);
    REQUIRE(stuck.stuck);
    REQUIRE_FALSE(stuck.stuck_in.is_valid());
    REQUIRE(r.at(shot).x > 185.0F);
    REQUIRE(r.at(shot).x < 197.0F);

    REQUIRE(r.seen.size() == 1);
    REQUIRE(r.seen.front().projectile == shot);
    REQUIRE_FALSE(r.seen.front().target.is_valid());
    REQUIRE(r.seen.front().velocity.x == Catch::Approx(600.0F));
    REQUIRE(r.shots().get_entity_hit_count() == 0);
    REQUIRE(stuck.kept);
    REQUIRE(r.shots().get_stuck_count() == 0);

    const vec3f rested = r.at(shot);
    r.run_for(0.5F);
    REQUIRE(r.at(shot) == rested);
}

TEST_CASE(
    "an arrow in a body is reported with its owner and travels with the body", "[game][projectile]"
) {
    range r;
    r.shots().tuning().gravity_scale = 0.0F;
    const auto archer = r.world.create().with<ecs::hierarchy_component>().get_entity();
    const auto body   = r.part({0.0F, 0.0F, 150.0F}, {16, 32, 16});
    r.tick();

    const auto shot = r.loose({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 500.0F}, archer);
    r.run_for(0.6F);

    const auto& stuck = r.world.get<game::projectile_component>(shot);
    REQUIRE(stuck.stuck);
    REQUIRE(stuck.stuck_in == body);
    REQUIRE(r.seen.size() == 1);
    REQUIRE(r.seen.front().target == body);
    REQUIRE(r.seen.front().owner == archer);
    REQUIRE(r.shots().get_entity_hit_count() == 1);

    const vec3f before = r.at(shot);
    r.world.edit<ecs::transform_component>(body).set_position({70.0F, 5.0F, 150.0F});
    r.tick();
    REQUIRE(r.at(shot).x == Catch::Approx(before.x + 70.0F));
    REQUIRE(r.at(shot).y == Catch::Approx(before.y + 5.0F));
    REQUIRE(r.at(shot).z == Catch::Approx(before.z));

    r.world.destroy(body);
    r.tick();
    r.tick();
    REQUIRE_FALSE(r.alive(shot));
}

TEST_CASE(
    "an arrow passes through whoever loosed it, held things included", "[game][projectile]"
) {
    range r;
    r.shots().tuning().gravity_scale = 0.0F;
    const auto archer                = r.part({0.0F, 0.0F, 0.0F}, {16, 32, 16});
    const auto held                  = r.part({0.0F, 0.0F, 20.0F}, {4, 24, 4});
    r.world.system<ecs::hierarchy_system>().set_parent(held, archer);
    r.wall({0.0F, 0.0F, 200.0F}, {64, 64, 8});
    r.tick();

    const auto shot = r.loose({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 400.0F}, archer);
    r.run_for(1.0F);

    REQUIRE(r.world.get<game::projectile_component>(shot).stuck);
    REQUIRE(r.seen.size() == 1);
    REQUIRE_FALSE(r.seen.front().target.is_valid());
    REQUIRE(r.seen.front().point.z == Catch::Approx(196.0F).margin(0.01F));
    REQUIRE(r.at(shot).z > 150.0F);
}

TEST_CASE(
    "an arrow does not fly forever", "[game][projectile]"
) {
    range r;
    r.shots().tuning().gravity_scale  = 0.0F;
    r.shots().tuning().flight_seconds = 0.3F;

    const auto lost = r.loose({0.0F, 0.0F, 0.0F}, {0.0F, 300.0F, 0.0F});
    r.run_for(0.25F);
    REQUIRE(r.alive(lost));
    r.run_for(0.1F);
    REQUIRE_FALSE(r.alive(lost));
}

TEST_CASE(
    "launching a projectile cannot borrow another dynamic owner",
    "[game][projectile][model_runtime]"
) {
    range r;
    auto& models = r.world.system<ecs::model_system>();
    auto builder = vw::content::model_draft::create({1, 1, 8});
    REQUIRE(builder.has_value());
    auto owner = models.store().create_dynamic(std::move(*builder));
    REQUIRE(owner.has_value());
    auto resource       = owner->handle();
    const auto launched = r.shots().get_launched_count();
    CHECK_FALSE(r.shots().launch({.model = resource}).is_valid());
    CHECK(r.shots().get_launched_count() == launched);
    CHECK(owner->handle().valid());
    owner->reset();
    CHECK_FALSE(r.shots().launch({.model = resource}).is_valid());
}

TEST_CASE(
    "an arrow that does not survive the hit breaks at once, in a wall or in a body",
    "[game][projectile]"
) {
    for (const auto [in_body, managed] : std::array{
             std::pair{false, false},
             std::pair{true, false},
             std::pair{false, true},
             std::pair{true, true},
         }) {
        range r;
        r.shots().tuning().gravity_scale = 0.0F;
        if (in_body) {
            static_cast<void>(r.part({0.0F, 0.0F, 100.0F}, {64, 64, 8}));
        } else {
            r.wall({0.0F, 0.0F, 100.0F}, {64, 64, 8});
        }
        r.tick();

        const auto shot         = r.loose({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 500.0F}, {}, 0.0F);
        const auto initial_view = r.arrow.read().value();
        vw::content::model borrowed;
        if (managed) {
            auto& models = r.world.system<ecs::model_system>();
            auto owner   = models.store().create_dynamic(r.arrow.snapshot().value());
            REQUIRE(owner.has_value());
            REQUIRE(models.adopt(shot, std::move(*owner)).has_value());
            borrowed = models.resource(shot);
        }
        std::size_t broken = 0;
        vec3f broke_at{0.0F, 0.0F, 0.0F};
        ecs::tick_event_cursor gone_cursor;
        static_cast<void>(r.world.tick_events<game::projectile_broken>(gone_cursor));
        for (float32 elapsed = 0.0F; elapsed < 0.5F; elapsed += tick_seconds) {
            r.tick();
            for (const auto& gone : r.world.tick_events<game::projectile_broken>(gone_cursor)) {
                ++broken;
                broke_at = gone.placement * vec3f{0.5F, 0.5F, 4.0F};
                CHECK(gone.model.read().pivot() == initial_view.pivot());
                CHECK(gone.model.read().size() == initial_view.size());
                CHECK(gone.model.read().voxel_at({0, 0, 0}).color == color_ids::brown[5]);
                CHECK(gone.velocity.z == Catch::Approx(500.0F));
            }
        }
        INFO("in a body " << in_body);
        CHECK(r.seen.size() == 1);
        CHECK(broken == 1);
        CHECK(broke_at.z > 85.0F);
        CHECK(broke_at.z < 97.0F);
        CHECK_FALSE(r.alive(shot));
        CHECK_FALSE(borrowed.valid());
        CHECK(r.shots().get_stuck_count() == 0);
    }
}

TEST_CASE(
    "an arrow kept in a body falls out of it after a while", "[game][projectile]"
) {
    range r;
    r.shots().tuning().gravity_scale = 0.0F;
    r.shots().tuning().stuck_seconds = 0.5F;
    static_cast<void>(r.part({0.0F, 0.0F, 100.0F}, {64, 64, 8}));
    r.tick();

    const auto shot = r.loose({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 500.0F});
    r.run_for(0.4F);
    REQUIRE(r.alive(shot));
    REQUIRE(r.world.get<game::projectile_component>(shot).kept);
    CHECK(r.shots().get_stuck_count() == 1);

    std::size_t fell_out = 0;
    ecs::tick_event_cursor left;
    static_cast<void>(r.world.tick_events<game::projectile_kept>(left));
    for (float32 elapsed = 0.0F; elapsed < 0.5F; elapsed += tick_seconds) {
        r.tick();
        for (const auto& kept : r.world.tick_events<game::projectile_kept>(left)) {
            CHECK(kept.projectile == shot);
            CHECK_FALSE(kept.pinned);
            ++fell_out;
        }
    }
    CHECK(fell_out == 1);
    CHECK_FALSE(r.alive(shot));
    CHECK(r.shots().get_stuck_count() == 0);
}

TEST_CASE(
    "an arrow kept in the ground has no time limit", "[game][projectile]"
) {
    range r;
    r.shots().tuning().gravity_scale = 0.0F;
    r.shots().tuning().stuck_seconds = 0.2F;
    r.wall({0.0F, 0.0F, 100.0F}, {64, 64, 8});
    r.tick();

    const auto shot = r.loose({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 500.0F});
    r.run_for(1.0F);
    CHECK(r.alive(shot));
}

TEST_CASE(
    "only so many arrows stay in bodies; the oldest fall out first", "[game][projectile]"
) {
    range r;
    r.shots().tuning().gravity_scale = 0.0F;
    r.shots().tuning().stuck_limit   = 3;
    static_cast<void>(r.part({0.0F, 0.0F, 100.0F}, {64, 64, 8}));
    r.tick();

    std::vector<ecs::entity> loosed;
    std::size_t fell_out = 0;
    ecs::tick_event_cursor left;
    for (int32 index = 0; index < 5; ++index) {
        loosed.push_back(
            r.loose({static_cast<float32>(index) * 6.0F - 12.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 500.0F})
        );
        for (float32 elapsed = 0.0F; elapsed < 0.3F; elapsed += tick_seconds) {
            r.tick();
            for (const auto& kept : r.world.tick_events<game::projectile_kept>(left)) {
                CHECK_FALSE(kept.pinned);
                ++fell_out;
            }
        }
    }

    REQUIRE(r.shots().get_stuck_count() == 3);
    REQUIRE(r.shots().get_launched_count() == 5);
    CHECK(fell_out == 2);
    REQUIRE_FALSE(r.alive(loosed[0]));
    REQUIRE_FALSE(r.alive(loosed[1]));
    REQUIRE(r.alive(loosed[2]));
    REQUIRE(r.alive(loosed[4]));
}

TEST_CASE(
    "a stuck arrow has its head inside what it hit, however it is held", "[game][projectile]"
) {
    for (const float32 held_at : {0.5F, 4.0F}) {
        range r{held_at};
        r.shots().tuning().gravity_scale = 0.0F;
        const float32 sink               = r.shots().tuning().sink_units;
        const float32 length             = 8.0F - held_at;
        REQUIRE(sink >= 3.0F);

        r.wall({0.0F, -100.0F, 0.0F}, {128, 16, 128});
        const auto body = r.part({0.0F, 0.0F, 150.0F}, {16, 32, 16});
        r.tick();

        const float32 slant = std::sqrt(0.5F);
        const auto slanted  = r.loose({-50.0F, 0.0F, 0.0F}, {300.0F, -300.0F, 0.0F});
        const auto straight = r.loose({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 500.0F});
        r.run_for(1.0F);

        REQUIRE(r.world.get<game::projectile_component>(slanted).stuck);
        const vec3f slanted_tip = r.at(slanted) + vec3f{slant, -slant, 0.0F} * length;
        REQUIRE(slanted_tip.y == Catch::Approx(-92.0F - sink * slant).margin(0.1));
        REQUIRE(slanted_tip.x == Catch::Approx(-50.0F + 92.0F + sink * slant).margin(0.1));

        REQUIRE(r.world.get<game::projectile_component>(straight).stuck_in == body);
        REQUIRE(r.at(straight).z + length == Catch::Approx(142.0F + sink).margin(0.1));
    }
}

TEST_CASE(
    "an item is hit only where its authored box says, whatever its model fills",
    "[game][projectile]"
) {
    range r;
    const auto bearer = r.world.create().with<ecs::hierarchy_component>().get_entity();
    const auto shield = r.block({0.0F, 0.0F, 150.0F}, {16, 16, 16}, ecs::spatial_layer::character);
    r.world.modify(shield).with(
        game::hurtbox_component{bearer, game::body_zone::shield, game::hurtbox_shape::authored}
    );
    r.tick();

    REQUIRE_FALSE(r.shots().first_hit({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 300.0F}, {}).has_value());

    r.world.modify(shield).with(
        ecs::collider_component{{
            ecs::collider_box{
                .name     = "plate",
                .position = {0.0F, 0.0F, -7.5F},
                .size     = {16.0F, 16.0F, 1.0F},
                .layers   = r.world.resource<game::game_layers>().hurtbox,
            },
            ecs::collider_box{
                .name     = "rim",
                .position = {0.0F, 0.0F, 6.0F},
                .size     = {16.0F, 16.0F, 2.0F},
                .layers   = r.world.resource<game::game_layers>().hitbox,
            },
        }}
    );
    r.tick();

    const auto behind = r.shots().first_hit({-100.0F, 0.0F, 156.0F}, {100.0F, 0.0F, 156.0F}, {});
    REQUIRE_FALSE(behind.has_value());

    const auto front = r.shots().first_hit({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 300.0F}, {});
    REQUIRE(front.has_value());
    REQUIRE(front->zone == game::body_zone::shield);
    REQUIRE(front->target == bearer);
    REQUIRE(front->part == shield);
    REQUIRE(front->point.z == Catch::Approx(142.0F).margin(0.01F));
}

TEST_CASE(
    "a body part is hit by the whole grid of its model", "[game][projectile]"
) {
    range r;
    const auto owner = r.world.create().with<ecs::hierarchy_component>().get_entity();
    const auto part  = r.block({0.0F, 0.0F, 150.0F}, {16, 16, 16}, ecs::spatial_layer::character);
    REQUIRE(r.world.system<ecs::model_system>()
                .edit(part, [](auto& edit) { return edit.fill(color_ids::air); })
                .has_value());
    r.world.modify(part).with(game::hurtbox_component{owner, game::body_zone::limb});
    r.tick();

    const auto struck = r.shots().first_hit({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 300.0F}, {});
    REQUIRE(struck.has_value());
    REQUIRE(struck->zone == game::body_zone::limb);
    REQUIRE(struck->point.z == Catch::Approx(142.0F).margin(0.01F));
}

TEST_CASE(
    "an arrow with a head box hits what its box touches; a bare arrow is a point",
    "[game][projectile]"
) {
    for (const bool boxed : {false, true}) {
        range r;
        r.shots().tuning().gravity_scale = 0.0F;
        const auto part  = r.block({4.0F, 0.0F, 150.0F}, {4, 16, 4}, ecs::spatial_layer::character);
        const auto owner = part;
        r.world.modify(part).with(game::hurtbox_component{owner, game::body_zone::torso});
        r.tick();

        std::vector<ecs::collider_box> boxes;
        if (boxed) {
            boxes.push_back({
                .name     = "head",
                .position = {0.0F, 0.0F, 3.0F},
                .size     = {6.0F, 6.0F, 2.0F},
                .layers   = r.world.resource<game::game_layers>().hitbox,
            });
        }
        static_cast<void>(r.shots().launch({
            .model    = r.arrow,
            .position = {0.0F, 0.0F, 0.0F},
            .velocity = {0.0F, 0.0F, 600.0F},
            .boxes    = boxes,
        }));
        r.run_for(0.6F);

        INFO("boxed " << boxed);
        REQUIRE(r.seen.size() == (boxed ? 1U : 0U));
        if (boxed) {
            REQUIRE(r.seen.front().target == owner);
            REQUIRE(r.seen.front().zone == game::body_zone::torso);
        }
    }
}

TEST_CASE(
    "an arrow stuck in a part of a body goes where the part goes, not where the body stands",
    "[game][projectile]"
) {
    range r;
    r.shots().tuning().gravity_scale = 0.0F;
    const auto body = r.block({0.0F, -100.0F, 150.0F}, {4, 4, 4}, ecs::spatial_layer::character);
    const auto limb = r.block({0.0F, 0.0F, 150.0F}, {8, 8, 8}, ecs::spatial_layer::character);
    r.world.modify(limb).with(game::hurtbox_component{body, game::body_zone::limb});
    r.tick();

    const auto shot = r.loose({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 500.0F});
    r.run_for(0.6F);
    const auto& stuck = r.world.get<game::projectile_component>(shot);
    REQUIRE(stuck.stuck);
    REQUIRE(stuck.stuck_in == body);
    REQUIRE(stuck.carried_by == limb);

    const vec3f before = r.at(shot);
    r.world.edit<ecs::transform_component>(limb).set_position({30.0F, -20.0F, 150.0F});
    r.world.edit<ecs::transform_component>(limb).set_rotation(
        math::euler_to_quat({0.0F, math::radians(90.0F), 0.0F})
    );
    r.tick();
    r.tick();

    const vec3f offset = before - vec3f{0.0F, 0.0F, 150.0F};
    REQUIRE(r.at(shot).x == Catch::Approx(30.0F - offset.z).margin(0.01F));
    REQUIRE(r.at(shot).y == Catch::Approx(-20.0F + offset.y).margin(0.01F));
    REQUIRE(r.at(shot).z == Catch::Approx(150.0F + offset.x).margin(0.01F));

    r.world.edit<ecs::transform_component>(body).set_position({500.0F, 0.0F, 0.0F});
    r.tick();
    REQUIRE(r.at(shot).y == Catch::Approx(-20.0F + offset.y).margin(0.01F));

    r.world.destroy(limb);
    r.tick();
    r.tick();
    REQUIRE_FALSE(r.alive(shot));
}

TEST_CASE(
    "an arrow stuck in a body turns with it as one piece, without spinning around its shaft",
    "[game][projectile]"
) {
    range r;
    r.shots().tuning().gravity_scale = 0.0F;
    const auto limb                  = r.part({0.0F, 0.0F, 150.0F}, {32, 32, 32});
    r.tick();

    const auto shot = r.loose({0.0F, 60.0F, 30.0F}, {0.0F, -200.0F, 400.0F});
    r.run_for(0.6F);
    REQUIRE(r.world.get<game::projectile_component>(shot).carried_by == limb);

    const std::array axes{
        vec3f{1.0F, 0.0F, 0.0F}, vec3f{0.0F, 1.0F, 0.0F}, vec3f{0.0F, 0.0F, 1.0F}
    };
    const quat at_hit = r.world.get<ecs::transform_component>(shot).get_rotation();

    for (const vec3f degrees : {
             vec3f{0.0F, 0.0F, 0.0F},
             vec3f{0.0F, 45.0F, 0.0F},
             vec3f{0.0F, 90.0F, 0.0F},
             vec3f{0.0F, 180.0F, 0.0F},
             vec3f{0.0F, 270.0F, 0.0F},
             vec3f{0.0F, 0.0F, 120.0F},
             vec3f{70.0F, -130.0F, 35.0F},
         }) {
        const quat turn = math::euler_to_quat(
            {math::radians(degrees.x), math::radians(degrees.y), math::radians(degrees.z)}
        );
        r.world.edit<ecs::transform_component>(limb).set_rotation(turn);
        r.tick();
        r.tick();

        const quat now = r.world.get<ecs::transform_component>(shot).get_rotation();
        INFO("body turned by " << degrees.x << ' ' << degrees.y << ' ' << degrees.z);
        for (const vec3f& axis : axes) {
            const vec3f expected = game::turned(turn, game::turned(at_hit, axis));
            CHECK(math::distance(game::turned(now, axis), expected) < 0.01F);
        }
    }
}
