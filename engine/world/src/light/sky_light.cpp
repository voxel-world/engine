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
constexpr int32 skirt_pages = (sky_light_column::apron + page - 1) / page;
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
    uint8 level, int32 step
) -> uint8 {
    if (step == step_down && level == open_sky) {
        return open_sky;
    }
    return level > 0 ? static_cast<uint8>(level - 1) : uint8{0};
}

}  // namespace

sky_light_baker::sky_light_baker(
    task_executor& jobs
)
    : jobs_(jobs, [this](uint32 worker, bake_job& job) { bake_(worker, job); }) {
    const uint32 workers = jobs.get_stats().workers;
    scratch_.reserve(workers);
    for (uint32 worker = 0; worker < workers; ++worker) {
        scratch_.push_back(std::make_unique<worker_scratch>());
    }
}

sky_light_baker::~sky_light_baker() {
    close();
}

auto sky_light_baker::close() -> void {
    jobs_.close();
}

auto sky_light_baker::wait() -> void {
    jobs_.wait();
}

auto sky_light_baker::request(
    sky_bake_request job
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
                .coord      = coord,
                .bottom     = job.bottom,
                .stacks     = std::move(job.stacks),
                .revisions  = std::move(job.revisions),
                .neighbours = std::move(job.neighbours),
            }
        )) {
        std::scoped_lock lock(completed_mutex_);
        pending_.erase(coord);
        return false;
    }
    held_[coord] = std::move(held);
    return true;
}

auto sky_light_baker::try_pop() -> std::optional<sky_bake_result> {
    std::scoped_lock lock(completed_mutex_);
    if (completed_.empty()) {
        return std::nullopt;
    }
    sky_bake_result result = std::move(completed_.front());
    completed_.pop();
    pending_.erase(result.coord);
    held_.erase(result.coord);
    return result;
}

auto sky_light_baker::is_pending(
    vec2i coord
) const -> bool {
    std::scoped_lock lock(completed_mutex_);
    return pending_.contains(coord);
}

auto sky_light_baker::pending_count() const -> uint32 {
    std::scoped_lock lock(completed_mutex_);
    return static_cast<uint32>(pending_.size());
}

auto sky_light_baker::latency() const -> std::pair<float32, float32> {
    std::scoped_lock lock(stats_mutex_);
    const auto summary = latency_.summarize();
    return {summary.p50_us, summary.p99_us};
}

auto sky_light_baker::bake_(
    uint32 worker, bake_job& job
) -> void {
    const auto started    = std::chrono::steady_clock::now();
    worker_scratch& space = *scratch_[worker];

    sky_light_column::neighbourhood around{};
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

    sky_light_column light{around, std::move(space.flood)};

    sky_bake_result result;
    result.coord      = job.coord;
    result.bottom     = job.bottom;
    result.revisions  = std::move(job.revisions);
    result.neighbours = std::move(job.neighbours);

    const auto& middle = job.stacks[4];
    result.fields.reserve(middle.size());
    for (std::size_t i = 0; i < middle.size(); ++i) {
        result.fields.push_back(
            middle[i].valid() ? light.bake(static_cast<int32>(i) * side) : light_field{}
        );
    }

    space.flood = std::move(light).release();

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

auto sky_relight::note_cell(
    vec3i voxel
) -> void {
    scans_.push_back({
        .low    = voxel - vec3i{1, 1, 1},
        .high   = voxel + vec3i{1, 1, 1},
        .cursor = voxel - vec3i{1, 1, 1},
    });
}

auto sky_relight::clear() -> void {
    scans_.clear();
    dimming_.clear();
    brightening_.clear();
    touched_.clear();
    cached_ = {};
}

auto sky_relight::backlog() const -> uint32 {
    return static_cast<uint32>(scans_.size() + dimming_.size() + brightening_.size());
}

auto sky_relight::place_of_(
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
        cached_.voxels     = volume ? volume->read_voxels() : model_view{};
        cached_.sky        = volume ? volume->sky() : nullptr;
    } else if (const auto levels = grid.column_levels({chunk.x, chunk.z}); !levels.empty()) {
        cached_.loaded    = true;
        cached_.above_top = chunk.y > levels.back();
    }
    return cached_;
}

