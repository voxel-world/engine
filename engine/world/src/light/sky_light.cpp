module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::light_field;
using ::vw::content::model_view;
using ::vw::content::top_map;
using ::vw::content::top_map_ptr;
using ::vw::content::voxel_occupancy;

namespace {

constexpr int32 s          = voxel_occupancy::side;
constexpr int32 apron      = sky_reach;
constexpr int32 span       = s + (2 * apron);
constexpr int32 words      = 3;
constexpr int32 bit0       = s - apron;
constexpr uint8 open_level = light_field::max_level;
constexpr int32 page       = ::vw::content::voxel_page_size;
constexpr int32 pages      = s / page;
constexpr int32 skirt      = (apron + page - 1) / page;

constexpr uint32 most_lanes = 8;

static_assert(apron * sky_falloff >= open_level);
static_assert(bit0 > 0 && bit0 + apron == 64);

constexpr uint64 outside_low  = (uint64{1} << bit0) - 1;
constexpr uint64 outside_high = ~((uint64{1} << apron) - 1);

auto row_base(
    int32 y, int32 z
) -> std::size_t {
    return ((static_cast<std::size_t>(y) * span) + static_cast<std::size_t>(z)) * words;
}

auto cell_of(
    int32 x, int32 y, int32 z
) -> int32 {
    return (((y * span) + z) * span) + x;
}

auto row_of(
    const std::vector<uint8>& levels, int32 y, int32 z
) -> const uint8* {
    return &levels[static_cast<std::size_t>(cell_of(apron, y + apron, z + apron))];
}

struct reach {
    int32 from  = 0;
    int32 to    = 0;
    int32 shift = 0;
};

auto reach_of(
    int32 step
) -> reach {
    if (step < 0) {
        return {.from = s - apron, .to = s, .shift = apron - s};
    }
    return step > 0 ?
        reach{.from = 0, .to = apron, .shift = apron + s} :
        reach{.from = 0, .to = s, .shift = apron};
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

auto fill_solid(
    const sky_light_input& input, sky_light_scratch& scratch
) -> void {
    scratch.solid.assign(static_cast<std::size_t>(span) * span * words, 0);
    for (int32 dy = -1; dy <= 1; ++dy) {
        for (int32 dz = -1; dz <= 1; ++dz) {
            for (int32 dx = -1; dx <= 1; ++dx) {
                const auto& from = input.around[sky_light_input::chunk_index({dx, dy, dz})];
                if (!from.solid && !from.voxels.valid()) {
                    continue;
                }
                const reach along_y = reach_of(dy);
                const reach along_z = reach_of(dz);
                const auto word     = static_cast<std::size_t>(dx + 1);
                if (!from.solid) {
                    scratch.voxels.clear();
                    static_cast<void>(::vw::content::build_x_rows(
                        from.voxels,
                        scratch.voxels,
                        dx < 0 ? pages - skirt : 0,
                        dx > 0 ? skirt : pages,
                        dz < 0 ? pages - skirt : 0,
                        dz > 0 ? skirt : pages
                    ));
                }
                for (int32 y = along_y.from; y < along_y.to; ++y) {
                    for (int32 z = along_z.from; z < along_z.to; ++z) {
                        scratch.solid[row_base(y + along_y.shift, z + along_z.shift) + word] =
                            from.solid ? ~uint64{0} : scratch.voxels.row(y, z);
                    }
                }
            }
        }
    }
    for (std::size_t row = 0; row < scratch.solid.size(); row += words) {
        seal_outside(&scratch.solid[row]);
    }
}

auto seed_sky(
    const sky_light_input& input, sky_light_scratch& scratch
) -> void {
    auto& open = scratch.open;
    open.assign(static_cast<std::size_t>(span) * span * words, 0);
    const int32 base = (input.chunk.y * s) - apron;
    for (int32 dz = -1; dz <= 1; ++dz) {
        const reach along_z = reach_of(dz);
        for (int32 dx = -1; dx <= 1; ++dx) {
            const auto& tops    = *input.tops[sky_light_input::column_index({dx, dz})];
            const reach along_x = reach_of(dx);
            for (int32 z = along_z.from; z < along_z.to; ++z) {
                for (int32 x = along_x.from; x < along_x.to; ++x) {
                    const int32 first = std::max(tops.at(x, z) + 1 - base, 0);
                    if (first < span) {
                        open
                            [row_base(first, z + along_z.shift) +
                             static_cast<std::size_t>(dx + 1)] |= uint64{1} << x;
                    }
                }
            }
        }
    }
    constexpr auto layer = static_cast<std::size_t>(span) * words;
    for (std::size_t at = layer; at < open.size(); ++at) {
        open[at] |= open[at - layer];
    }
    for (std::size_t at = 0; at < open.size(); ++at) {
        open[at] &= ~scratch.solid[at];
    }

    auto& entered = scratch.buckets[open_level];
    constexpr std::array<uint64, words> all_open{~uint64{0}, ~uint64{0}, ~uint64{0}};
    for (int32 y = 0; y < span; ++y) {
        for (int32 z = 0; z < span; ++z) {
            const uint64* here  = &open[row_base(y, z)];
            const uint64* north = z > 0 ? &open[row_base(y, z - 1)] : all_open.data();
            const uint64* south = z + 1 < span ? &open[row_base(y, z + 1)] : all_open.data();
            if ((here[0] | here[1] | here[2]) == 0) {
                continue;
            }
            std::array<uint64, words> padded{};
            std::array<uint64, words> west{};
            std::array<uint64, words> east{};
            std::array<uint64, words> north_pad{};
            std::array<uint64, words> south_pad{};
            pad_as_open(here, padded.data());
            pad_as_open(north, north_pad.data());
            pad_as_open(south, south_pad.data());
            shift_west(padded.data(), west.data());
            shift_east(padded.data(), east.data());
            for (std::size_t w = 0; w < words; ++w) {
                const auto first = (static_cast<int32>(w) * 64) - bit0;
                for (uint64 lit = here[w]; lit != 0; lit &= lit - 1) {
                    scratch.levels[static_cast<std::size_t>(
                        cell_of(first + std::countr_zero(lit), y, z)
                    )] = open_level;
                }
                for (uint64 edge = here[w] & ~(west[w] & east[w] & north_pad[w] & south_pad[w]);
                     edge != 0;
                     edge &= edge - 1) {
                    entered.push_back(cell_of(first + std::countr_zero(edge), y, z));
                }
            }
        }
    }
}

auto spread(
    sky_light_scratch& scratch
) -> void {
    auto& levels        = scratch.levels;
    const auto is_solid = [&](int32 x, int32 y, int32 z) {
        const int32 bit = x + bit0;
        return ((scratch.solid[row_base(y, z) + static_cast<std::size_t>(bit / 64)] >> (bit % 64)) &
                1U) != 0;
    };
    for (int32 level = open_level; level > sky_falloff; --level) {
        auto& bucket     = scratch.buckets[static_cast<std::size_t>(level)];
        const auto child = static_cast<uint8>(level - sky_falloff);
        for (std::size_t i = 0; i < bucket.size(); ++i) {
            const int32 at = bucket[i];
            if (levels[static_cast<std::size_t>(at)] != level) {
                continue;
            }
            const int32 x    = at % span;
            const int32 z    = (at / span) % span;
            const int32 y    = at / (span * span);
            const auto visit = [&](int32 nx, int32 ny, int32 nz) {
                if (nx < 0 || nx >= span || ny < 0 || ny >= span || nz < 0 || nz >= span) {
                    return;
                }
                const int32 to = cell_of(nx, ny, nz);
                auto& held     = levels[static_cast<std::size_t>(to)];
                if (held >= child || is_solid(nx, ny, nz)) {
                    return;
                }
                held = child;
                scratch.buckets[child].push_back(to);
            };
            visit(x - 1, y, z);
            visit(x + 1, y, z);
            visit(x, y - 1, z);
            visit(x, y + 1, z);
            visit(x, y, z - 1);
            visit(x, y, z + 1);
        }
    }
    for (auto& bucket : scratch.buckets) {
        bucket.clear();
    }
}

auto field_of(
    const std::vector<uint8>& levels
) -> light_field {
    constexpr int32 pages_side = light_field::pages_side;
    constexpr int32 page_count = light_field::page_count;
    constexpr int32 page_side  = light_field::page;

    std::array<uint8, page_count> level{};
    std::array<uint8, page_count> mixed{};

    for (int32 py = 0; py < pages_side; ++py) {
        for (int32 ly = 0; ly < page_side; ++ly) {
            const int32 y = (py * page_side) + ly;

            for (int32 z = 0; z < s; ++z) {
                const uint8* row = row_of(levels, y, z);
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
    std::vector<light_field::page_type> filled;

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
                            row_of(levels, (py * page_side) + ly, (pz * page_side) + lz) +
                            (px * page_side);
                        const int32 at = (ly * page_side) + (lz * page_side * page_side);
                        std::memcpy(&packed[static_cast<std::size_t>(at)], row, page_side);
                    }
                }

                table[slot] = static_cast<uint16>(1U | (filled.size() << 1));
                filled.push_back(packed);
            }
        }
    }

