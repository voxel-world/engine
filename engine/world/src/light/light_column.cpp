module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using namespace ::vw::content;

namespace {

constexpr int32 s     = light_column::side;
constexpr int32 apron = light_column::apron;
constexpr int32 span  = light_column::span;

constexpr int32 words = 3;
constexpr int32 bit0  = s - apron;

static_assert(bit0 >= 0 && bit0 + span <= words * 64);
static_assert(bit0 + apron == 64);

constexpr uint64 outside_low  = bit0 == 0 ? uint64{0} : (uint64{1} << bit0) - 1;
constexpr int32 high_bits     = bit0 + span - 128;
constexpr uint64 outside_high = high_bits >= 64 ? uint64{0} : ~((uint64{1} << high_bits) - 1);

[[nodiscard]] auto row_base(
    int32 y, int32 z
) -> std::size_t {
    return ((static_cast<std::size_t>(y) * span) + static_cast<std::size_t>(z)) * words;
}

auto seal_outside(
    uint64* row
) -> void {
    row[0] |= outside_low;
    row[2] |= outside_high;
}

auto pad_as_open(
    const uint64* in, uint64* out
) -> void {
    out[0] = in[0] | outside_low;
    out[1] = in[1];
    out[2] = in[2] | outside_high;
}

auto shift_west(
    const uint64* in, uint64* out
) -> void {
    out[2] = (in[2] << 1) | (in[1] >> 63);
    out[1] = (in[1] << 1) | (in[0] >> 63);
    out[0] = (in[0] << 1) | 1U;
    seal_outside(out);
}

auto shift_east(
    const uint64* in, uint64* out
) -> void {
    out[0] = (in[0] >> 1) | (in[1] << 63);
    out[1] = (in[1] >> 1) | (in[2] << 63);
    out[2] = (in[2] >> 1) | (uint64{1} << 63);
    seal_outside(out);
}

}  // namespace

light_column::light_column(
    column_slice chunks_bottom_up, std::span<const light_seed> emitters
)
    : light_column{
          neighbourhood{{{}, {}, {}, {}, chunks_bottom_up, {}, {}, {}, {}}}, emitters, {}
      } {}

light_column::light_column(
    const neighbourhood& around, std::span<const light_seed> emitters, light_column_scratch scratch
)
    : buffers_{std::move(scratch)} {
    int32 chunks = 0;
    for (const auto& column : around) {
        chunks = std::max(chunks, static_cast<int32>(column.size()));
    }

    height_ = chunks * s;
    if (height_ == 0) {
        return;
    }

    const auto volume = static_cast<std::size_t>(height_) * span * span;
    for (auto& levels : buffers_.levels) {
        levels.assign(volume, 0);
    }

    build_solid_(around);
    seed_sky_();
    spread_(light_channel::sky);
    seed_emitters_(emitters);
    spread_(light_channel::block);
}

auto light_column::is_solid_(
    int32 x, int32 y, int32 z
) const -> bool {
    const int32 bit = x + bit0;
    return ((buffers_.solid[row_base(y, z) + static_cast<std::size_t>(bit / 64)] >> (bit % 64)) &
            1U) != 0;
}

auto light_column::build_solid_(
    const neighbourhood& around
) -> void {
    auto& solid = buffers_.solid;

    const auto plane = static_cast<std::size_t>(height_) * span * words;
    solid.assign(plane, 0);

    for (int32 dz = -1; dz <= 1; ++dz) {
        for (int32 dx = -1; dx <= 1; ++dx) {
            const auto& column = around[static_cast<std::size_t>(((dz + 1) * 3) + (dx + 1))];
            const int32 word   = 1 + dx;

            for (int32 lz = 0; lz < s; ++lz) {
                const int32 z = apron + (dz * s) + lz;
                if (z < 0 || z >= span) {
                    continue;
                }

                if (column.empty()) {
                    for (int32 y = 0; y < height_; ++y) {
                        solid[row_base(y, z) + static_cast<std::size_t>(word)] = ~uint64{0};
                    }
                    continue;
                }

                for (std::size_t i = 0; i < column.size(); ++i) {
                    const voxel_occupancy* occ = column[i];
                    if (occ == nullptr) {
                        continue;
                    }

                    const int32 base = static_cast<int32>(i) * s;
                    for (int32 ly = 0; ly < s; ++ly) {
                        solid[row_base(base + ly, z) + static_cast<std::size_t>(word)] =
                            occ->row(ly, lz);
                    }
                }
            }
        }
    }

    for (int32 y = 0; y < height_; ++y) {
        for (int32 z = 0; z < span; ++z) {
            seal_outside(&solid[row_base(y, z)]);
        }
    }
}

