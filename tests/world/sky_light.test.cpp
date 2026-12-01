#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

constexpr int32 side = vw::content::voxel_occupancy::side;

class column_fixture {
public:
    explicit column_fixture(
        int32 chunks
    )
        : occupancy_(static_cast<std::size_t>(chunks)) {}

    auto set_solid(
        int32 x, int32 y, int32 z
    ) -> void {
        occupancy_[static_cast<std::size_t>(y / side)].set_row(y % side, z, uint64{1} << x);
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
        fill_solid(0, 0, 0, side - 1, y, side - 1);
    }

    [[nodiscard]] auto light() const -> ecs::light_column {
        std::vector<const vw::content::voxel_occupancy*> bottom_up;
        for (const auto& occ : occupancy_) {
            bottom_up.push_back(&occ);
        }
        return ecs::light_column{std::span<const vw::content::voxel_occupancy* const>{bottom_up}};
    }

private:
    std::vector<vw::content::voxel_occupancy> occupancy_;
};

}  // namespace

TEST_CASE(
    "open sky is fully lit and rock is dark", "[sky_light]"
) {
    column_fixture fixture{2};
    fixture.floor_at(40);

    const auto light = fixture.light();

    REQUIRE(light.height() == 128);
    REQUIRE(light.level_at(32, 41, 32) == 15);
    REQUIRE(light.level_at(32, 127, 32) == 15);
    REQUIRE(light.level_at(32, 40, 32) == 0);
    REQUIRE(light.level_at(32, 0, 32) == 0);
}

TEST_CASE(
    "a shaft open to the sky is lit to the bottom", "[sky_light]"
) {
    column_fixture fixture{2};

    for (int32 y = 0; y <= 100; ++y) {
        for (int32 z = 0; z < side; ++z) {
            for (int32 x = 0; x < side; ++x) {
                if (x == 32 && z == 32) {
                    continue;
                }
                fixture.set_solid(x, y, z);
            }
        }
    }

    const auto light = fixture.light();

    REQUIRE(light.level_at(32, 100, 32) == 15);
    REQUIRE(light.level_at(32, 50, 32) == 15);
    REQUIRE(light.level_at(32, 0, 32) == 15);
    REQUIRE(light.level_at(33, 50, 32) == 0);
}

TEST_CASE(
    "under an overhang light falls one level a step", "[sky_light]"
) {
    column_fixture fixture{2};
    fixture.floor_at(40);

    fixture.fill_solid(0, 60, 0, 31, 60, side - 1);
    fixture.fill_solid(32, 41, 0, 32, 58, side - 1);

    const auto light = fixture.light();

    SECTION("the open half is untouched") {
        REQUIRE(light.level_at(40, 59, 32) == 15);
        REQUIRE(light.level_at(40, 41, 32) == 15);
    }

    SECTION("stepping in under the roof costs one a voxel") {
        REQUIRE(light.level_at(31, 59, 32) == 14);
        REQUIRE(light.level_at(30, 59, 32) == 13);
        REQUIRE(light.level_at(29, 59, 32) == 12);
    }

    SECTION("going down under the roof costs the same as going in") {
        REQUIRE(light.level_at(31, 58, 32) == 13);
        REQUIRE(light.level_at(31, 57, 32) == 12);
    }

    SECTION("fifteen steps from the mouth is dark") {
        REQUIRE(light.level_at(18, 59, 32) == 1);
        REQUIRE(light.level_at(17, 59, 32) == 0);
    }
}

TEST_CASE(
    "light reaches into a chamber a height map would call sealed", "[sky_light]"
) {
    column_fixture fixture{2};
    fixture.floor_at(40);

    fixture.fill_solid(10, 50, 10, 50, 50, 50);

    const auto light = fixture.light();

    SECTION("the lid itself carries nothing") {
        REQUIRE(light.level_at(30, 50, 30) == 0);
    }

    SECTION("light comes in under the lip and fades inward") {
        REQUIRE(light.level_at(9, 49, 30) == 15);
        REQUIRE(light.level_at(10, 49, 30) == 14);
        REQUIRE(light.level_at(11, 49, 30) == 13);
    }

    SECTION("the middle of the chamber is out of reach") {
        REQUIRE(light.level_at(30, 49, 30) == 0);
    }
}

