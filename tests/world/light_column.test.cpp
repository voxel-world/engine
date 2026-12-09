#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;
using vw::content::light_channel;

namespace {

constexpr int32 side  = vw::content::voxel_occupancy::side;
constexpr uint8 full  = light_column::max_level;
constexpr uint8 sky   = light_column::sky_falloff;
constexpr uint8 torch = light_column::max_level;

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

    auto emit(
        int32 x, int32 y, int32 z, uint8 level
    ) -> void {
        set_solid(x, y, z);
        emitters_.push_back({.at = {x, y, z}, .level = level});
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

        std::vector<light_seed> seeds;
        for (const auto& seed : emitters_) {
            seeds.push_back({.at = seed.at - vec3i{side, 0, side}, .level = seed.level});
        }
        return light_column{around, seeds, {}};
    }

    [[nodiscard]] auto reference(
        light_channel channel
    ) const -> std::vector<uint8> {
        const int32 h = height();
        std::vector<uint8> level(
            static_cast<std::size_t>(wide) * wide * static_cast<std::size_t>(h), 0
        );
        std::array<std::vector<std::size_t>, 256> buckets;

        if (channel == light_channel::sky) {
            for (int32 x = 0; x < wide; ++x) {
                for (int32 z = 0; z < wide; ++z) {
                    for (int32 y = h - 1; y >= 0 && !solid_at(x, y, z); --y) {
                        level[flat(x, y, z)] = full;
                        buckets[full].push_back(flat(x, y, z));
                    }
                }
            }
        } else {
            for (const auto& seed : emitters_) {
                const auto at = flat(seed.at.x, seed.at.y, seed.at.z);
                level[at]     = std::max(level[at], seed.level);
                buckets[seed.level].push_back(at);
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
                        light_column::carried(channel, static_cast<uint8>(value), step[1] < 0);
                    const auto to = flat(nx, ny, nz);
                    if (child == 0 || level[to] >= child) {
                        continue;
                    }
                    level[to] = child;
                    buckets[child].push_back(to);
                }

                if (channel != light_channel::block || solid_at(x, y, z)) {
                    continue;
                }
                for (const auto& step : steps) {
                    const int32 mx = x + step[0];
                    const int32 my = y + step[1];
                    const int32 mz = z + step[2];
                    const int32 fx = mx + step[0];
                    const int32 fy = my + step[1];
                    const int32 fz = mz + step[2];
                    if (solid_at(mx, my, mz) || solid_at(fx, fy, fz)) {
                        continue;
                    }
                    const auto middle = flat(mx, my, mz);
                    if (level[middle] >= value || level[flat(fx, fy, fz)] < value) {
                        continue;
                    }
                    level[middle] = static_cast<uint8>(value);
                    buckets[static_cast<std::size_t>(value)].push_back(middle);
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
    std::vector<light_seed> emitters_;
};

auto middle_mismatches(
    const light_column& light, const world_fixture& fixture, light_channel channel
) -> int32 {
    const auto reference = fixture.reference(channel);
    int32 mismatches     = 0;
    for (int32 y = 0; y < fixture.height(); ++y) {
        for (int32 z = 0; z < side; ++z) {
            for (int32 x = 0; x < side; ++x) {
                const uint8 want = reference[world_fixture::flat(x + side, y, z + side)];
                const uint8 got  = light.level_at(channel, x, y, z);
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
    CHECK(light.level_at(light_channel::sky, 32, 41, 32) == full);
    CHECK(light.level_at(light_channel::sky, 32, 127, 32) == full);
    CHECK(light.level_at(light_channel::sky, 32, 40, 32) == 0);
    CHECK(light.level_at(light_channel::block, 32, 41, 32) == 0);
}

TEST_CASE(
    "under an overhang sky light falls by its falloff a step", "[light_column]"
) {
    world_fixture fixture{2};
    fixture.floor_at(40);
    fixture.fill_solid(0, 60, 0, side + 31, 60, world_fixture::wide - 1);

    const auto light = fixture.light();
    CHECK(light.level_at(light_channel::sky, 40, 59, 32) == full);
    CHECK(light.level_at(light_channel::sky, 31, 59, 32) == full - sky);
    CHECK(light.level_at(light_channel::sky, 30, 59, 32) == full - (2 * sky));
    CHECK(middle_mismatches(light, fixture, light_channel::sky) == 0);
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
    CHECK(middle_mismatches(light, holed, light_channel::sky) == 0);
    CHECK(light.level_at(light_channel::sky, 0, 45, 0) > 0);
}

TEST_CASE(
    "a torch lights its room by levels and the voxel keeps its own level", "[light_column]"
) {
    world_fixture room{1};
    room.fill_solid(0, 0, 0, world_fixture::wide - 1, 9, world_fixture::wide - 1);
    room.fill_solid(0, 21, 0, world_fixture::wide - 1, side - 1, world_fixture::wide - 1);
    room.emit(side + 20, 15, side + 20, torch);

    const auto light = room.light();
    CHECK(light.level_at(light_channel::block, 20, 15, 20) == torch);
    CHECK(light.level_at(light_channel::block, 21, 15, 20) == torch - light_column::block_falloff);
    CHECK(
        light.level_at(light_channel::block, 25, 15, 20) ==
        torch - (5 * light_column::block_falloff)
    );
    CHECK(middle_mismatches(light, room, light_channel::block) == 0);
    CHECK(middle_mismatches(light, room, light_channel::sky) == 0);
}

TEST_CASE(
    "a wall keeps torch light out and a door lets it round the corner", "[light_column]"
) {
    world_fixture room{1};
    room.fill_solid(0, 0, 0, world_fixture::wide - 1, 9, world_fixture::wide - 1);
    room.fill_solid(0, 21, 0, world_fixture::wide - 1, side - 1, world_fixture::wide - 1);
    room.emit(side + 27, 15, side + 20, torch);

    SECTION("a solid wall") {
        room.fill_solid(side + 30, 10, 0, side + 30, 20, world_fixture::wide - 1);
        const auto light = room.light();
        CHECK(light.level_at(light_channel::block, 29, 15, 20) > 0);
        CHECK(light.level_at(light_channel::block, 31, 15, 20) == 0);
        CHECK(middle_mismatches(light, room, light_channel::block) == 0);
    }

    SECTION("a door along the wall") {
        room.fill_solid(side + 30, 10, 0, side + 30, 20, side + 20);
        room.fill_solid(side + 30, 10, side + 22, side + 30, 20, world_fixture::wide - 1);
        const auto light = room.light();
        CHECK(light.level_at(light_channel::block, 31, 15, 20) > 0);
        CHECK(
            light.level_at(light_channel::block, 31, 15, 20) <
            light.level_at(light_channel::block, 29, 15, 20)
        );
        CHECK(middle_mismatches(light, room, light_channel::block) == 0);
    }
}

TEST_CASE(
    "light from emitters in the neighbour columns crosses into the middle", "[light_column]"
) {
    world_fixture room{1};
    room.fill_solid(0, 0, 0, world_fixture::wide - 1, 9, world_fixture::wide - 1);
    room.fill_solid(0, 21, 0, world_fixture::wide - 1, side - 1, world_fixture::wide - 1);
    room.emit(side - 5, 15, side + 10, torch);
    room.emit(side + side + 30, 15, side + side + 30, 12);
    room.emit(5, 12, 5, torch);

    const auto light = room.light();
    CHECK(
        light.level_at(light_channel::block, 0, 15, 10) == torch - (5 * light_column::block_falloff)
    );
    CHECK(middle_mismatches(light, room, light_channel::block) == 0);
}

TEST_CASE(
    "neighbour emitters at the edge of their reach still light the middle", "[light_column]"
) {
    world_fixture room{1};
    room.fill_solid(0, 0, 0, world_fixture::wide - 1, 9, world_fixture::wide - 1);
    room.fill_solid(0, 21, 0, world_fixture::wide - 1, side - 1, world_fixture::wide - 1);
    room.emit(side - 15, 15, side + 30, torch);
    room.emit(side - 8, 12, side - 7, torch);
    room.emit(side + side + 15, 15, side + 50, torch);

    const auto light = room.light();
    CHECK(light.level_at(light_channel::block, 0, 15, 30) == 1);
    CHECK(light.level_at(light_channel::block, 0, 12, 0) == 1);
    CHECK(light.level_at(light_channel::block, side - 1, 15, 50) == 0);
    CHECK(middle_mismatches(light, room, light_channel::block) == 0);
}

TEST_CASE(
    "the shadow of a pillar two voxels wide is one band without a groove", "[light_column]"
) {
    world_fixture room{1};
    room.fill_solid(0, 0, 0, world_fixture::wide - 1, 9, world_fixture::wide - 1);
    room.fill_solid(0, 21, 0, world_fixture::wide - 1, side - 1, world_fixture::wide - 1);
    room.emit(side + 20, 12, side + 15, torch);
    room.fill_solid(side + 20, 10, side + 20, side + 21, 20, side + 21);

    const auto light = room.light();
    const auto at    = [&](int32 x, int32 z) -> int32 {
        return light.level_at(light_channel::block, x, 10, z);
    };
    for (int32 z = 22; z < 26; ++z) {
        CHECK(at(21, z) == at(20, z));
        CHECK(at(21, z) == at(22, z));
        CHECK(at(21, z) < at(19, z));
    }
    CHECK(middle_mismatches(light, room, light_channel::block) == 0);
}

TEST_CASE(
    "the shadow of a pillar one voxel wide fills behind it", "[light_column]"
) {
    world_fixture room{1};
    room.fill_solid(0, 0, 0, world_fixture::wide - 1, 9, world_fixture::wide - 1);
    room.fill_solid(0, 21, 0, world_fixture::wide - 1, side - 1, world_fixture::wide - 1);
    room.emit(side + 20, 12, side + 15, torch);
    room.fill_solid(side + 20, 10, side + 20, side + 20, 20, side + 20);

    const auto light = room.light();
    CHECK(
        light.level_at(light_channel::block, 20, 10, 22) ==
        light.level_at(light_channel::block, 21, 10, 22)
    );
    CHECK(middle_mismatches(light, room, light_channel::block) == 0);
}

TEST_CASE(
    "a checkerboard of lava never brightens past one emitter", "[light_column]"
) {
    world_fixture field{1};
    field.fill_solid(0, 0, 0, world_fixture::wide - 1, 9, world_fixture::wide - 1);
    for (int32 z = side; z < side + 16; ++z) {
        for (int32 x = side; x < side + 16; ++x) {
            if (((x + z) % 2) == 0) {
                field.emit(x, 10, z, 13);
            }
        }
    }

    const auto light = field.light();
    uint8 brightest  = 0;
    for (int32 z = 0; z < 16; ++z) {
        for (int32 x = 0; x < 16; ++x) {
            if (((x + z) % 2) != 0) {
                brightest = std::max(brightest, light.level_at(light_channel::block, x, 10, z));
            }
        }
    }
    CHECK(brightest == 13 - light_column::block_falloff);
    CHECK(middle_mismatches(light, field, light_channel::block) == 0);
}

TEST_CASE(
    "a baked field agrees with the flood for both channels", "[light_column]"
) {
    world_fixture room{2};
    room.floor_at(40);
    room.fill_solid(0, 60, 0, world_fixture::wide - 1, 60, side + 40);
    room.emit(side + 10, 41, side + 10, torch);

    const auto light = room.light();
    for (const light_channel channel : {light_channel::sky, light_channel::block}) {
        for (int32 chunk = 0; chunk < 2; ++chunk) {
            const auto field = light.bake(channel, chunk * side);
            int32 mismatches = 0;
            for (int32 y = 0; y < side; ++y) {
                for (int32 z = 0; z < side; ++z) {
                    for (int32 x = 0; x < side; ++x) {
                        if (field.level_at(x, y, z) !=
                            light.level_at(channel, x, (chunk * side) + y, z)) {
                            ++mismatches;
                        }
                    }
                }
            }
            CHECK(mismatches == 0);
        }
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
    std::unordered_map<vec2i, std::unique_ptr<gen_column>> columns;
    int32 bottom = std::numeric_limits<int32>::max();

    for (int32 cx = 0; cx < grid; ++cx) {
        for (int32 cz = 0; cz < grid; ++cz) {
            auto column = std::make_unique<gen_column>(cx, cz);
            terrain_context ctx{
                .cx = cx,
                .cz = cz,
            };
            gen.generate(ctx);

            for (auto& draft : ctx.chunks) {
                auto data    = std::move(draft).publish(store).value();
                const auto y = data.coord.y;
                bottom       = std::min(bottom, y);
                column->create_chunk(y, std::move(data));
            }
            columns.emplace(vec2i{cx, cz}, std::move(column));
        }
    }

    std::unordered_map<vec2i, std::vector<std::optional<vw::content::model_view>>> stacks;
    int32 chunk_count = 0;

    for (auto& [coord, column] : columns) {
        auto& stack = stacks[coord];
        for (const auto& [cy, data] : column->get_all_chunk_data()) {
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
                const ecs::light_column fresh{around, {}, {}};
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
            ecs::light_column light{around, {}, std::move(scratch)};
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
                const vw::content::light_field field =
                    light.bake(vw::content::light_channel::sky, y_base);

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