auto light_column::seed_sky_() -> void {
    auto& levels  = buffers_.levels[static_cast<std::size_t>(light_channel::sky)];
    auto& solid   = buffers_.solid;
    auto& open    = buffers_.open;
    auto& entered = buffers_.buckets[max_level];

    const auto plane = static_cast<std::size_t>(height_) * span * words;

    open.assign(plane, 0);
    for (int32 z = 0; z < span; ++z) {
        uint64 above[words] = {~uint64{0}, ~uint64{0}, ~uint64{0}};
        for (int32 y = height_ - 1; y >= 0; --y) {
            const auto at = row_base(y, z);

            uint64 any = 0;
            for (int32 w = 0; w < words; ++w) {
                above[w] &= ~solid[at + static_cast<std::size_t>(w)];
                open[at + static_cast<std::size_t>(w)] = above[w];
                any |= above[w];
            }

            if (any == 0) {
                break;
            }
        }
    }

    const uint64 all_open[words] = {~uint64{0}, ~uint64{0}, ~uint64{0}};

    for (int32 y = 0; y < height_; ++y) {
        for (int32 z = 0; z < span; ++z) {
            const auto at       = row_base(y, z);
            const uint64* here  = &open[at];
            const uint64* north = (z > 0) ? &open[row_base(y, z - 1)] : all_open;
            const uint64* south = (z + 1 < span) ? &open[row_base(y, z + 1)] : all_open;

            if ((here[0] | here[1] | here[2]) == 0) {
                continue;
            }

            uint64 padded[words]{};
            uint64 west[words]{};
            uint64 east[words]{};
            uint64 north_pad[words]{};
            uint64 south_pad[words]{};

            pad_as_open(here, padded);
            pad_as_open(north, north_pad);
            pad_as_open(south, south_pad);
            shift_west(padded, west);
            shift_east(padded, east);

            for (int32 w = 0; w < words; ++w) {
                uint64 lit = here[w];
                while (lit != 0) {
                    const auto b = static_cast<int32>(std::countr_zero(lit));
                    lit &= lit - 1;
                    levels[static_cast<std::size_t>(index_((w * 64) + b - bit0, y, z))] = max_level;
                }

                uint64 edge = here[w] & ~(west[w] & east[w] & north_pad[w] & south_pad[w]);
                while (edge != 0) {
                    const auto b = static_cast<int32>(std::countr_zero(edge));
                    edge &= edge - 1;
                    entered.push_back(index_((w * 64) + b - bit0, y, z));
                }
            }
        }
    }
}

auto light_column::seed_emitters_(
    std::span<const light_seed> emitters
) -> void {
    auto& levels = buffers_.levels[static_cast<std::size_t>(light_channel::block)];
    for (const light_seed& seed : emitters) {
        const int32 x = seed.at.x + apron;
        const int32 z = seed.at.z + apron;
        if (seed.level == 0 || x < 0 || x >= span || z < 0 || z >= span || seed.at.y < 0 ||
            seed.at.y >= height_) {
            continue;
        }

        const auto at = static_cast<std::size_t>(index_(x, seed.at.y, z));
        if (levels[at] >= seed.level) {
            continue;
        }
        levels[at] = seed.level;
        buffers_.buckets[seed.level].push_back(static_cast<int32>(at));
    }
}

