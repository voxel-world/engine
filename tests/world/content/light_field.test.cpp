#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;

using namespace vw;
namespace cube = vw::spatial::cube;

TEST_CASE(
    "light field reads every surrounding face edge and corner", "[light_field]"
) {
    constexpr int32 side = vw::content::light_field::side;
    vw::content::light_field::boundary_light boundary;
    for (const cube::face face : cube::faces) {
        boundary.uniform[face] = static_cast<uint8>(std::to_underlying(face) + 1);
    }
    int32 edge = 0;
    for (const vec3i offset : cube::edge_offsets) {
        for (int32 along = 0; along < side; ++along) {
            boundary.set_edge_level(offset, along, static_cast<uint8>((edge + along) % 16));
        }
        ++edge;
    }
    int32 corner = 0;
    for (const vec3i offset : cube::corner_offsets) {
        boundary.set_corner_level(offset, static_cast<uint8>(corner++));
    }
    const vw::content::light_field field{15, std::move(boundary)};
    REQUIRE(field.level_around(0, 0, 0) == 15);
    REQUIRE(field.level_around(side - 1, side - 1, side - 1) == 15);
    for (const cube::face face : cube::faces) {
        const auto offset  = cube::normal_offset(face);
        const auto outside = [=](int32 component) {
            return component == 0 ? 5 : (component > 0 ? side : -1);
        };
        REQUIRE(
            field.level_around(outside(offset.x), outside(offset.y), outside(offset.z)) ==
            std::to_underlying(face) + 1
        );
    }
    edge = 0;
    for (const vec3i offset : cube::edge_offsets) {
        for (int32 along = 0; along < side; ++along) {
            const auto outside = [=](int32 component) {
                return component == 0 ? along : (component > 0 ? side : -1);
            };
            REQUIRE(
                field.level_around(outside(offset.x), outside(offset.y), outside(offset.z)) ==
                (edge + along) % 16
            );
        }
        ++edge;
    }
    corner = 0;
    for (const vec3i offset : cube::corner_offsets) {
        REQUIRE(
            field.level_around(
                offset.x > 0 ? side : -1, offset.y > 0 ? side : -1, offset.z > 0 ? side : -1
            ) == corner
        );
        ++corner;
    }
}

TEST_CASE(
    "light field preserves coordinates on packed boundary planes", "[light_field]"
) {
    constexpr int32 side = vw::content::light_field::side;
    vw::content::light_field::boundary_light boundary;
    for (const cube::face face : cube::faces) {
        auto& plane = boundary.packed[face];
        plane.resize(side * side / 2);
        for (int32 a = 0; a < side; ++a) {
            for (int32 b = 0; b < side; ++b) {
                const int32 at = a * side + b;
                const auto level =
                    static_cast<uint8>((a * 3 + b * 5 + std::to_underlying(face)) % 16);
                vw::content::light_field::boundary_light::pack(plane[at / 2], at, level);
            }
        }
    }
    const vw::content::light_field field{0, std::move(boundary)};
    for (const cube::face face : cube::faces) {
        for (const int32 a : {0, 3, side - 1}) {
            for (const int32 b : {0, 7, side - 1}) {
                const auto pos = cube::lift_off_face_plane(
                    face, vec2i{a, b}, cube::is_positive(face) ? side : -1
                );
                REQUIRE(
                    field.level_around(pos.x, pos.y, pos.z) ==
                    (a * 3 + b * 5 + std::to_underlying(face)) % 16
                );
            }
        }
    }
}
