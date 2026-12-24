#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;

using namespace vw;
using namespace vw::ecs;
using namespace vw::game;

namespace {

constexpr int32 side = vw::content::voxel_occupancy::side;
constexpr uint8 full = light_column::max_level;
constexpr uint8 sky  = light_column::sky_falloff;

class world_fixture {
public:
    static constexpr int32 wide = side * 3;

    explicit world_fixture(
        int32 chunks
    )
        : chunks_{chunks}, occupancy_(static_cast<std::size_t>(9 * chunks)) {
        heights_.fill(chunks);
    }

    auto set_solid(
        int32 x, int32 y, int32 z
    ) -> void {
        auto& occ = occupancy_[slot(x / side, z / side, y / side)];
        occ.set_row(y % side, z % side, occ.row(y % side, z % side) | (uint64{1} << (x % side)));
    }

    auto fill_solid(
        int32 x0, int32 y0, int32 z0, int32 x1, int32 y1, int32 z1
    ) -> void {
        for (int32 y = y0; y <= y1; ++y) {
            for (int32 z = z0; z <= z1; ++z) {
                for (int32 x = x0; x <= x1; ++x) {
                    set_solid(x, y, z);
                }
            }
        }
    }

    auto floor_at(
        int32 y
    ) -> void {
        fill_solid(0, 0, 0, wide - 1, y, wide - 1);
    }

    [[nodiscard]] auto height() const -> int32 {
        return chunks_ * side;
    }

    [[nodiscard]] auto solid_at(
        int32 x, int32 y, int32 z
    ) const -> bool {
        if (x < 0 || x >= wide || z < 0 || z >= wide || y < 0 || y >= height()) {
            return true;
        }
        return occupancy_[slot(x / side, z / side, y / side)].test(x % side, y % side, z % side);
    }

    [[nodiscard]] auto light() const -> light_column {
        std::vector<std::vector<const vw::content::voxel_occupancy*>> held(9);
        light_column::neighbourhood around{};
        for (int32 i = 0; i < 9; ++i) {
            for (int32 y = 0; y < heights_[static_cast<std::size_t>(i)]; ++y) {
                held[static_cast<std::size_t>(i)].push_back(&occupancy_[slot(i % 3, i / 3, y)]);
            }
            around[static_cast<std::size_t>(i)] = held[static_cast<std::size_t>(i)];
        }

        return light_column{around, {}};
    }

    [[nodiscard]] auto reference() const -> std::vector<uint8> {
        const int32 h = height();
        std::vector<uint8> level(
            static_cast<std::size_t>(wide) * wide * static_cast<std::size_t>(h), 0
        );
        std::array<std::vector<std::size_t>, 256> buckets;

        for (int32 x = 0; x < wide; ++x) {
            for (int32 z = 0; z < wide; ++z) {
                for (int32 y = h - 1; y >= 0 && !solid_at(x, y, z); --y) {
                    level[flat(x, y, z)] = full;
                    buckets[full].push_back(flat(x, y, z));
                }
            }
        }

        static constexpr std::array<std::array<int32, 3>, 6> steps{{
            {1, 0, 0},
            {-1, 0, 0},
            {0, 1, 0},
            {0, -1, 0},
            {0, 0, 1},
            {0, 0, -1},
        }};

        for (int32 value = full; value > 0; --value) {
            auto& bucket = buckets[static_cast<std::size_t>(value)];
            for (std::size_t i = 0; i < bucket.size(); ++i) {
                const std::size_t from = bucket[i];
                if (level[from] != value) {
                    continue;
                }
                const auto x = static_cast<int32>(from % wide);
                const auto z = static_cast<int32>((from / wide) % wide);
                const auto y = static_cast<int32>(from / (static_cast<std::size_t>(wide) * wide));

                for (const auto& step : steps) {
                    const int32 nx = x + step[0];
                    const int32 ny = y + step[1];
                    const int32 nz = z + step[2];
                    if (solid_at(nx, ny, nz)) {
                        continue;
                    }
                    const uint8 child =
                        light_column::carried(static_cast<uint8>(value), step[1] < 0);
                    const auto to = flat(nx, ny, nz);
                    if (child == 0 || level[to] >= child) {
                        continue;
                    }
                    level[to] = child;
                    buckets[child].push_back(to);
                }
            }
        }
        return level;
    }

    [[nodiscard]] static auto flat(
        int32 x, int32 y, int32 z
    ) -> std::size_t {
        return (((static_cast<std::size_t>(y) * wide) + static_cast<std::size_t>(z)) * wide) +
            static_cast<std::size_t>(x);
    }

private:
    [[nodiscard]] auto slot(
        int32 cx, int32 cz, int32 y
    ) const -> std::size_t {
        return static_cast<std::size_t>(((((cz * 3) + cx) * chunks_) + y));
    }

