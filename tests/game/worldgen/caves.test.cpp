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

template <typename Work>
auto in_parallel(
    int32 count, const Work& work
) -> void {
    if (count <= 0) {
        return;
    }
    const auto cores = static_cast<int32>(std::max(1U, std::thread::hardware_concurrency()));
    std::atomic<int32> next{0};
    std::vector<std::jthread> crew;
    for (int32 one = 0; one < std::min(cores, count); ++one) {
        crew.emplace_back([&] {
            for (int32 at = next.fetch_add(1); at < count; at = next.fetch_add(1)) {
                work(at);
            }
        });
    }
}

class sampled_region {
public:
    static constexpr int32 chunk = 64;

    sampled_region(
        int32 columns_x,
        int32 columns_z,
        perlin_terrain_generator& gen,
        int32 origin_x = 0,
        int32 origin_z = 0
    )
        : columns_x_{columns_x}, columns_z_{columns_z} {
        const int32 count = columns_x_ * columns_z_;
        std::vector<terrain_context> columns(static_cast<std::size_t>(count));
        in_parallel(count, [&](int32 placed) {
            auto& column = columns[static_cast<std::size_t>(placed)];
            column.cx    = origin_x + (placed / columns_z_);
            column.cz    = origin_z + (placed % columns_z_);
            gen.generate(column);
            terrain_column_draft drafted{
                .coord  = {column.cx, column.cz},
                .chunks = std::move(column.chunks),
                .solid  = std::move(column.solid)
            };
            while (!drafted.solid.empty()) {
                static_cast<void>(
                    drafted.chunk_at(drafted.solid.front().y, default_world_units_per_voxel)
                );
            }
            column.chunks = std::move(drafted.chunks);
        });

        for (const auto& column : columns) {
            for (const auto& data : column.chunks) {
                min_y_ = std::min(min_y_, data.coord.y);
                max_y_ = std::max(max_y_, data.coord.y);
            }
        }

        columns_y_ = (max_y_ - min_y_) + 1;
        solid_.assign(static_cast<std::size_t>(size_x()) * size_y() * size_z(), 0);

        in_parallel(count, [&](int32 placed) {
            const int32 ix = placed / columns_z_;
            const int32 iz = placed % columns_z_;
            for (const auto& data : columns[static_cast<std::size_t>(placed)].chunks) {
                const auto voxels = data.voxels.read();
                const int32 cy    = data.coord.y - min_y_;
                const vec3i corner{ix * chunk, cy * chunk, iz * chunk};
                for (int32 pz = 0; pz < chunk / content::voxel_page_size; ++pz) {
                    for (int32 py = 0; py < chunk / content::voxel_page_size; ++py) {
                        for (int32 px = 0; px < chunk / content::voxel_page_size; ++px) {
                            fill_page_(
                                voxels.page_at({px, py, pz}),
                                corner + (vec3i{px, py, pz} * content::voxel_page_size)
                            );
                        }
                    }
                }
            }
        });

        lowest_solid_.assign(static_cast<std::size_t>(size_x()) * size_z(), size_y());
        highest_solid_.assign(static_cast<std::size_t>(size_x()) * size_z(), -1);
        in_parallel(size_z(), [&](int32 z) {
            for (int32 y = 0; y < size_y(); ++y) {
                for (int32 x = 0; x < size_x(); ++x) {
                    if (solid_[at(x, y, z)] != 0) {
                        const std::size_t column = (static_cast<std::size_t>(z) * size_x()) + x;
                        lowest_solid_[column]    = std::min(lowest_solid_[column], y);
                        highest_solid_[column]   = y;
                    }
                }
            }
        });
    }

    [[nodiscard]] auto size_x() const -> int32 {
        return columns_x_ * chunk;
    }
    [[nodiscard]] auto size_y() const -> int32 {
        return columns_y_ * chunk;
    }
    [[nodiscard]] auto size_z() const -> int32 {
        return columns_z_ * chunk;
    }

