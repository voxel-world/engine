module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::decode_chunk;
using ::vw::content::tile_of_chunk;

namespace {

constexpr log::log_category lc_reader{"column_reader"};

}  // namespace

auto decode_stored_chunk(
    const ::vw::content::column_data& column, vec3i chunk, int32 world_units_per_voxel
) -> std::expected<std::optional<terrain_chunk_draft>, ::vw::content::store_error> {
    const auto stored = column.find(chunk.y);
    if (!stored) {
        return std::optional<terrain_chunk_draft>{};
    }
    auto decoded = decode_chunk(*stored, world_units_per_voxel);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    return std::optional<terrain_chunk_draft>{terrain_chunk_draft{
        .coord    = chunk,
        .voxels   = std::move(decoded->voxels),
        .cover    = std::move(decoded->cover),
        .sky      = std::move(decoded->sky),
        .fixtures = std::move(decoded->fixtures),
    }};
}

column_reader::column_reader(
    std::shared_ptr<::vw::content::world_store> store,
    task_executor& jobs,
    int32 world_units_per_voxel
)
    : store_{std::move(store)}
    , units_{world_units_per_voxel}
    , jobs_{jobs, [this](uint32, const column_request& wanted) { read_(wanted); }} {}

column_reader::~column_reader() {
    {
        const std::scoped_lock lock{gate_->mutex};
        gate_->open = false;
    }
    jobs_.close();
    jobs_.wait();
}

auto column_reader::request(
    vec2i column, const ::vw::content::level_set& levels
) -> uint32 {
    column_request wanted{.column = column, .levels = {}};
    {
        const std::scoped_lock lock{mutex_};
        levels.for_each([&](int32 level) {
            if (pending_.insert({column.x, level, column.y}).second) {
                wanted.levels.set(level);
            }
        });
    }
    const auto count = static_cast<uint32>(wanted.levels.count());
    if (count == 0 || jobs_.submit(wanted)) {
        return count;
    }
    const std::scoped_lock lock{mutex_};
    wanted.levels.for_each([&](int32 level) { pending_.erase({column.x, level, column.y}); });
    return 0;
}

auto column_reader::wait_idle() -> void {
    for (;;) {
        jobs_.wait();
        const std::scoped_lock lock{mutex_};
        if (pending_.size() == completed_.size()) {
            return;
        }
        bool parked = true;
        for (const vec3i chunk : pending_) {
            if (std::ranges::none_of(completed_, [&](const chunk_arrival& done) {
                    return done.coord == chunk;
                })) {
                parked = parked && store_->is_held(tile_of_chunk(chunk));
            }
        }
        if (parked) {
            return;
        }
    }
}

auto column_reader::try_pop() -> std::optional<chunk_arrival> {
    const std::scoped_lock lock{mutex_};
    if (completed_.empty()) {
        return std::nullopt;
    }
    auto arrival = std::move(completed_.front());
    completed_.pop_front();
    pending_.erase(arrival.coord);
    return arrival;
}

auto column_reader::is_pending(
    vec3i chunk
) const -> bool {
    const std::scoped_lock lock{mutex_};
    return pending_.contains(chunk);
}

auto column_reader::pending_count() const -> uint32 {
    const std::scoped_lock lock{mutex_};
    return static_cast<uint32>(pending_.size());
}

auto column_reader::stats() const -> column_reader_stats {
    const std::scoped_lock lock{mutex_};
    auto copy    = stats_;
    copy.pending = static_cast<uint32>(pending_.size());
    return copy;
}

auto column_reader::finish_(
    std::vector<chunk_arrival> arrivals
) -> void {
    const std::scoped_lock lock{mutex_};
    for (auto& arrival : arrivals) {
        if (arrival.failed) {
            ++stats_.failures;
        } else if (arrival.chunk) {
            ++stats_.chunks_read;
        } else {
            ++stats_.known_air;
        }
        completed_.push_back(std::move(arrival));
    }
}

auto column_reader::read_(
    const column_request& wanted
) -> void {
    const auto tile = ::vw::content::tile_of_column(wanted.column);
    if (store_->defer_while_held(tile, [this, gate = gate_, wanted] {
            const std::scoped_lock lock{gate->mutex};
            if (gate->open) {
                static_cast<void>(jobs_.submit(wanted));
            }
        })) {
        const std::scoped_lock lock{mutex_};
        ++stats_.deferred;
        return;
    }

    const auto started = std::chrono::steady_clock::now();
    const auto stored  = store_->load_column(wanted.column);
    if (!stored) {
        log::error(
            lc_reader,
            "column {}.{} cannot be read: {}",
            wanted.column.x,
            wanted.column.y,
            ::vw::content::describe(stored.error())
        );
    }
    std::vector<chunk_arrival> arrivals;
    arrivals.reserve(static_cast<std::size_t>(wanted.levels.count()));
    wanted.levels.for_each([&](int32 level) {
        const vec3i chunk{wanted.column.x, level, wanted.column.y};
        chunk_arrival arrival{.coord = chunk, .chunk = std::nullopt, .failed = !stored};
        if (stored && *stored) {
            auto decoded = decode_stored_chunk(**stored, chunk, units_);
            if (decoded) {
                arrival.chunk = std::move(*decoded);
            } else {
                arrival.failed = true;
                log::error(
                    lc_reader,
                    "chunk {} {} {} is damaged: {}",
                    chunk.x,
                    chunk.y,
                    chunk.z,
                    ::vw::content::describe(decoded.error())
                );
            }
        }
        arrivals.push_back(std::move(arrival));
    });
    {
        const std::scoped_lock lock{mutex_};
        ++stats_.columns_read;
        stats_.last_read_us =
            std::chrono::duration<float32, std::micro>(std::chrono::steady_clock::now() - started)
                .count();
    }
    finish_(std::move(arrivals));
}

}  // namespace vw::ecs