    int32 chunks_;
    std::array<int32, 9> heights_{};
    std::vector<vw::content::voxel_occupancy> occupancy_;
};

auto middle_mismatches(
    const light_column& light, const world_fixture& fixture
) -> int32 {
    const auto reference = fixture.reference();
    int32 mismatches     = 0;
    for (int32 y = 0; y < fixture.height(); ++y) {
        for (int32 z = 0; z < side; ++z) {
            for (int32 x = 0; x < side; ++x) {
                const uint8 want = reference[world_fixture::flat(x + side, y, z + side)];
                const uint8 got  = light.level_at(x, y, z);
                if (got == want) {
                    continue;
                }
                if (mismatches == 0) {
                    UNSCOPED_INFO(
                        "first mismatch at "
                        << x << "," << y << "," << z << ": got " << int32{got} << ", want "
                        << int32{want}
                    );
                }
                ++mismatches;
            }
        }
    }
    return mismatches;
}

}  // namespace

TEST_CASE(
    "open sky is fully lit and rock is dark", "[light_column]"
) {
    world_fixture fixture{2};
    fixture.floor_at(40);
    const auto light = fixture.light();

    REQUIRE(light.height() == 128);
    CHECK(light.level_at(32, 41, 32) == full);
    CHECK(light.level_at(32, 127, 32) == full);
    CHECK(light.level_at(32, 40, 32) == 0);
}

TEST_CASE(
    "under an overhang sky light falls by its falloff a step", "[light_column]"
) {
    world_fixture fixture{2};
    fixture.floor_at(40);
    fixture.fill_solid(0, 60, 0, side + 31, 60, world_fixture::wide - 1);

    const auto light = fixture.light();
    CHECK(light.level_at(40, 59, 32) == full);
    CHECK(light.level_at(31, 59, 32) == full - sky);
    CHECK(light.level_at(30, 59, 32) == full - (2 * sky));
    CHECK(middle_mismatches(light, fixture) == 0);
}

TEST_CASE(
    "sky light comes in from the neighbours through a hole in a lid", "[light_column]"
) {
    world_fixture holed{2};
    holed.floor_at(40);
    holed.fill_solid(0, 50, 0, world_fixture::wide - 1, 50, 55);
    holed.fill_solid(0, 50, 60, world_fixture::wide - 1, 50, world_fixture::wide - 1);
    holed.fill_solid(0, 50, 56, 55, 50, 59);
    holed.fill_solid(60, 50, 56, world_fixture::wide - 1, 50, 59);

    const auto light = holed.light();
    CHECK(middle_mismatches(light, holed) == 0);
    CHECK(light.level_at(0, 45, 0) > 0);
}

TEST_CASE(
    "a baked field agrees with the flood", "[light_column]"
) {
    world_fixture room{2};
    room.floor_at(40);
    room.fill_solid(0, 60, 0, world_fixture::wide - 1, 60, side + 40);

    const auto light = room.light();
    for (int32 chunk = 0; chunk < 2; ++chunk) {
        const auto field = light.bake(chunk * side);
        int32 mismatches = 0;
        for (int32 y = 0; y < side; ++y) {
            for (int32 z = 0; z < side; ++z) {
                for (int32 x = 0; x < side; ++x) {
                    if (field.level_at(x, y, z) != light.level_at(x, (chunk * side) + y, z)) {
                        ++mismatches;
                    }
                }
            }
        }
        CHECK(mismatches == 0);
    }
}