    [[nodiscard]] auto is_solid(
        int32 x, int32 y, int32 z
    ) const -> bool {
        if (x < 0 || y < 0 || z < 0 || x >= size_x() || y >= size_y() || z >= size_z()) {
            return true;
        }
        return solid_[at(x, y, z)] != 0;
    }

    [[nodiscard]] auto solid() const -> std::span<const uint8> {
        return solid_;
    }

    [[nodiscard]] auto highest_solid(
        int32 x, int32 z
    ) const -> int32 {
        return highest_solid_[(static_cast<std::size_t>(z) * size_x()) + x];
    }

    [[nodiscard]] auto is_underground(
        int32 x, int32 y, int32 z
    ) const -> bool {
        const std::size_t column = (static_cast<std::size_t>(z) * size_x()) + x;
        return y > lowest_solid_[column] && y < highest_solid_[column];
    }

    [[nodiscard]] auto at(
        int32 x, int32 y, int32 z
    ) const -> std::size_t {
        return (static_cast<std::size_t>(y) * size_z() + z) * size_x() + x;
    }

private:
    auto fill_page_(
        const content::model_page_view& page, const vec3i& corner
    ) -> void {
        const auto& colors = page.colors;
        if (colors.is_uniform() && colors.uniform.is_empty()) {
            return;
        }
        for (int32 z = 0; z < page.extent.z; ++z) {
            for (int32 y = 0; y < page.extent.y; ++y) {
                for (int32 x = 0; x < page.extent.x; ++x) {
                    const auto cell =
                        static_cast<std::size_t>(content::voxel_page_local_index(x, y, z));
                    const auto color = colors.at(cell);
                    if (!color.is_empty()) {
                        solid_[at(corner.x + x, corner.y + y, corner.z + z)] = 1;
                    }
                }
            }
        }
    }

    int32 columns_x_;
    int32 columns_z_;
    int32 columns_y_ = 1;
    int32 min_y_     = std::numeric_limits<int32>::max();
    int32 max_y_     = std::numeric_limits<int32>::lowest();
    std::vector<uint8> solid_;
    std::vector<int32> lowest_solid_;
    std::vector<int32> highest_solid_;
};

class voxel_bits {
public:
    explicit voxel_bits(
        const sampled_region& r
    )
        : size_x_{r.size_x()}
        , size_y_{r.size_y()}
        , size_z_{r.size_z()}
        , words_{(r.size_x() + 63) / 64}
        , bits_(static_cast<std::size_t>(words_) * r.size_y() * r.size_z(), 0) {}

    [[nodiscard]] static auto of_solid(
        const sampled_region& r
    ) -> voxel_bits {
        voxel_bits made{r};
        in_parallel(r.size_y(), [&](int32 y) {
            for (int32 z = 0; z < r.size_z(); ++z) {
                const auto row = made.row(y, z);
                for (int32 x = 0; x < r.size_x(); ++x) {
                    if (r.solid()[r.at(x, y, z)] != 0) {
                        row[static_cast<std::size_t>(x / 64)] |= uint64{1} << (x % 64);
                    }
                }
                made.close_row_(row);
            }
        });
        return made;
    }

    [[nodiscard]] auto test(
        int32 x, int32 y, int32 z
    ) const -> bool {
        const auto word = bits_[index_(y, z) + static_cast<std::size_t>(x / 64)];
        return ((word >> (x % 64)) & 1U) != 0;
    }

