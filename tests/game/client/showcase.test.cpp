#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game;
import vw.game.client;
import vw.gfx;

using namespace vw;

namespace {

struct shelf {
    task_executor jobs;
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.resource<vw::content::model_registry>(), world.catalog(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};
    game::item_catalog items;

    shelf() {
        auto loaded = game::item_catalog::load(std::string{VW_ASSET_DIR} + "/data/items.json");
        REQUIRE(loaded.has_value());
        items = std::move(*loaded);
        for (const game::item_template& kind : items.kinds()) {
            for (const game::showcase_part& part : kind.looks.showcase.parts) {
                assets.load_prefab(
                    part.prefab, vw::content::asset_ref{std::format("prefabs/{}.vox", part.prefab)}
                );
            }
        }
    }

    [[nodiscard]] auto shape_of(
        std::string_view id
    ) const -> client::showcase_shape {
        return client::shape_showcase(assets, items.kind(*items.find(id)).looks.showcase);
    }
};

auto corners_of(
    const client::showcase_piece& piece
) -> std::array<vec3f, 8> {
    const vec3i size = piece.model.read().size();
    std::array<vec3f, 8> made;
    for (uint32 corner = 0; corner < 8; ++corner) {
        made[corner] = piece.placement *
            vec3f{
                (corner & 1u) != 0u ? static_cast<float32>(size.x) : 0.0F,
                (corner & 2u) != 0u ? static_cast<float32>(size.y) : 0.0F,
                (corner & 4u) != 0u ? static_cast<float32>(size.z) : 0.0F,
            };
    }
    return made;
}

constexpr ui::rect cell{{100.0F, 40.0F}, {172.0F, 112.0F}};
constexpr float32 slack = 0.01F;

}  // namespace

TEST_CASE(
    "every shipped item has a shape to show", "[game][showcase]"
) {
    const shelf stand;
    for (const game::item_template& kind : stand.items.kinds()) {
        INFO(kind.id);
        const auto shape = stand.shape_of(kind.id);
        CHECK_FALSE(shape.is_empty());
        CHECK(shape.parts.size() == kind.looks.showcase.parts.size());
    }
}

