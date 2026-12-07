module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using namespace ::vw::content;

namespace {

constexpr int32 s     = sky_light_column::side;
constexpr int32 apron = sky_light_column::apron;
constexpr int32 span  = sky_light_column::span;

constexpr int32 words = 3;
constexpr int32 bit0  = s - apron;

static_assert(bit0 + span <= words * 64);
static_assert(bit0 + apron == 64);

constexpr uint64 outside_low  = (uint64{1} << bit0) - 1;
constexpr uint64 outside_high = ~((uint64{1} << (bit0 + span - 128)) - 1);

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

auto pad_as_sky(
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
    out[0] = in[0] << 1;
    seal_outside(out);
}

auto shift_east(
    const uint64* in, uint64* out
) -> void {
    out[0] = (in[0] >> 1) | (in[1] << 63);
    out[1] = (in[1] >> 1) | (in[2] << 63);
    out[2] = in[2] >> 1;
    seal_outside(out);
}

}  // namespace

sky_light_column::sky_light_column(
    column_slice chunks_bottom_up
)
    : sky_light_column{neighbourhood{{{}, {}, {}, {}, chunks_bottom_up, {}, {}, {}, {}}}, {}} {}

sky_light_column::sky_light_column(
    const neighbourhood& around, sky_light_scratch scratch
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

    buffers_.levels.assign(static_cast<std::size_t>(height_) * span * span, 0);

    build_solid_(around);
    seed_sky_();
    spread_();
}

auto sky_light_column::build_solid_(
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

auto sky_light_column::seed_sky_() -> void {
    auto& levels = buffers_.levels;
    auto& solid  = buffers_.solid;
    auto& sky    = buffers_.sky;

    const auto plane = static_cast<std::size_t>(height_) * span * words;

    sky.assign(plane, 0);
    for (int32 z = 0; z < span; ++z) {
        uint64 open[words] = {~uint64{0}, ~uint64{0}, ~uint64{0}};
        for (int32 y = height_ - 1; y >= 0; --y) {
            const auto at = row_base(y, z);

            uint64 any = 0;
            for (int32 w = 0; w < words; ++w) {
                open[w] &= ~solid[at + static_cast<std::size_t>(w)];
                sky[at + static_cast<std::size_t>(w)] = open[w];
                any |= open[w];
            }

            if (any == 0) {
                break;
            }
        }
    }

    auto& seeds = buffers_.seeds[max_level];
    seeds.clear();

    const uint64 all_sky[words] = {~uint64{0}, ~uint64{0}, ~uint64{0}};

    for (int32 y = 0; y < height_; ++y) {
        for (int32 z = 0; z < span; ++z) {
            const auto at       = row_base(y, z);
            const uint64* here  = &sky[at];
            const uint64* north = (z > 0) ? &sky[row_base(y, z - 1)] : all_sky;
            const uint64* south = (z + 1 < span) ? &sky[row_base(y, z + 1)] : all_sky;

            if ((here[0] | here[1] | here[2]) == 0) {
                continue;
            }

            uint64 padded[words]{};
            uint64 west[words]{};
            uint64 east[words]{};
            uint64 north_pad[words]{};
            uint64 south_pad[words]{};

            pad_as_sky(here, padded);
            pad_as_sky(north, north_pad);
            pad_as_sky(south, south_pad);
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
                    seeds.push_back(index_((w * 64) + b - bit0, y, z));
                }
            }
        }
    }
}

auto sky_light_column::spread_() -> void {
    auto& levels  = buffers_.levels;
    auto& solid   = buffers_.solid;
    auto& current = buffers_.frontier;
    auto& next    = buffers_.next;

    current.clear();

    for (uint8 level = max_level; level > 1; --level) {
        auto& entering = buffers_.seeds[level];
        current.insert(current.end(), entering.begin(), entering.end());
        entering.clear();

        if (current.empty()) {
            continue;
        }

        const auto child = static_cast<uint8>(level - 1);
        next.clear();

        for (const int32 at : current) {
            const int32 x = at % span;
            const int32 z = (at / span) % span;
            const int32 y = at / (span * span);

            const auto visit = [&](int32 nx, int32 ny, int32 nz) {
                if (nx < 0 || nx >= span || nz < 0 || nz >= span || ny < 0 || ny >= height_) {
                    return;
                }

                const int32 bit = nx + bit0;
                if (((solid[row_base(ny, nz) + static_cast<std::size_t>(bit / 64)] >> (bit % 64)) &
                     1U) != 0) {
                    return;
                }

                const auto to = static_cast<std::size_t>(index_(nx, ny, nz));
                if (levels[to] >= child) {
                    return;
                }

                levels[to] = child;
                next.push_back(static_cast<int32>(to));
            };

            visit(x - 1, y, z);
            visit(x + 1, y, z);
            visit(x, y, z - 1);
            visit(x, y, z + 1);
            visit(x, y - 1, z);
            visit(x, y + 1, z);
        }

        current.swap(next);
    }

    buffers_.seeds[1].clear();
    buffers_.seeds[0].clear();
    current.clear();
}

auto sky_light_column::bake(
    int32 y_base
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
                const uint8* row = row_(y, z);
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
                            row_(y_base + (py * page_side) + ly, (pz * page_side) + lz) +
                            (px * page_side);

                        for (int32 lx = 0; lx < page_side; ++lx) {
                            const int32 at = lx + (ly * page_side) + (lz * page_side * page_side);
                            const auto nibble = row[lx];
                            packed[static_cast<std::size_t>(at / 2)] |=
                                static_cast<uint8>((at % 2) == 0 ? nibble : (nibble << 4));
                        }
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