    return light_field{std::move(table), std::move(filled)};
}

}  // namespace

auto open_tops() -> const top_map_ptr& {
    static const auto tops = std::make_shared<const top_map>();
    return tops;
}

auto shut_tops() -> const top_map_ptr& {
    static const auto tops = std::make_shared<const top_map>(top_map::shut);
    return tops;
}

auto uniform_sky(
    std::span<const top_map_ptr, 9> tops, int32 chunk_y
) -> std::optional<uint8> {
    const int32 floor = chunk_y * s;
    if (floor > tops[sky_light_input::middle_column]->high()) {
        return open_level;
    }
    const int32 ceiling = floor + s - 1 + sky_reach;
    if (std::ranges::all_of(tops, [&](const top_map_ptr& at) { return at->low() >= ceiling; })) {
        return uint8{0};
    }
    return std::nullopt;
}

auto build_sky_light(
    const sky_light_input& input, sky_light_scratch& scratch
) -> light_field {
    if (const auto level = uniform_sky(input.tops, input.chunk.y)) {
        return light_field{*level};
    }
    scratch.levels.assign(static_cast<std::size_t>(span) * span * span, 0);
    fill_solid(input, scratch);
    seed_sky(input, scratch);
    spread(scratch);
    return field_of(scratch.levels);
}