auto light_column::spread_(
    light_channel channel
) -> void {
    auto& levels  = buffers_.levels[static_cast<std::size_t>(channel)];
    auto& buckets = buffers_.buckets;

    for (int32 level = max_level; level > 0; --level) {
        auto& bucket    = buckets[static_cast<std::size_t>(level)];
        const auto from = static_cast<uint8>(level);

        for (std::size_t i = 0; i < bucket.size(); ++i) {
            const int32 at = bucket[i];
            if (levels[static_cast<std::size_t>(at)] != from) {
                continue;
            }

            const int32 x = at % span;
            const int32 z = (at / span) % span;
            const int32 y = at / (span * span);

            const auto visit = [&](int32 nx, int32 ny, int32 nz, bool downward) {
                if (nx < 0 || nx >= span || nz < 0 || nz >= span || ny < 0 || ny >= height_) {
                    return;
                }
                const uint8 child = carried(channel, from, downward);
                if (child == 0 || is_solid_(nx, ny, nz)) {
                    return;
                }

                const auto to = static_cast<std::size_t>(index_(nx, ny, nz));
                if (levels[to] >= child) {
                    return;
                }

                levels[to] = child;
                buckets[child].push_back(static_cast<int32>(to));
            };

            visit(x - 1, y, z, false);
            visit(x + 1, y, z, false);
            visit(x, y, z - 1, false);
            visit(x, y, z + 1, false);
            visit(x, y - 1, z, true);
            visit(x, y + 1, z, false);

            if (channel != light_channel::block || is_solid_(x, y, z)) {
                continue;
            }

            const auto bridge = [&](int32 dx, int32 dy, int32 dz) {
                const int32 fx = x + (2 * dx);
                const int32 fy = y + (2 * dy);
                const int32 fz = z + (2 * dz);
                if (fx < 0 || fx >= span || fz < 0 || fz >= span || fy < 0 || fy >= height_ ||
                    is_solid_(x + dx, y + dy, z + dz) || is_solid_(fx, fy, fz)) {
                    return;
                }
                const auto to = static_cast<std::size_t>(index_(x + dx, y + dy, z + dz));
                if (levels[to] >= from ||
                    levels[static_cast<std::size_t>(index_(fx, fy, fz))] < from) {
                    return;
                }
                levels[to] = from;
                buckets[from].push_back(static_cast<int32>(to));
            };

            bridge(-1, 0, 0);
            bridge(1, 0, 0);
            bridge(0, 0, -1);
            bridge(0, 0, 1);
            bridge(0, -1, 0);
            bridge(0, 1, 0);
        }
        bucket.clear();
    }
    buckets[0].clear();
}

auto light_column::bake(
    light_channel channel, int32 y_base
) const -> light_field {
    constexpr int32 pages_side = light_field::pages_side;
    constexpr int32 page_count = light_field::page_count;
    constexpr int32 page_side  = light_field::page;

    if (y_base < 0 || y_base + s > height_) {
        return light_field{};
    }

    std::array<uint8, page_count> level{};
    std::array<uint8, page_count> mixed{};

    for (int32 py = 0; py < pages_side; ++py) {
        for (int32 ly = 0; ly < page_side; ++ly) {
            const int32 y = y_base + (py * page_side) + ly;

            for (int32 z = 0; z < s; ++z) {
                const uint8* row = row_(channel, y, z);
                const int32 pz   = z / page_side;

                for (int32 px = 0; px < pages_side; ++px) {
                    uint64 run = 0;
                    std::memcpy(&run, row + (px * page_side), sizeof(run));

                    const auto first = static_cast<uint8>(run & 0xFFU);
                    const auto slot = static_cast<std::size_t>(light_field::page_index(px, py, pz));

                    if (ly == 0 && (z % page_side) == 0) {
                        level[slot] = first;
                    }

                    const bool same = run == (static_cast<uint64>(first) * 0x0101010101010101ULL) &&
                        first == level[slot];
                    mixed[slot] |= static_cast<uint8>(!same);
                }
            }
        }
    }

    const bool chunk_uniform =
        std::ranges::none_of(mixed, [](uint8 m) -> bool { return m != 0; }) &&
        std::ranges::all_of(level, [&](uint8 l) -> bool { return l == level[0]; });

    if (chunk_uniform) {
        return light_field{level[0]};
    }

    std::vector<uint16> table(page_count);
    std::vector<light_field::page_type> pages;

    for (int32 pz = 0; pz < pages_side; ++pz) {
        for (int32 py = 0; py < pages_side; ++py) {
            for (int32 px = 0; px < pages_side; ++px) {
                const auto slot = static_cast<std::size_t>(light_field::page_index(px, py, pz));

                if (mixed[slot] == 0) {
                    table[slot] = static_cast<uint16>(level[slot] << 1);
                    continue;
                }

                light_field::page_type packed{};
                for (int32 lz = 0; lz < page_side; ++lz) {
                    for (int32 ly = 0; ly < page_side; ++ly) {
                        const uint8* row =
                            row_(channel, y_base + (py * page_side) + ly, (pz * page_side) + lz) +
                            (px * page_side);
                        const int32 at = (ly * page_side) + (lz * page_side * page_side);
                        std::memcpy(&packed[static_cast<std::size_t>(at)], row, page_side);
                    }
                }

                table[slot] = static_cast<uint16>(1U | (pages.size() << 1));
                pages.push_back(packed);
            }
        }
    }

    return light_field{std::move(table), std::move(pages)};
}

}  // namespace vw::ecs