    [[nodiscard]] auto widened(
        const vec3i& low, const vec3i& high
    ) const -> voxel_bits {
        voxel_bits along_x{*this, 0};
        in_parallel(size_y_, [&](int32 y) {
            for (int32 z = 0; z < size_z_; ++z) {
                const auto from = row(y, z);
                const auto to   = along_x.row(y, z);
                for (int32 shift = low.x; shift <= high.x; ++shift) {
                    for (int32 word = 0; word < words_; ++word) {
                        to[static_cast<std::size_t>(word)] |= shifted_(from, word, shift);
                    }
                }
                along_x.close_row_(to);
            }
        });

        voxel_bits along_y{*this, 0};
        in_parallel(size_y_, [&](int32 y) {
            for (int32 z = 0; z < size_z_; ++z) {
                along_y.gather_(along_x, y, z, {low.y, high.y}, {0, 0});
            }
        });

        voxel_bits along_z{*this, 0};
        in_parallel(size_y_, [&](int32 y) {
            for (int32 z = 0; z < size_z_; ++z) {
                along_z.gather_(along_y, y, z, {0, 0}, {low.z, high.z});
            }
        });
        return along_z;
    }

private:
    voxel_bits(
        const voxel_bits& shape, uint64 fill
    )
        : size_x_{shape.size_x_}
        , size_y_{shape.size_y_}
        , size_z_{shape.size_z_}
        , words_{shape.words_}
        , bits_(shape.bits_.size(), fill) {}

    [[nodiscard]] auto index_(
        int32 y, int32 z
    ) const -> std::size_t {
        return ((static_cast<std::size_t>(y) * size_z_) + z) * words_;
    }

    [[nodiscard]] auto row(
        int32 y, int32 z
    ) -> std::span<uint64> {
        return std::span{bits_}.subspan(index_(y, z), static_cast<std::size_t>(words_));
    }

    [[nodiscard]] auto row(
        int32 y, int32 z
    ) const -> std::span<const uint64> {
        return std::span{bits_}.subspan(index_(y, z), static_cast<std::size_t>(words_));
    }

    auto close_row_(
        std::span<uint64> row
    ) const -> void {
        const int32 used = size_x_ % 64;
        if (used != 0) {
            row.back() |= ~uint64{0} << used;
        }
    }

    [[nodiscard]] auto shifted_(
        std::span<const uint64> from, int32 word, int32 shift
    ) const -> uint64 {
        const auto at = [&](int32 index) {
            return index < 0 || index >= words_ ?
                ~uint64{0} :
                from[static_cast<std::size_t>(index)];
        };
        if (shift == 0) {
            return at(word);
        }
        if (shift > 0) {
            return (at(word) >> shift) | (at(word + 1) << (64 - shift));
        }
        return (at(word) << -shift) | (at(word - 1) >> (64 + shift));
    }

    auto gather_(
        const voxel_bits& from, int32 y, int32 z, vec2i span_y, vec2i span_z
    ) -> void {
        const auto to = row(y, z);
        for (int32 dy = span_y.x; dy <= span_y.y; ++dy) {
            for (int32 dz = span_z.x; dz <= span_z.y; ++dz) {
                const int32 ny = y + dy;
                const int32 nz = z + dz;
                if (ny < 0 || nz < 0 || ny >= size_y_ || nz >= size_z_) {
                    std::ranges::fill(to, ~uint64{0});
                    return;
                }
                const auto source = from.row(ny, nz);
                for (std::size_t word = 0; word < to.size(); ++word) {
                    to[word] |= source[word];
                }
            }
        }
    }

    int32 size_x_;
    int32 size_y_;
    int32 size_z_;
    int32 words_;
    std::vector<uint64> bits_;
};

struct cave_stats {
    std::size_t underground_total = 0;
    std::size_t underground_air   = 0;

    std::size_t walkable = 0;

    std::size_t roomy = 0;

    std::size_t systems        = 0;
    std::size_t largest_system = 0;
    std::size_t median_system  = 0;

    std::size_t reachable = 0;

    std::size_t faces = 0;
};

constexpr vec3i arena_body_units{12, 28, 12};
const int32 world_units_per_voxel = perlin_terrain_generator::params{}.world_units_per_voxel;