sky_light_builder::sky_light_builder(
    task_executor& jobs
)
    : jobs_{
          jobs,
          [this](uint32, const sky_light_input* input) { build_(*input); },
          std::clamp(jobs.get_stats().workers / 2, 1U, most_lanes)
      } {}

sky_light_builder::~sky_light_builder() {
    jobs_.close();
    jobs_.wait();
}

auto sky_light_builder::request(
    sky_light_input input, std::vector<::vw::content::model_snapshot> held
) -> bool {
    const vec3i chunk        = input.chunk;
    const auto [at, planned] = held_.try_emplace(chunk, std::move(input), std::move(held));
    if (!planned) {
        return false;
    }
    if (!jobs_.submit(&at->second.input)) {
        held_.erase(at);
        return false;
    }
    return true;
}

auto sky_light_builder::try_pop() -> std::optional<sky_light_arrival> {
    std::optional<sky_light_arrival> arrival;
    {
        const std::scoped_lock lock{mutex_};
        if (completed_.empty()) {
            return std::nullopt;
        }
        arrival = std::move(completed_.front());
        completed_.pop_front();
    }
    held_.erase(arrival->chunk);
    return arrival;
}

auto sky_light_builder::wait_idle() -> void {
    jobs_.wait();
}

auto sky_light_builder::stats() const -> sky_light_stats {
    const std::scoped_lock lock{mutex_};
    return stats_;
}

auto sky_light_builder::take_scratch_() -> std::unique_ptr<sky_light_scratch> {
    const std::scoped_lock lock{mutex_};
    if (idle_scratch_.empty()) {
        return std::make_unique<sky_light_scratch>();
    }
    auto scratch = std::move(idle_scratch_.back());
    idle_scratch_.pop_back();
    return scratch;
}

auto sky_light_builder::build_(
    const sky_light_input& input
) -> void {
    const auto started = std::chrono::steady_clock::now();
    auto scratch       = take_scratch_();
    auto field         = build_sky_light(input, *scratch);
    const auto spent =
        std::chrono::duration<float32, std::milli>(std::chrono::steady_clock::now() - started)
            .count();
    const std::scoped_lock lock{mutex_};
    completed_.push_back({.chunk = input.chunk, .field = std::move(field)});
    idle_scratch_.push_back(std::move(scratch));
    ++stats_.built;
    stats_.work_ms += static_cast<float64>(spent);
    stats_.max_ms = std::max(stats_.max_ms, spent);
}

}  // namespace vw::ecs