TEST_CASE(
    "a flat world costs one layer of pages", "[sky_light]"
) {
    column_fixture fixture{2};
    fixture.floor_at(40);

    const auto light                      = fixture.light();
    const vw::content::light_field bottom = light.bake(0, vw::content::light_channel::sky);
    const vw::content::light_field top    = light.bake(side, vw::content::light_channel::sky);

    SECTION("a chunk of open sky is a byte") {
        REQUIRE(top.is_uniform());
        REQUIRE(top.uniform_level() == 15);
        REQUIRE(top.bytes() == 0);
    }

    SECTION("only the layer the floor cuts through is paged") {
        REQUIRE_FALSE(bottom.is_uniform());
        REQUIRE(bottom.mixed_pages() == 64);
        REQUIRE(bottom.bytes() == (512 * sizeof(uint16)) + (64 * 256));
    }
}

TEST_CASE(
    "a paged field reads back what was flooded", "[sky_light]"
) {
    column_fixture fixture{2};
    fixture.floor_at(40);
    fixture.fill_solid(0, 60, 0, 31, 60, side - 1);
    fixture.fill_solid(32, 41, 0, 32, 58, side - 1);

    const auto light = fixture.light();

    int32 mismatches = 0;
    for (int32 chunk = 0; chunk < 2; ++chunk) {
        const vw::content::light_field field =
            light.bake(chunk * side, vw::content::light_channel::sky);

        for (int32 y = 0; y < side; ++y) {
            for (int32 z = 0; z < side; ++z) {
                for (int32 x = 0; x < side; ++x) {
                    if (field.level_at(x, y, z) != light.level_at(x, (chunk * side) + y, z)) {
                        ++mismatches;
                    }
                }
            }
        }
    }

    REQUIRE(mismatches == 0);

    const vw::content::light_field bottom = light.bake(0, vw::content::light_channel::sky);
    REQUIRE(bottom.level_at(31, 59, 32) == 14);
    REQUIRE(bottom.level_at(30, 59, 32) == 13);
}

namespace {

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
        occupancy_[slot(x / side, z / side, y / side)].set_row(
            y % side, z % side, uint64{1} << (x % side)
        );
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

    auto lid_with_hole(
        int32 y, int32 hx0, int32 hz0, int32 hx1, int32 hz1
    ) -> void {
        fill_solid(0, y, 0, hx0 - 1, y, wide - 1);
        fill_solid(hx1 + 1, y, 0, wide - 1, y, wide - 1);
        fill_solid(hx0, y, 0, hx1, y, hz0 - 1);
        fill_solid(hx0, y, hz1 + 1, hx1, y, wide - 1);
    }

    auto set_column_height(
        int32 cx, int32 cz, int32 chunks
    ) -> void {
        heights_[static_cast<std::size_t>((cz * 3) + cx)] = chunks;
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
        const int32 cx = x / side;
        const int32 cz = z / side;
        if (y / side >= heights_[static_cast<std::size_t>((cz * 3) + cx)]) {
            return false;
        }
        return occupancy_[slot(cx, cz, y / side)].test(x % side, y % side, z % side);
    }

    [[nodiscard]] auto light(
        bool drop_diagonals = false
    ) const -> ecs::light_column {
        std::vector<std::vector<const vw::content::voxel_occupancy*>> held(9);
        ecs::light_column::neighbourhood around{};

        for (int32 i = 0; i < 9; ++i) {
            const bool corner = (i % 3) != 1 && (i / 3) != 1;
            if (drop_diagonals && corner) {
                continue;
            }
            for (int32 y = 0; y < heights_[static_cast<std::size_t>(i)]; ++y) {
                held[static_cast<std::size_t>(i)].push_back(&occupancy_[slot(i % 3, i / 3, y)]);
            }
            around[static_cast<std::size_t>(i)].occupancy = held[static_cast<std::size_t>(i)];
        }

        return ecs::light_column{around};
    }

    [[nodiscard]] auto sealed() const -> ecs::light_column {
        std::vector<const vw::content::voxel_occupancy*> middle;
        for (int32 y = 0; y < heights_[4]; ++y) {
            middle.push_back(&occupancy_[slot(1, 1, y)]);
        }
        return ecs::light_column{std::span<const vw::content::voxel_occupancy* const>{middle}};
    }