auto sky_relight::level_(
    world_grid& grid, vec3i voxel
) -> std::optional<uint8> {
    const place& at = place_of_(grid, voxel);
    if (!at.loaded) {
        return std::nullopt;
    }
    if (at.sky == nullptr) {
        return at.above_top ? std::optional<uint8>{open_sky} : std::nullopt;
    }
    return at.sky->level_at(local_of(voxel));
}

auto sky_relight::solid_(
    world_grid& grid, vec3i voxel
) -> bool {
    const place& at = place_of_(grid, voxel);
    return at.voxels.valid() && !at.voxels.voxel_at(local_of(voxel)).is_empty();
}

auto sky_relight::put_(
    world_grid& grid, vec3i voxel, uint8 level
) -> void {
    const place& at = place_of_(grid, voxel);
    if (at.sky == nullptr) {
        return;
    }
    if (at.sky->is_uniform() || touched_.empty() || touched_.back() != at.sky) {
        touched_.push_back(at.sky);
    }
    at.sky->set(local_of(voxel), level);
}

auto sky_relight::check_(
    world_grid& grid, vec3i voxel
) -> void {
    const auto stored = level_(grid, voxel);
    if (!stored) {
        return;
    }

    if (solid_(grid, voxel)) {
        if (*stored > 0) {
            put_(grid, voxel, 0);
            dimming_.push_back({.at = voxel, .level = *stored});
        }
        return;
    }

    uint8 wanted = 0;
    for (int32 step = 0; step < 6; ++step) {
        const vec3i from = voxel - steps[static_cast<std::size_t>(step)];
        if (const auto there = level_(grid, from)) {
            wanted = std::max(wanted, carried(*there, step));
        }
    }

    if (wanted > *stored) {
        put_(grid, voxel, wanted);
        brightening_.push_back(voxel);
    } else if (wanted < *stored) {
        put_(grid, voxel, 0);
        dimming_.push_back({.at = voxel, .level = *stored});
    }
}

auto sky_relight::settle_touched_() -> void {
    std::ranges::sort(touched_);
    const auto [first, last] = std::ranges::unique(touched_);
    touched_.erase(first, last);
    for (light_field* field : touched_) {
        field->settle();
    }
    touched_.clear();
}

auto sky_relight::run(
    world_grid& grid, const sky_light_settings& settings
) -> uint32 {
    cached_         = {};
    uint32 budget   = settings.voxels_per_tick;
    uint32 consumed = 0;

    const auto spend = [&] -> bool {
        if (consumed >= budget) {
            return false;
        }
        ++consumed;
        return true;
    };

    while (!scans_.empty() && dimming_.empty() && brightening_.empty() && consumed < budget) {
        scan& current = scans_.front();
        while (spend()) {
            check_(grid, current.cursor);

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

    while (!dimming_.empty() && spend()) {
        const dimming gone = dimming_.front();
        dimming_.pop_front();

        for (int32 step = 0; step < 6; ++step) {
            const vec3i next  = gone.at + steps[static_cast<std::size_t>(step)];
            const auto stored = level_(grid, next);
            if (!stored || *stored == 0) {
                continue;
            }

            const bool fed = *stored < gone.level ||
                (step == step_down && gone.level == open_sky && *stored == open_sky);
            if (fed) {
                put_(grid, next, 0);
                dimming_.push_back({.at = next, .level = *stored});
            } else {
                brightening_.push_back(next);
            }
        }
    }

    if (dimming_.empty()) {
        while (!brightening_.empty() && spend()) {
            const vec3i lit = brightening_.front();
            brightening_.pop_front();

            const auto level = level_(grid, lit);
            if (!level || *level <= 1) {
                continue;
            }

            for (int32 step = 0; step < 6; ++step) {
                const vec3i next  = lit + steps[static_cast<std::size_t>(step)];
                const auto stored = level_(grid, next);
                if (!stored || solid_(grid, next)) {
                    continue;
                }

                const uint8 wanted = carried(*level, step);
                if (wanted > *stored) {
                    put_(grid, next, wanted);
                    brightening_.push_back(next);
                }
            }
        }
    }

    settle_touched_();
    return consumed;
}

}  // namespace vw::ecs