[[nodiscard]] auto voxels_covering(
    int32 world_units
) -> int32 {
    return (world_units + world_units_per_voxel - 1) / world_units_per_voxel;
}

const vec3i arena_body_voxels{
    voxels_covering(arena_body_units.x),
    voxels_covering(arena_body_units.y),
    voxels_covering(arena_body_units.z),
};

constexpr int32 roomy_radius = 2;

auto measure(
    const sampled_region& r
) -> cave_stats {
    cave_stats stats;

    const std::size_t volume = static_cast<std::size_t>(r.size_x()) * r.size_y() * r.size_z();

    const auto solid   = voxel_bits::of_solid(r);
    const auto cramped = solid.widened(
        vec3i{-roomy_radius, -roomy_radius, -roomy_radius},
        vec3i{roomy_radius, roomy_radius, roomy_radius}
    );
    const auto blocked       = solid.widened(vec3i{0, 0, 0}, arena_body_voxels - vec3i{1, 1, 1});
    constexpr uint8 walkable = 1;
    constexpr uint8 counted  = 2;
    std::vector<uint8> marks(volume, 0);

    std::mutex merge;
    in_parallel(r.size_y(), [&](int32 y) {
        cave_stats plane;
        for (int32 z = 0; z < r.size_z(); ++z) {
            for (int32 x = 0; x < r.size_x(); ++x) {
                const std::size_t here = r.at(x, y, z);
                if (!r.is_underground(x, y, z)) {
                    continue;
                }

                ++plane.underground_total;
                if (r.is_solid(x, y, z)) {
                    continue;
                }

                ++plane.underground_air;

                constexpr std::array<vec3i, 6> sides{
                    vec3i{1, 0, 0},
                    vec3i{-1, 0, 0},
                    vec3i{0, 1, 0},
                    vec3i{0, -1, 0},
                    vec3i{0, 0, 1},
                    vec3i{0, 0, -1},
                };
                for (const auto& d : sides) {
                    if (r.is_solid(x + d.x, y + d.y, z + d.z)) {
                        ++plane.faces;
                    }
                }

                if (!cramped.test(x, y, z)) {
                    ++plane.roomy;
                }
                if (!blocked.test(x, y, z)) {
                    marks[here] = walkable;
                    ++plane.walkable;
                }
            }
        }
        const std::scoped_lock hold{merge};
        stats.underground_total += plane.underground_total;
        stats.underground_air += plane.underground_air;
        stats.faces += plane.faces;
        stats.roomy += plane.roomy;
        stats.walkable += plane.walkable;
    });

    std::vector<vec3i> stack;
    std::vector<std::size_t> sizes;

    const auto unseen = [&](int32 x, int32 y, int32 z) { return marks[r.at(x, y, z)] == walkable; };
    for (int32 y = 0; y < r.size_y(); ++y) {
        for (int32 z = 0; z < r.size_z(); ++z) {
            for (int32 x = 0; x < r.size_x(); ++x) {
                if (!unseen(x, y, z)) {
                    continue;
                }

                std::size_t size = 0;
                stack.push_back({x, y, z});
                while (!stack.empty()) {
                    const auto p = stack.back();
                    stack.pop_back();
                    if (!unseen(p.x, p.y, p.z)) {
                        continue;
                    }

                    int32 left = p.x;
                    while (left > 0 && unseen(left - 1, p.y, p.z)) {
                        --left;
                    }
                    int32 right = p.x;
                    while (right + 1 < r.size_x() && unseen(right + 1, p.y, p.z)) {
                        ++right;
                    }
                    for (int32 run = left; run <= right; ++run) {
                        marks[r.at(run, p.y, p.z)] = counted;
                    }
                    size += static_cast<std::size_t>(right - left + 1);

                    for (const vec2i& d : {vec2i{1, 0}, vec2i{-1, 0}, vec2i{0, 1}, vec2i{0, -1}}) {
                        const int32 ny = p.y + d.x;
                        const int32 nz = p.z + d.y;
                        if (ny < 0 || nz < 0 || ny >= r.size_y() || nz >= r.size_z()) {
                            continue;
                        }
                        bool inside = false;
                        for (int32 run = left; run <= right; ++run) {
                            const bool here = unseen(run, ny, nz);
                            if (here && !inside) {
                                stack.push_back({run, ny, nz});
                            }
                            inside = here;
                        }
                    }
                }

                sizes.push_back(size);
            }
        }
    }

    std::ranges::sort(sizes);
    stats.systems = sizes.size();
    if (!sizes.empty()) {
        stats.largest_system = sizes.back();
        stats.median_system  = sizes[sizes.size() / 2];
    }

    std::ranges::fill(marks, uint8{0});
    stack.clear();

    const auto open = [&](int32 x, int32 y, int32 z) {
        return y <= r.highest_solid(x, z) && !r.is_solid(x, y, z);
    };
    constexpr std::array<vec2i, 4> across{vec2i{1, 0}, vec2i{-1, 0}, vec2i{0, 1}, vec2i{0, -1}};

    for (int32 x = 0; x < r.size_x(); ++x) {
        for (int32 z = 0; z < r.size_z(); ++z) {
            const int32 open_from = r.highest_solid(x, z) + 1;
            for (const vec2i& d : across) {
                const int32 nx = x + d.x;
                const int32 nz = z + d.y;
                if (nx < 0 || nz < 0 || nx >= r.size_x() || nz >= r.size_z()) {
                    continue;
                }
                const int32 top = std::min(r.highest_solid(nx, nz), r.size_y() - 1);
                for (int32 y = open_from; y <= top; ++y) {
                    if (!r.is_solid(nx, y, nz)) {
                        stack.push_back({nx, y, nz});
                    }
                }
            }
        }
    }

    const auto fresh = [&](int32 x, int32 y, int32 z) {
        return open(x, y, z) && marks[r.at(x, y, z)] == 0;
    };
    while (!stack.empty()) {
        const auto p = stack.back();
        stack.pop_back();
        if (marks[r.at(p.x, p.y, p.z)] != 0) {
            continue;
        }

        int32 left = p.x;
        while (left > 0 && fresh(left - 1, p.y, p.z)) {
            --left;
        }
        int32 right = p.x;
        while (right + 1 < r.size_x() && fresh(right + 1, p.y, p.z)) {
            ++right;
        }
        for (int32 x = left; x <= right; ++x) {
            marks[r.at(x, p.y, p.z)] = counted;
            if (r.is_underground(x, p.y, p.z)) {
                ++stats.reachable;
            }
        }

        for (const vec2i& d : {vec2i{1, 0}, vec2i{-1, 0}, vec2i{0, 1}, vec2i{0, -1}}) {
            const int32 y = p.y + d.x;
            const int32 z = p.z + d.y;
            if (y < 0 || z < 0 || y >= r.size_y() || z >= r.size_z()) {
                continue;
            }
            bool inside = false;
            for (int32 x = left; x <= right; ++x) {
                const bool here = fresh(x, y, z);
                if (here && !inside) {
                    stack.push_back({x, y, z});
                }
                inside = here;
            }
        }
    }

    return stats;
}

