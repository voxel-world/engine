#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;
using Catch::Approx;
using gfx::occupancy_clipmap_layout;

namespace {

class cell_world {
public:
    auto fill(
        vec3i position
    ) -> void {
        solid_.insert(key_of(position));
    }

    auto know_only(
        int32 level
    ) -> void {
        only_level_ = level;
    }

    auto forget(
        vec3i chunk
    ) -> void {
        unknown_.insert(key_of(chunk));
    }

    [[nodiscard]] auto brick_at(
        vec3i position, int32 level
    ) const -> std::optional<uint8> {
        if (unknown_.contains(key_of(gfx::occupancy_chunk_of(position)))) {
            return std::nullopt;
        }
        if (only_level_ >= 0 && level != only_level_) {
            return std::nullopt;
        }

        const vec3i cell{position.x >> level, position.y >> level, position.z >> level};
        const vec3i brick{cell.x >> 1, cell.y >> 1, cell.z >> 1};

        uint8 bits = 0;
        for (int32 corner = 0; corner < 8; ++corner) {
            const vec3i member{
                (brick.x * 2) + (corner & 1),
                (brick.y * 2) + ((corner >> 1) & 1),
                (brick.z * 2) + ((corner >> 2) & 1)
            };
            if (cell_holds_(member, level)) {
                bits |= static_cast<uint8>(1U << gfx::occupancy_brick_bit(member));
            }
        }
        return bits;
    }

private:
    [[nodiscard]] static auto key_of(
        vec3i at
    ) -> uint64 {
        const auto part = [](int32 v) { return static_cast<uint64>(v + 100000) & 0x1FFFFF; };
        return part(at.x) | (part(at.y) << 21) | (part(at.z) << 42);
    }

