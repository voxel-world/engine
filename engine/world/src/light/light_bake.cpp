module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::light_field;
using ::vw::content::model_view;
using ::vw::content::voxel_occupancy;

namespace {

constexpr int32 side        = voxel_occupancy::side;
constexpr int32 page        = ::vw::content::voxel_page_size;
constexpr int32 pages       = side / page;
constexpr int32 skirt_pages = std::min((light_column::apron + page - 1) / page, pages);
constexpr uint8 open_sky    = light_field::max_level;

constexpr std::array<vec3i, 6> steps{{
    {1, 0, 0},
    {-1, 0, 0},
    {0, 1, 0},
    {0, -1, 0},
    {0, 0, 1},
    {0, 0, -1},
}};

constexpr int32 step_down = 3;

auto chunk_of(
    vec3i voxel
) -> vec3i {
    return {voxel.x >> 6, voxel.y >> 6, voxel.z >> 6};
}

auto local_of(
    vec3i voxel
) -> vec3i {
    return {voxel.x & (side - 1), voxel.y & (side - 1), voxel.z & (side - 1)};
}

auto carried(
    ::vw::content::light_channel channel, uint8 level, int32 step
) -> uint8 {
    return light_column::carried(channel, level, step == step_down);
}

}  // namespace

light_baker::light_baker(
    task_executor& jobs, const material_levels& emission
)
    : emission_{emission}
    , jobs_(jobs, [this](uint32, bake_job& job) { bake_(job); }, concurrent_bakes) {
    idle_scratch_.reserve(concurrent_bakes);
}

light_baker::~light_baker() {
    close();
}

auto light_baker::close() -> void {
    jobs_.close();
}

auto light_baker::wait() -> void {
    jobs_.wait();
}

auto light_baker::request(
    light_bake_request job
) -> bool {
    const vec2i coord = job.coord;
    {
        std::scoped_lock lock(completed_mutex_);
        if (pending_.contains(coord)) {
            return true;
        }
        pending_.insert(coord);
    }

    std::vector<::vw::content::model_snapshot> held = std::move(job.held);
    if (!jobs_.submit(
            bake_job{
                .coord        = coord,
                .bottom       = job.bottom,
                .stacks       = std::move(job.stacks),
                .revisions    = std::move(job.revisions),
                .neighbours   = std::move(job.neighbours),
                .seeds        = std::move(job.seeds),
                .seeds_serial = job.seeds_serial,
            }
        )) {
        std::scoped_lock lock(completed_mutex_);
        pending_.erase(coord);
        return false;
    }
    held_[coord] = std::move(held);
    return true;
}

auto light_baker::try_pop() -> std::optional<light_bake_result> {
    std::scoped_lock lock(completed_mutex_);
    if (completed_.empty()) {
        return std::nullopt;
    }
    light_bake_result result = std::move(completed_.front());
    completed_.pop();
    pending_.erase(result.coord);
    held_.erase(result.coord);
    return result;
}

auto light_baker::is_pending(
    vec2i coord
) const -> bool {
    std::scoped_lock lock(completed_mutex_);
    return pending_.contains(coord);
}

auto light_baker::pending_count() const -> uint32 {
    std::scoped_lock lock(completed_mutex_);
    return static_cast<uint32>(pending_.size());
}

auto light_baker::latency() const -> std::pair<float32, float32> {
    std::scoped_lock lock(stats_mutex_);
    const auto summary = latency_.summarize();
    return {summary.p50_us, summary.p99_us};
}

auto light_baker::take_scratch_() -> std::unique_ptr<worker_scratch> {
    std::scoped_lock lock(scratch_mutex_);
    if (idle_scratch_.empty()) {
        return std::make_unique<worker_scratch>();
    }
    auto space = std::move(idle_scratch_.back());
    idle_scratch_.pop_back();
    return space;
}

auto light_baker::return_scratch_(
    std::unique_ptr<worker_scratch> space
) -> void {
    std::scoped_lock lock(scratch_mutex_);
    idle_scratch_.push_back(std::move(space));
}