    [[nodiscard]] auto reference() const -> std::vector<uint8> {
        const int32 h = height();
        std::vector<uint8> level(
            static_cast<std::size_t>(wide) * wide * static_cast<std::size_t>(h), 0
        );

        std::vector<std::size_t> current;
        for (int32 x = 0; x < wide; ++x) {
            for (int32 z = 0; z < wide; ++z) {
                for (int32 y = h - 1; y >= 0; --y) {
                    if (solid_at(x, y, z)) {
                        break;
                    }
                    level[flat(x, y, z)] = ecs::light_column::max_level;
                    current.push_back(flat(x, y, z));
                }
            }
        }

        static constexpr int32 steps[6][3] = {
            {1, 0, 0},
            {-1, 0, 0},
            {0, 1, 0},
            {0, -1, 0},
            {0, 0, 1},
            {0, 0, -1},
        };

        std::vector<std::size_t> next;
        for (uint8 value = ecs::light_column::max_level; value > 1 && !current.empty(); --value) {
            const auto child = static_cast<uint8>(value - 1);
            next.clear();

            for (const std::size_t from : current) {
                const auto x = static_cast<int32>(from % wide);
                const auto z = static_cast<int32>((from / wide) % wide);
                const auto y = static_cast<int32>(from / (static_cast<std::size_t>(wide) * wide));

                for (const auto& step : steps) {
                    const int32 nx = x + step[0];
                    const int32 ny = y + step[1];
                    const int32 nz = z + step[2];
                    if (nx < 0 || nx >= wide || nz < 0 || nz >= wide || ny < 0 || ny >= h) {
                        continue;
                    }
                    if (solid_at(nx, ny, nz)) {
                        continue;
                    }

                    const auto to = flat(nx, ny, nz);
                    if (level[to] >= child) {
                        continue;
                    }
                    level[to] = child;
                    next.push_back(to);
                }
            }

            current.swap(next);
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
    const ecs::light_column& light,
    const world_fixture& fixture,
    const std::vector<uint8>& reference
) -> int32 {
    int32 mismatches = 0;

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
    "the skirt reproduces a flood over the whole neighbourhood", "[sky_light]"
) {
    world_fixture fixture{2};
    fixture.floor_at(40);

    fixture.fill_solid(56, 50, 20, 170, 50, 170);

    const auto reference = fixture.reference();

    SECTION("the skirt agrees everywhere") {
        REQUIRE(middle_mismatches(fixture.light(), fixture, reference) == 0);
    }

    SECTION("light really did come in from outside") {
        const auto light = fixture.light();
        REQUIRE(light.level_at(0, 49, 32) == 6);
        REQUIRE(light.level_at(5, 49, 32) == 1);
        REQUIRE(light.level_at(6, 49, 32) == 0);
    }

    SECTION("a sealed column gets it wrong") {
        REQUIRE(middle_mismatches(fixture.sealed(), fixture, reference) > 0);
    }
}

TEST_CASE(
    "the skirt corners come from the diagonal neighbours", "[sky_light]"
) {
    world_fixture fixture{2};
    fixture.floor_at(40);

    fixture.lid_with_hole(50, 58, 58, 61, 61);

    const auto reference = fixture.reference();

    SECTION("with the diagonals it agrees") {
        REQUIRE(middle_mismatches(fixture.light(), fixture, reference) == 0);
    }

    SECTION("the corner is carrying real light") {
        REQUIRE(fixture.light().level_at(0, 49, 0) == 9);
    }

    SECTION("without the diagonals it does not agree") {
        REQUIRE(middle_mismatches(fixture.light(true), fixture, reference) > 0);
    }
}

TEST_CASE(
    "a column shorter than its neighbours is not walled off", "[sky_light]"
) {
    world_fixture fixture{3};
    fixture.floor_at(40);
    fixture.fill_solid(0, 41, 0, 63, 170, world_fixture::wide - 1);
    fixture.set_column_height(1, 1, 2);

    const auto reference = fixture.reference();

    REQUIRE(middle_mismatches(fixture.light(), fixture, reference) == 0);
    REQUIRE(fixture.light().level_at(32, 130, 32) == 15);
}

TEST_CASE(
    "sky light cost on real terrain", "[.sky_light_measure]"
) {
    static constexpr int32 grid           = 5;
    static constexpr int32 pages_per_side = side / 8;
    static constexpr int32 skirt_pages    = 2;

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
    ecs::light_scratch scratch;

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
                    around[slot].occupancy = pointers[slot];
                }
            }

            const auto rowed = std::chrono::steady_clock::now();

            const bool scratch_first = ((cx + cz) % 2) == 0;
            uint64 fresh_ns          = 0;

            const auto time_fresh = [&] -> void {
                const auto from = std::chrono::steady_clock::now();
                const ecs::light_column fresh{around};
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
            ecs::light_column light{around, material_levels{}, std::move(scratch)};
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
                    light.bake(y_base, vw::content::light_channel::sky);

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