    [[nodiscard]] auto cell_holds_(
        vec3i cell, int32 level
    ) const -> bool {
        const int32 span = 1 << level;
        for (int32 z = 0; z < span; ++z) {
            for (int32 y = 0; y < span; ++y) {
                for (int32 x = 0; x < span; ++x) {
                    const vec3i position{
                        (cell.x * span) + x, (cell.y * span) + y, (cell.z * span) + z
                    };
                    if (solid_.contains(key_of(position))) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    std::unordered_set<uint64> solid_;
    std::unordered_set<uint64> unknown_;
    int32 only_level_ = -1;
};

auto march(
    const cell_world& cells, vec3f origin, vec3f direction, float32 reach = 512.0F
) {
    return gfx::march_occupancy(
        vec3i{0, 0, 0}, origin, direction, reach, 0, [&](vec3i position, int32 level) {
            return cells.brick_at(position, level);
        }
    );
}

}  // namespace

TEST_CASE(
    "the slots of a window tile the texture without overlap", "[occupancy]"
) {
    for (const auto span : {gfx::occupancy_span::near, gfx::occupancy_span::far}) {
        for (int32 level = 0; level < occupancy_clipmap_layout::level_count; ++level) {
            const vec3i side   = occupancy_clipmap_layout::window_chunks(level, span);
            const vec3i origin = gfx::occupancy_window_origin({-1000, 37, 4000}, level, span);

            std::vector<bool> taken(
                static_cast<std::size_t>(occupancy_clipmap_layout::slot_count(level, span)), false
            );
            for (int32 z = 0; z < side.z; ++z) {
                for (int32 y = 0; y < side.y; ++y) {
                    for (int32 x = 0; x < side.x; ++x) {
                        const vec3i chunk{origin.x + x, origin.y + y, origin.z + z};
                        REQUIRE(gfx::occupancy_window_holds(chunk, origin, level, span));

                        const auto index = static_cast<std::size_t>(gfx::occupancy_slot_index(
                            gfx::occupancy_slot_of(chunk, level, span), level, span
                        ));
                        REQUIRE_FALSE(taken[index]);
                        taken[index] = true;
                    }
                }
            }
        }
    }
}

TEST_CASE(
    "the wide window holds every surface a far shadow is traced from", "[occupancy]"
) {
    constexpr int32 chunk = occupancy_clipmap_layout::chunk_voxels;
    constexpr auto far    = gfx::occupancy_span::far;
    const auto reach      = static_cast<int32>(gfx::voxel_ray_farthest);

    CHECK(gfx::occupancy_span_for(gfx::voxel_ray_reach.x) == gfx::occupancy_span::near);
    CHECK(gfx::occupancy_span_for(gfx::voxel_ray_reach.x + 1.0F) == far);

    for (const int32 at : {-130, -64, -33, -32, -1, 0, 31, 32, 63, 64, 500}) {
        for (const int32 level : {1, 2}) {
            const vec3i origin = gfx::occupancy_window_origin({at, at, at}, level, far);
            const vec3i window = occupancy_clipmap_layout::window_chunks(level, far);
            CHECK(at - (origin.x * chunk) >= reach);
            CHECK(((origin.x + window.x) * chunk) - at > reach);
            CHECK(at - (origin.z * chunk) >= reach);
            CHECK(((origin.z + window.z) * chunk) - at > reach);
        }
    }
}

TEST_CASE(
    "the window keeps the centre half a chunk short of its half on every axis", "[occupancy]"
) {
    constexpr int32 chunk = occupancy_clipmap_layout::chunk_voxels;

    for (const int32 at : {-130, -64, -33, -32, -1, 0, 31, 32, 63, 64, 500}) {
        const vec3i origin = gfx::occupancy_window_origin({at, at, at}, 0);
        const vec3i window = occupancy_clipmap_layout::window_chunks(0);

        CHECK(at - (origin.x * chunk) >= 480);
        CHECK(((origin.x + window.x) * chunk) - at > 480);
        CHECK(at - (origin.y * chunk) >= 480);
        CHECK(((origin.y + window.y) * chunk) - at > 480);
        CHECK(at - (origin.z * chunk) >= 480);
        CHECK(((origin.z + window.z) * chunk) - at > 480);
    }
}

TEST_CASE(
    "a ray stops at the first solid voxel on its way", "[occupancy]"
) {
    cell_world cells;
    cells.fill({20, 5, 5});
    cells.fill({30, 5, 5});

    const auto hit = march(cells, {2.5F, 5.5F, 5.5F}, {1.0F, 0.0F, 0.0F});

    REQUIRE(hit);
    CHECK(hit->position == vec3i{20, 5, 5});
    CHECK(hit->entry_axis == 0);
    CHECK(hit->distance == Approx(17.5F).margin(0.01));
}

TEST_CASE(
    "a diagonal ray is stopped by four voxels around one edge", "[occupancy]"
) {
    cell_world cells;
    cells.fill({10, 0, 11});
    cells.fill({11, 0, 10});
    cells.fill({11, 0, 11});
    cells.fill({10, 0, 10});

    const float32 inv = 1.0F / std::sqrt(2.0F);
    const auto hit    = march(cells, {0.5F, 0.5F, 0.5F}, {inv, 0.0F, inv});

    REQUIRE(hit);
    CHECK(hit->position == vec3i{10, 0, 10});
}

TEST_CASE(
    "skipping an empty brick never skips a solid neighbour", "[occupancy]"
) {
    std::mt19937 rng{7};
    std::uniform_int_distribution<int32> place{-40, 40};
    std::uniform_real_distribution<float32> turn{-1.0F, 1.0F};

    cell_world cells;
    std::vector<vec3i> solids;
    for (int32 i = 0; i < 400; ++i) {
        const vec3i position{place(rng), place(rng), place(rng)};
        if (std::abs(position.x) < 3 && std::abs(position.y) < 3 && std::abs(position.z) < 3) {
            continue;
        }
        cells.fill(position);
        solids.push_back(position);
    }

    const vec3f origin{0.37F, 0.61F, 0.43F};

    for (int32 i = 0; i < 300; ++i) {
        vec3f direction{turn(rng), turn(rng), turn(rng)};
        const float32 length = std::sqrt(
            (direction.x * direction.x) + (direction.y * direction.y) + (direction.z * direction.z)
        );
        if (length < 0.1F) {
            continue;
        }
        direction = {direction.x / length, direction.y / length, direction.z / length};

        float32 nearest = 1.0e30F;
        for (const vec3i position : solids) {
            float32 enters = 0.0F;
            float32 leaves = 1.0e30F;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const float32 low  = static_cast<float32>(position[axis]) - origin[axis];
                const float32 high = low + 1.0F;
                if (direction[axis] == 0.0F) {
                    if (low > 0.0F || high < 0.0F) {
                        enters = 1.0e30F;
                    }
                    continue;
                }
                const float32 a = low / direction[axis];
                const float32 b = high / direction[axis];
                enters          = std::max(enters, std::min(a, b));
                leaves          = std::min(leaves, std::max(a, b));
            }
            if (enters <= leaves && enters < nearest) {
                nearest = enters;
            }
        }

        const auto hit = march(cells, origin, direction, 60.0F);

        if (nearest < 59.0F) {
            REQUIRE(hit);
            CHECK(hit->distance == Approx(nearest).margin(0.02));
        } else if (nearest > 61.0F) {
            CHECK_FALSE(hit);
        }
    }
}

TEST_CASE(
    "open air is crossed in strides of the coarsest empty brick", "[occupancy]"
) {
    cell_world cells;
    cells.fill({400, 5, 5});

    const auto hit = march(cells, {2.5F, 5.5F, 5.5F}, {1.0F, 0.0F, 0.0F}, 600.0F);

    REQUIRE(hit);
    CHECK(hit->position == vec3i{400, 5, 5});
    CHECK(hit->level == 0);
    CHECK(hit->steps < 60);
}

TEST_CASE(
    "a coarse level answers with its own cell size", "[occupancy]"
) {
    cell_world cells;
    cells.know_only(2);
    cells.fill({41, 1, 1});

    const auto hit = march(cells, {2.5F, 1.5F, 1.5F}, {1.0F, 0.0F, 0.0F});

    REQUIRE(hit);
    CHECK(hit->level == 2);
    CHECK(hit->distance == Approx(37.5F).margin(0.01));
}

TEST_CASE(
    "a ray told to start at a coarse level never reads a finer one", "[occupancy]"
) {
    cell_world cells;
    cells.fill({41, 1, 1});

    int32 finest_read = 99;
    const auto hit    = gfx::march_occupancy(
        vec3i{0, 0, 0},
        vec3f{2.5F, 1.5F, 1.5F},
        vec3f{1.0F, 0.0F, 0.0F},
        512.0F,
        2,
        [&](vec3i position, int32 level) {
            finest_read = std::min(finest_read, level);
            return cells.brick_at(position, level);
        }
    );

    REQUIRE(hit);
    CHECK(finest_read == 2);
    CHECK(hit->level == 2);
    CHECK(hit->distance == Approx(37.5F).margin(0.01));
}

TEST_CASE(
    "a chunk nobody knows is crossed as empty", "[occupancy]"
) {
    cell_world cells;
    cells.fill({70, 5, 5});
    cells.fill({140, 5, 5});
    cells.forget({1, 0, 0});

    const auto hit = march(cells, {2.5F, 5.5F, 5.5F}, {1.0F, 0.0F, 0.0F});

    REQUIRE(hit);
    CHECK(hit->position == vec3i{140, 5, 5});
}