auto light_baker::bake_(
    bake_job& job
) -> void {
    const auto started    = std::chrono::steady_clock::now();
    auto taken            = take_scratch_();
    worker_scratch& space = *taken;

    light_column::neighbourhood around{};
    for (int32 dz = -1; dz <= 1; ++dz) {
        for (int32 dx = -1; dx <= 1; ++dx) {
            const auto slot  = static_cast<std::size_t>(((dz + 1) * 3) + (dx + 1));
            const auto& from = job.stacks[slot];

            const int32 px0 = dx < 0 ? pages - skirt_pages : 0;
            const int32 px1 = dx > 0 ? skirt_pages : pages;
            const int32 pz0 = dz < 0 ? pages - skirt_pages : 0;
            const int32 pz1 = dz > 0 ? skirt_pages : pages;

            space.held[slot].resize(from.size());
            space.pointers[slot].clear();
            for (std::size_t i = 0; i < from.size(); ++i) {
                if (from[i].valid()) {
                    if (!::vw::content::build_x_rows(
                            from[i], space.held[slot][i], px0, px1, pz0, pz1
                        )) {
                        space.held[slot][i].clear();
                    }
                    space.pointers[slot].push_back(&space.held[slot][i]);
                } else {
                    space.pointers[slot].push_back(nullptr);
                }
            }
            around[slot] = space.pointers[slot];
        }
    }

    space.emitters.clear();
    for (int32 dz = -1; dz <= 1; ++dz) {
        for (int32 dx = -1; dx <= 1; ++dx) {
            const auto& from = job.stacks[static_cast<std::size_t>(((dz + 1) * 3) + (dx + 1))];
            for (std::size_t i = 0; i < from.size(); ++i) {
                if (!from[i].valid()) {
                    continue;
                }
                space.found.clear();
                ::vw::content::collect_emitters(from[i], emission_, space.found);
                for (const auto& emitter : space.found) {
                    space.emitters.push_back({
                        .at =
                            {(dx * side) + emitter.x,
                             (static_cast<int32>(i) * side) + emitter.y,
                             (dz * side) + emitter.z},
                        .level = emitter.level,
                    });
                }
            }
        }
    }

    space.emitters.insert(space.emitters.end(), job.seeds.begin(), job.seeds.end());

    light_column light{around, space.emitters, std::move(space.flood)};

    light_bake_result result;
    result.coord        = job.coord;
    result.bottom       = job.bottom;
    result.revisions    = std::move(job.revisions);
    result.neighbours   = std::move(job.neighbours);
    result.seeds_serial = job.seeds_serial;

    const auto& middle = job.stacks[4];
    result.fields.reserve(middle.size());
    for (std::size_t i = 0; i < middle.size(); ++i) {
        const int32 y_base = static_cast<int32>(i) * side;
        result.fields.push_back(
            middle[i].valid() ?
                ::vw::content::light_fields{
                    light.bake(::vw::content::light_channel::sky, y_base),
                    light.bake(::vw::content::light_channel::block, y_base),
                } :
                ::vw::content::light_fields{}
        );
    }

    space.flood = std::move(light).release();
    return_scratch_(std::move(taken));

    {
        std::scoped_lock lock(stats_mutex_);
        latency_.record(
            static_cast<uint64>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - started
                )
                    .count()
            )
        );
    }

    std::scoped_lock lock(completed_mutex_);
    completed_.push(std::move(result));
}

light_relight::light_relight(
    const material_levels& emission
)
    : emission_{emission} {}

auto light_relight::note_cell(
    vec3i voxel
) -> void {
    scans_.push_back({
        .low    = voxel - vec3i{1, 1, 1},
        .high   = voxel + vec3i{1, 1, 1},
        .cursor = voxel - vec3i{1, 1, 1},
    });
}

auto light_relight::clear() -> void {
    scans_.clear();
    for (wave& each : waves_) {
        each.dimming.clear();
        each.brightening.clear();
    }
    touched_.clear();
    cached_ = {};
}

auto light_relight::backlog() const -> uint32 {
    std::size_t queued = scans_.size();
    for (const wave& each : waves_) {
        queued += each.dimming.size() + each.brightening.size();
    }
    return static_cast<uint32>(queued);
}