auto report(
    std::string_view label, const cave_stats& stats
) -> void {
    const auto total = static_cast<float64>(stats.underground_total);
    const auto air   = static_cast<float64>(stats.underground_air);

    std::println(
        "{}: air {:.4f}  walkable {:.2f}  roomy {:.2f}  systems {}  "
        "largest/walkable {:.2f}  largest/median {:.0f}  from sky {:.2f}  faces/kvox {:.1f}",
        label,
        total > 0 ? air / total : 0.0,
        air > 0 ? static_cast<float64>(stats.walkable) / air : 0.0,
        air > 0 ? static_cast<float64>(stats.roomy) / air : 0.0,
        stats.systems,
        stats.walkable > 0 ?
            static_cast<float64>(stats.largest_system) / static_cast<float64>(stats.walkable) :
            0.0,
        stats.median_system > 0 ?
            static_cast<float64>(stats.largest_system) / static_cast<float64>(stats.median_system) :
            0.0,
        air > 0 ? static_cast<float64>(stats.reachable) / air : 0.0,
        total > 0 ? static_cast<float64>(stats.faces) * 1000.0 / total : 0.0
    );
}

}  // namespace

TEST_CASE(
    "cave shape sweep", "[world][caves][.sweep]"
) {
    struct probe {
        const char* label;
        int32 origin_x;
        int32 origin_z;
    };

    for (const auto& [label, origin_x, origin_z] : {
             probe{"at   0, 0", 0, 0},
             probe{"at  16, 8", 16, 8},
             probe{"at 40,24 ", 40, 24},
             probe{"at 64,64 ", 64, 64},
         }) {
        perlin_terrain_generator gen{perlin_terrain_generator::params{}};
        const sampled_region area{5, 5, gen, origin_x, origin_z};
        report(label, measure(area));
    }
}