TEST_CASE(
    "light cost on real terrain", "[.light_measure]"
) {
    static constexpr int32 grid           = 5;
    static constexpr int32 pages_per_side = side / 8;
    static constexpr int32 skirt_pages    = pages_per_side;

    perlin_terrain_generator gen{perlin_terrain_generator::params{}};

    vw::content::model_store store;
    std::unordered_map<vec2i, std::map<int32, chunk_data>> columns;
    int32 bottom = std::numeric_limits<int32>::max();

    for (int32 cx = 0; cx < grid; ++cx) {
        for (int32 cz = 0; cz < grid; ++cz) {
            terrain_context ctx{
                .cx = cx,
                .cz = cz,
            };
            gen.generate(ctx);
            terrain_column_draft drafted{
                .coord = {cx, cz}, .chunks = std::move(ctx.chunks), .solid = std::move(ctx.solid)
            };
            while (!drafted.solid.empty()) {
                static_cast<void>(
                    drafted.chunk_at(drafted.solid.front().y, default_world_units_per_voxel)
                );
            }

            auto& column = columns[vec2i{cx, cz}];
            for (auto& draft : drafted.chunks) {
                auto data    = std::move(draft).publish(store).value();
                const auto y = data.coord.y;
                bottom       = std::min(bottom, y);
                column.emplace(y, std::move(data));
            }
        }
    }

    std::unordered_map<vec2i, std::vector<std::optional<vw::content::model_view>>> stacks;
    int32 chunk_count = 0;

    for (auto& [coord, column] : columns) {
        auto& stack = stacks[coord];
        for (const auto& [cy, data] : column) {
            const auto slot = static_cast<std::size_t>(cy - bottom);
            if (stack.size() <= slot) {
                stack.resize(slot + 1);
            }
            stack[slot] = data.volume->read_voxels();
            ++chunk_count;
        }
    }

    uint64 rows_ns  = 0;
    uint64 flood_ns = 0;
    uint64 bake_ns  = 0;
    int32 lit       = 0;

    uint64 held_ns   = 0;
    uint64 unheld_ns = 0;

    std::size_t field_bytes = 0;
    int32 field_chunks      = 0;
    int32 uniform_chunks    = 0;
    int32 mixed_pages       = 0;

    std::vector<std::vector<vw::content::voxel_occupancy>> held(9);
    std::vector<std::vector<const vw::content::voxel_occupancy*>> pointers(9);
    ecs::light_column_scratch scratch;

    for (int32 cx = 1; cx < grid - 1; ++cx) {
        for (int32 cz = 1; cz < grid - 1; ++cz) {
            ecs::light_column::neighbourhood around{};

            const auto rows_started = std::chrono::steady_clock::now();

            for (int32 dz = -1; dz <= 1; ++dz) {
                for (int32 dx = -1; dx <= 1; ++dx) {
                    const auto slot  = static_cast<std::size_t>(((dz + 1) * 3) + (dx + 1));
                    const auto& from = stacks.at(vec2i{cx + dx, cz + dz});

                    const int32 px0 = dx < 0 ? pages_per_side - skirt_pages : 0;
                    const int32 px1 = dx > 0 ? skirt_pages : pages_per_side;
                    const int32 pz0 = dz < 0 ? pages_per_side - skirt_pages : 0;
                    const int32 pz1 = dz > 0 ? skirt_pages : pages_per_side;

                    held[slot].resize(from.size());
                    pointers[slot].clear();
                    for (std::size_t i = 0; i < from.size(); ++i) {
                        if (from[i]) {
                            static_cast<void>(vw::content::build_x_rows(
                                *from[i], held[slot][i], px0, px1, pz0, pz1
                            ));
                        } else {
                            held[slot][i] = {};
                        }
                        pointers[slot].push_back(&held[slot][i]);
                    }
                    around[slot] = pointers[slot];
                }
            }

            const auto rowed = std::chrono::steady_clock::now();

            const bool scratch_first = ((cx + cz) % 2) == 0;
            uint64 fresh_ns          = 0;

            const auto time_fresh = [&] -> void {
                const auto from = std::chrono::steady_clock::now();
                const ecs::light_column fresh{around, {}};
                fresh_ns += static_cast<uint64>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now() - from
                    )
                        .count()
                );
            };

            if (!scratch_first) {
                time_fresh();
            }

            const auto held_from = std::chrono::steady_clock::now();
            ecs::light_column light{around, std::move(scratch)};
            const auto flooded = std::chrono::steady_clock::now();

            if (scratch_first) {
                time_fresh();
            }

            held_ns += static_cast<uint64>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(flooded - held_from).count()
            );
            unheld_ns += fresh_ns;

            for (int32 y_base = 0; y_base < light.height(); y_base +=
                 vw::content::light_field::side) {
                const vw::content::light_field field = light.bake(y_base);

                field_bytes += field.bytes();
                mixed_pages += field.mixed_pages();
                uniform_chunks += field.is_uniform() ? 1 : 0;
                ++field_chunks;
            }

            const auto baked = std::chrono::steady_clock::now();

            scratch = std::move(light).release();

            const auto span = [](auto from, auto to) -> uint64 {
                return static_cast<uint64>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(to - from).count()
                );
            };

            rows_ns += span(rows_started, rowed);
            flood_ns += span(held_from, flooded);
            bake_ns += span(flooded, baked);
            ++lit;
        }
    }

    WARN(
        "generated "
        << columns.size() << " columns / " << chunk_count << " chunks, lit " << lit
        << " of them with a skirt\n  rows " << (rows_ns / 1000 / static_cast<uint64>(lit))
        << " us, flood " << (flood_ns / 1000 / static_cast<uint64>(lit)) << " us, bake "
        << (bake_ns / 1000 / static_cast<uint64>(lit)) << " us -- job "
        << ((rows_ns + flood_ns + bake_ns) / 1000 / static_cast<uint64>(lit))
        << " us a column\n  fields " << field_chunks << " chunks, " << uniform_chunks
        << " uniform (" << (100.0 * uniform_chunks / field_chunks) << "%), " << mixed_pages
        << " mixed pages (" << (100.0 * mixed_pages / (field_chunks * 512)) << "%)\n  resident "
        << (field_bytes / 1024) << " KB, " << (field_bytes / static_cast<std::size_t>(field_chunks))
        << " bytes a chunk\n  flood in kept buffers " << (held_ns / 1000 / static_cast<uint64>(lit))
        << " us, in fresh ones " << (unheld_ns / 1000 / static_cast<uint64>(lit)) << " us -- "
        << (100.0 - (100.0 * static_cast<float64>(held_ns) / static_cast<float64>(unheld_ns)))
        << "% saved"
    );

    REQUIRE(field_chunks > 0);
}