auto light_relight::place_of_(
    world_grid& grid, vec3i voxel
) -> const place& {
    const vec3i chunk = chunk_of(voxel);
    if (chunk == cached_.chunk) {
        return cached_;
    }

    cached_       = {};
    cached_.chunk = chunk;
    if (auto* held = grid.get_chunk(chunk); held != nullptr) {
        const auto& volume = held->get_volume();
        cached_.loaded     = true;
        if (volume) {
            cached_.voxels    = volume->read_voxels();
            cached_.fields[0] = volume->light(channel::sky);
            cached_.fields[1] = volume->light(channel::block);
        }
    } else if (const auto levels = grid.column_levels({chunk.x, chunk.z}); !levels.empty()) {
        cached_.loaded    = true;
        cached_.above_top = chunk.y > levels.back();
    }
    return cached_;
}

auto light_relight::level_(
    world_grid& grid, channel lit, vec3i voxel
) -> std::optional<uint8> {
    const place& at = place_of_(grid, voxel);
    if (!at.loaded) {
        return std::nullopt;
    }
    const auto* field = at.fields[static_cast<std::size_t>(lit)];
    if (field == nullptr) {
        if (!at.above_top) {
            return std::nullopt;
        }
        return lit == channel::sky ? open_sky : uint8{0};
    }
    return field->level_at(local_of(voxel));
}

auto light_relight::voxel_(
    world_grid& grid, vec3i at
) -> voxel {
    const place& found = place_of_(grid, at);
    return found.voxels.valid() ? found.voxels.voxel_at(local_of(at)) : voxel{};
}

auto light_relight::seed_(
    channel lit, vec3i at
) const -> uint8 {
    return lit == channel::block && seeds_ != nullptr ? seeds_->level_at(at) : uint8{0};
}

auto light_relight::put_(
    world_grid& grid, channel lit, vec3i voxel, uint8 level
) -> void {
    const place& at = place_of_(grid, voxel);
    auto* field     = at.fields[static_cast<std::size_t>(lit)];
    if (field == nullptr) {
        return;
    }
    if (field->is_uniform() || touched_.empty() || touched_.back() != field) {
        touched_.push_back(field);
    }
    field->set(local_of(voxel), level);
}

auto light_relight::check_(
    world_grid& grid, channel lit, vec3i at
) -> void {
    const auto stored = level_(grid, lit, at);
    if (!stored) {
        return;
    }

    wave& queue        = wave_(lit);
    const voxel inside = voxel_(grid, at);
    if (!inside.is_empty()) {
        const uint8 own = lit == channel::block ? emission_[inside.material.value] : uint8{0};
        if (*stored > own) {
            put_(grid, lit, at, 0);
            queue.dimming.push_back({.at = at, .level = *stored});
        }
        if (own > 0 && own != level_(grid, lit, at).value_or(0)) {
            put_(grid, lit, at, own);
            queue.brightening.push_back(at);
        }
        return;
    }

    uint8 wanted = seed_(lit, at);
    for (int32 step = 0; step < 6; ++step) {
        const vec3i from = at - steps[static_cast<std::size_t>(step)];
        if (const auto there = level_(grid, lit, from)) {
            wanted = std::max(wanted, carried(lit, *there, step));
        }
    }
    if (lit == channel::block) {
        for (int32 step = 0; step < 6; step += 2) {
            wanted = std::max(wanted, bridged_(grid, at, steps[static_cast<std::size_t>(step)]));
        }
    }

    if (wanted > *stored) {
        put_(grid, lit, at, wanted);
        queue.brightening.push_back(at);
    } else if (wanted < *stored) {
        const uint8 own = seed_(lit, at);
        put_(grid, lit, at, own);
        queue.dimming.push_back({.at = at, .level = *stored});
        if (own > 0) {
            queue.brightening.push_back(at);
        }
    }
}