TEST_CASE(
    "caves are rooms, not a tunnel network", "[world][caves]"
) {
    perlin_terrain_generator gen{perlin_terrain_generator::params{}};

    const sampled_region area{5, 5, gen};
    const auto stats = measure(area);

    const auto total = static_cast<float64>(stats.underground_total);
    const auto air   = static_cast<float64>(stats.underground_air);

    const auto fraction = total > 0 ? air / total : 0.0;
    const auto walkable = air > 0 ? static_cast<float64>(stats.walkable) / air : 0.0;
    const auto roomy    = air > 0 ? static_cast<float64>(stats.roomy) / air : 0.0;
    const auto biggest  = stats.walkable > 0 ?
         static_cast<float64>(stats.largest_system) / static_cast<float64>(stats.walkable) :
         0.0;

    INFO("air fraction: " << fraction);
    INFO("walkable share: " << walkable);
    INFO("roomy share: " << roomy);
    INFO("systems: " << stats.systems);
    INFO("largest system share: " << biggest);
    INFO(
        "largest/median size: "
        << (stats.median_system > 0 ?
                static_cast<float64>(stats.largest_system) /
                    static_cast<float64>(stats.median_system) :
                0.0)
    );
    REQUIRE(stats.underground_air > 0);

    REQUIRE(fraction > 0.0004);
    REQUIRE(fraction < 0.05);

    REQUIRE(walkable > 0.25);

    REQUIRE(roomy > 0.05);

    REQUIRE(stats.systems >= 4);
    REQUIRE(biggest < 0.7);
}

TEST_CASE(
    "some caves are open to the sky", "[world][caves]"
) {
    perlin_terrain_generator::params rugged{};
    rugged.island = false;
    hills_biome hills{};
    rugged.biomes = {hills};
    perlin_terrain_generator gen{rugged};

    constexpr std::array origins{vec2i{0, 0}, vec2i{64, 64}};
    std::array<cave_stats, origins.size()> found{};
    in_parallel(static_cast<int32>(origins.size()), [&](int32 at) {
        const auto origin = origins[static_cast<std::size_t>(at)];
        const sampled_region area{5, 5, gen, origin.x, origin.y};
        found[static_cast<std::size_t>(at)] = measure(area);
    });

    std::size_t air       = 0;
    std::size_t reachable = 0;
    for (const auto& stats : found) {
        air += stats.underground_air;
        reachable += stats.reachable;
    }

    const auto from_sky =
        air > 0 ? static_cast<float64>(reachable) / static_cast<float64>(air) : 0.0;

    INFO("reachable from sky: " << from_sky);
    REQUIRE(from_sky > 0.15);
}
