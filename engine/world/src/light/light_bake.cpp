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
    uint8 level, int32 step
) -> uint8 {
    return light_column::carried(level, step == step_down);
}

}  // namespace

auto bake_sky_stacks(
    const std::array<std::vector<model_view>, 9>& stacks, sky_bake_scratch& space
) -> std::vector<light_field> {
    light_column::neighbourhood around{};
    for (int32 dz = -1; dz <= 1; ++dz) {
        for (int32 dx = -1; dx <= 1; ++dx) {
            const auto slot  = static_cast<std::size_t>(((dz + 1) * 3) + (dx + 1));
            const auto& from = stacks[slot];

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

    light_column light{around, std::move(space.flood)};

    const auto& middle = stacks[4];
    std::vector<light_field> fields;
    fields.reserve(middle.size());
    for (std::size_t i = 0; i < middle.size(); ++i) {
        const int32 y_base = static_cast<int32>(i) * side;
        fields.push_back(middle[i].valid() ? light.bake(y_base) : light_field{});
    }
    space.flood = std::move(light).release();
    return fields;
}

light_baker::light_baker(
    task_executor& jobs
)
    : jobs_(jobs, [this](uint32, bake_job& job) { bake_(job); }, concurrent_bakes) {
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

    light_bake_result result;
    result.coord      = job.coord;
    result.bottom     = job.bottom;
    result.revisions  = std::move(job.revisions);
    result.neighbours = std::move(job.neighbours);
    result.fields     = bake_sky_stacks(job.stacks, space);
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
    dimming_.clear();
    brightening_.clear();
    touched_.clear();
    cached_ = {};
}

auto light_relight::backlog() const -> uint32 {
    return static_cast<uint32>(scans_.size() + dimming_.size() + brightening_.size());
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
            cached_.voxels = volume->read_voxels();
            cached_.field  = volume->light();
        }
    } else if (const auto levels = grid.column_levels({chunk.x, chunk.z}); !levels.empty()) {
        cached_.loaded    = true;
        cached_.above_top = chunk.y > levels.back();
    }
    return cached_;
}

auto light_relight::level_(
    world_grid& grid, vec3i voxel
) -> std::optional<uint8> {
    const place& at = place_of_(grid, voxel);
    if (!at.loaded) {
        return std::nullopt;
    }
    if (at.field == nullptr) {
        return at.above_top ? std::optional{open_sky} : std::nullopt;
    }
    return at.field->level_at(local_of(voxel));
}

auto light_relight::voxel_(
    world_grid& grid, vec3i at
) -> voxel {
    const place& found = place_of_(grid, at);
    return found.voxels.valid() ? found.voxels.voxel_at(local_of(at)) : voxel{};
}

auto light_relight::put_(
    world_grid& grid, vec3i voxel, uint8 level
) -> void {
    auto* field = place_of_(grid, voxel).field;
    if (field == nullptr) {
        return;
    }
    if (field->is_uniform() || touched_.empty() || touched_.back() != field) {
        touched_.push_back(field);
    }
    field->set(local_of(voxel), level);
}

auto light_relight::check_(
    world_grid& grid, vec3i at
) -> void {
    const auto stored = level_(grid, at);
    if (!stored) {
        return;
    }

    if (!voxel_(grid, at).is_empty()) {
        if (*stored > 0) {
            put_(grid, at, 0);
            dimming_.push_back({.at = at, .level = *stored});
        }
        return;
    }

    uint8 wanted = 0;
    for (int32 step = 0; step < 6; ++step) {
        const vec3i from = at - steps[static_cast<std::size_t>(step)];
        if (const auto there = level_(grid, from)) {
            wanted = std::max(wanted, carried(*there, step));
        }
    }

    if (wanted > *stored) {
        put_(grid, at, wanted);
        brightening_.push_back(at);
    } else if (wanted < *stored) {
        put_(grid, at, 0);
        dimming_.push_back({.at = at, .level = *stored});
    }
}

auto light_relight::dim_(
    world_grid& grid, uint32& consumed, uint32 budget
) -> void {
    while (!dimming_.empty() && consumed < budget) {
        ++consumed;
        const dimming gone = dimming_.front();
        dimming_.pop_front();

        for (int32 step = 0; step < 6; ++step) {
            const vec3i next  = gone.at + steps[static_cast<std::size_t>(step)];
            const auto stored = level_(grid, next);
            if (!stored || *stored == 0) {
                continue;
            }

            if (!voxel_(grid, next).is_empty()) {
                brightening_.push_back(next);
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
}

auto light_relight::brighten_(
    world_grid& grid, uint32& consumed, uint32 budget
) -> void {
    if (!dimming_.empty()) {
        return;
    }
    while (!brightening_.empty() && consumed < budget) {
        ++consumed;
        const vec3i from = brightening_.front();
        brightening_.pop_front();

        const auto level = level_(grid, from);
        if (!level || *level == 0) {
            continue;
        }

        for (int32 step = 0; step < 6; ++step) {
            const vec3i next  = from + steps[static_cast<std::size_t>(step)];
            const uint8 child = carried(*level, step);
            if (child == 0) {
                continue;
            }
            const auto stored = level_(grid, next);
            if (!stored || child <= *stored || !voxel_(grid, next).is_empty()) {
                continue;
            }

            put_(grid, next, child);
            brightening_.push_back(next);
        }
    }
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
    world_grid& grid, const light_settings& settings
) -> uint32 {
    cached_             = {};
    const uint32 budget = settings.voxels_per_tick;
    uint32 consumed     = 0;

    while (!scans_.empty() && dimming_.empty() && brightening_.empty() && consumed < budget) {
        scan& current = scans_.front();
        while (consumed < budget) {
            ++consumed;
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

    dim_(grid, consumed, budget);
    brighten_(grid, consumed, budget);

    settle_touched_();
    return consumed;
}

}  // namespace vw::ecs