auto light_relight::dim_(
    world_grid& grid, channel lit, uint32& consumed, uint32 budget
) -> void {
    wave& queue = wave_(lit);
    while (!queue.dimming.empty() && consumed < budget) {
        ++consumed;
        const dimming gone = queue.dimming.front();
        queue.dimming.pop_front();

        for (int32 step = 0; step < 6; ++step) {
            const vec3i next  = gone.at + steps[static_cast<std::size_t>(step)];
            const auto stored = level_(grid, lit, next);
            if (!stored || *stored == 0) {
                continue;
            }

            if (!voxel_(grid, next).is_empty()) {
                queue.brightening.push_back(next);
                continue;
            }

            const bool fed = *stored < gone.level ||
                (lit == channel::block && *stored == gone.level) ||
                (lit == channel::sky && step == step_down && gone.level == open_sky &&
                 *stored == open_sky);
            if (fed) {
                const uint8 own = seed_(lit, next);
                put_(grid, lit, next, own);
                queue.dimming.push_back({.at = next, .level = *stored});
                if (own > 0) {
                    queue.brightening.push_back(next);
                }
            } else {
                queue.brightening.push_back(next);
            }
        }
    }
}

auto light_relight::brighten_(
    world_grid& grid, channel lit, uint32& consumed, uint32 budget
) -> void {
    wave& queue = wave_(lit);
    if (!queue.dimming.empty()) {
        return;
    }
    while (!queue.brightening.empty() && consumed < budget) {
        ++consumed;
        const vec3i from = queue.brightening.front();
        queue.brightening.pop_front();

        const auto level = level_(grid, lit, from);
        if (!level || *level == 0) {
            continue;
        }

        for (int32 step = 0; step < 6; ++step) {
            const vec3i next  = from + steps[static_cast<std::size_t>(step)];
            const uint8 child = carried(lit, *level, step);
            if (child == 0) {
                continue;
            }
            const auto stored = level_(grid, lit, next);
            if (!stored || child <= *stored || !voxel_(grid, next).is_empty()) {
                continue;
            }

            put_(grid, lit, next, child);
            queue.brightening.push_back(next);
        }

        if (lit != channel::block || !voxel_(grid, from).is_empty()) {
            continue;
        }
        for (const vec3i& step : steps) {
            const vec3i next  = from + step;
            const uint8 child = bridged_(grid, next, step);
            const auto stored = level_(grid, lit, next);
            if (!stored || child <= *stored || !voxel_(grid, next).is_empty()) {
                continue;
            }
            put_(grid, lit, next, child);
            queue.brightening.push_back(next);
        }
    }
}

auto light_relight::bridged_(
    world_grid& grid, vec3i at, vec3i along
) -> uint8 {
    const vec3i ahead  = at + along;
    const vec3i behind = at - along;
    if (!voxel_(grid, ahead).is_empty() || !voxel_(grid, behind).is_empty()) {
        return 0;
    }
    const auto front = level_(grid, channel::block, ahead);
    const auto back  = level_(grid, channel::block, behind);
    return front && back ? std::min(*front, *back) : uint8{0};
}

auto light_relight::settle_touched_() -> void {
    std::ranges::sort(touched_);
    const auto [first, last] = std::ranges::unique(touched_);
    touched_.erase(first, last);
    for (::vw::content::light_field* field : touched_) {
        field->settle();
    }
    touched_.clear();
}

auto light_relight::run(
    world_grid& grid, const light_seeds& seeds, const light_settings& settings
) -> uint32 {
    seeds_              = &seeds;
    cached_             = {};
    const uint32 budget = settings.voxels_per_tick;
    uint32 consumed     = 0;

    const auto waves_idle = [&] -> bool {
        return std::ranges::all_of(waves_, [](const wave& each) -> bool {
            return each.dimming.empty() && each.brightening.empty();
        });
    };

    while (!scans_.empty() && waves_idle() && consumed < budget) {
        scan& current = scans_.front();
        while (consumed < budget) {
            ++consumed;
            check_(grid, channel::sky, current.cursor);
            check_(grid, channel::block, current.cursor);

            ++current.cursor.x;
            if (current.cursor.x > current.high.x) {
                current.cursor.x = current.low.x;
                ++current.cursor.y;
            }
            if (current.cursor.y > current.high.y) {
                current.cursor.y = current.low.y;
                ++current.cursor.z;
            }
            if (current.cursor.z > current.high.z) {
                break;
            }
        }
        if (current.cursor.z > current.high.z) {
            scans_.pop_front();
        }
    }

    for (const channel lit : {channel::sky, channel::block}) {
        dim_(grid, lit, consumed, budget);
        brighten_(grid, lit, consumed, budget);
    }

    settle_touched_();
    return consumed;
}

}  // namespace vw::ecs