TEST_CASE(
    "a shape stays inside its cell however it is turned", "[game][showcase]"
) {
    const shelf stand;
    for (const std::string_view id :
         {"sword_1", "bow_1", "boots_medium_1", "gloves_heavy_1", "helmet_heavy_templar_1"}) {
        const auto shape = stand.shape_of(id);
        for (const float32 yaw : {0.0F, 28.0F, 90.0F, 215.0F}) {
            for (const float32 pitch : {-60.0F, 0.0F, 22.0F}) {
                for (const float32 roll : {0.0F, -45.0F}) {
                    std::vector<client::showcase_piece> pieces;
                    client::place_showcase(
                        shape,
                        {.yaw_degrees = yaw, .pitch_degrees = pitch, .roll_degrees = roll},
                        cell,
                        pieces
                    );
                    REQUIRE(pieces.size() == shape.parts.size());
                    for (const client::showcase_piece& piece : pieces) {
                        for (const vec3f& at : corners_of(piece)) {
                            INFO(id << " yaw " << yaw << " pitch " << pitch << " roll " << roll);
                            CHECK(at.x >= cell.low.x - slack);
                            CHECK(at.x <= cell.high.x + slack);
                            CHECK(at.y >= cell.low.y - slack);
                            CHECK(at.y <= cell.high.y + slack);
                            CHECK(at.z >= -slack);
                            CHECK(at.z <= 1.0F + slack);
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE(
    "a shape fills its cell: some corner comes close to the edge of the circle", "[game][showcase]"
) {
    const shelf stand;
    const auto shape = stand.shape_of("sword_1");
    std::vector<client::showcase_piece> pieces;
    client::place_showcase(shape, {}, cell, pieces);
    const vec2f middle = (cell.low + cell.high) * 0.5F;
    float32 farthest   = 0.0F;
    for (const vec3f& at : corners_of(pieces[0])) {
        farthest = std::max(farthest, math::length(vec2f{at.x, at.y} - middle));
    }
    CHECK(farthest > cell.width() * 0.5F * 0.9F);
}

TEST_CASE(
    "what faces the viewer gets the smaller depth, and up stays up", "[game][showcase]"
) {
    const shelf stand;
    const auto shape = stand.shape_of("helmet_heavy_templar_1");
    std::vector<client::showcase_piece> pieces;
    client::place_showcase(shape, {}, cell, pieces);
    const vec3i size = pieces[0].model.read().size();
    const vec3f centre{
        static_cast<float32>(size.x) * 0.5F,
        static_cast<float32>(size.y) * 0.5F,
        static_cast<float32>(size.z) * 0.5F
    };
    const vec3f front =
        pieces[0].placement * vec3f{centre.x, centre.y, static_cast<float32>(size.z)};
    const vec3f back = pieces[0].placement * vec3f{centre.x, centre.y, 0.0F};
    const vec3f top = pieces[0].placement * vec3f{centre.x, static_cast<float32>(size.y), centre.z};
    const vec3f foot = pieces[0].placement * vec3f{centre.x, 0.0F, centre.z};
    CHECK(front.z < back.z);
    CHECK(top.y < foot.y);

    const vec3f origin = pieces[0].facing * vec3f{0.0F, 0.0F, 0.0F};
    const vec3f lifted = pieces[0].facing * vec3f{0.0F, 1.0F, 0.0F};
    const vec3f nearer = pieces[0].facing * vec3f{0.0F, 0.0F, 1.0F};
    CHECK(lifted.y > origin.y);
    CHECK(nearer.z > origin.z);
}

TEST_CASE(
    "a pair stands side by side and the mirrored half is flipped", "[game][showcase]"
) {
    const shelf stand;
    const auto shape = stand.shape_of("boots_medium_1");
    REQUIRE(shape.parts.size() == 2);
    CHECK(shape.parts[0].model == shape.parts[1].model);

    const vec3i size = shape.parts[0].model.read().size();
    const vec3f inner{0.0F, 0.0F, 0.0F};
    const vec3f outer{static_cast<float32>(size.x), 0.0F, 0.0F};
    const vec3f right_low  = shape.parts[0].local * inner;
    const vec3f right_high = shape.parts[0].local * outer;
    const vec3f left_low   = shape.parts[1].local * inner;
    const vec3f left_high  = shape.parts[1].local * outer;
    CHECK(right_high.x > right_low.x);
    CHECK(left_high.x < left_low.x);
    CHECK(std::min(right_low.x, right_high.x) >= std::max(left_low.x, left_high.x));
    CHECK(shape.centre.x == Catch::Approx(0.0F).margin(0.001F));
}

TEST_CASE(
    "a prefab that is not loaded leaves nothing to show", "[game][showcase]"
) {
    const shelf stand;
    game::item_showcase missing;
    missing.parts.push_back({.prefab = "p_nothing"});
    const auto shape = client::shape_showcase(stand.assets, missing);
    CHECK(shape.is_empty());

    std::vector<client::showcase_piece> pieces;
    client::place_showcase(shape, {}, cell, pieces);
    CHECK(pieces.empty());
}

TEST_CASE(
    "a cached doll skips a removed dynamic owner", "[game][showcase][model_runtime]"
) {
    ecs::world world;
    auto& models = world.system<ecs::model_system>();
    auto builder = models.store().create_builder({2, 3, 4});
    REQUIRE(builder.has_value());
    REQUIRE(builder->fill(color_ids::red[8]).has_value());
    auto owner = models.store().create_dynamic(std::move(*builder));
    REQUIRE(owner.has_value());
    const auto ent = world.create().with<ecs::transform_component>().get_entity();
    REQUIRE(models.adopt(ent, models.store(), std::move(*owner)).has_value());
    auto shape = client::read_doll(world, ent);
    REQUIRE_FALSE(shape.is_empty());
    std::vector<client::showcase_piece> pieces;
    client::place_showcase(shape, {}, cell, pieces);
    REQUIRE(pieces.size() == 1);
    world.destroy(ent);
    CHECK_FALSE(pieces.front().model.valid());
    pieces.clear();
    client::place_showcase(shape, {}, cell, pieces);
    CHECK(pieces.empty());
    client::enclose_showcase(shape);
    CHECK(shape.is_empty());
}
