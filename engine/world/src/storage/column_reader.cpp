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
    auto metadata = chunk_metadata::from_sections(std::move(decoded->other_sections));
    if (!metadata) {
        return std::unexpected(metadata.error());
    }
    return std::optional<terrain_chunk_draft>{terrain_chunk_draft{
        .coord    = chunk,
        .voxels   = std::move(decoded->voxels),
        .cover    = std::move(decoded->cover),
        .fixtures = std::move(decoded->fixtures),
        .metadata = std::move(*metadata),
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
    const column_request& wanted
) -> uint32 {
    column_request fresh{.column = wanted.column, .levels = {}, .tops = false};
    {
        const std::scoped_lock lock{mutex_};
        wanted.levels.for_each([&](int32 level) {
            if (pending_.insert({wanted.column.x, level, wanted.column.y}).second) {
                fresh.levels.set(level);
            }
        });
        fresh.tops = wanted.tops && pending_tops_.insert(wanted.column).second;
    }
    const auto count = static_cast<uint32>(fresh.levels.count()) + (fresh.tops ? 1U : 0U);
    if (count == 0 || jobs_.submit(fresh)) {
        return count;
    }
    const std::scoped_lock lock{mutex_};
    fresh.levels.for_each([&](int32 level) {
        pending_.erase({wanted.column.x, level, wanted.column.y});
    });
    if (fresh.tops) {
        pending_tops_.erase(wanted.column);
    }
    return 0;
}

auto column_reader::wait_idle() -> void {
    for (;;) {
        jobs_.wait();
        const std::scoped_lock lock{mutex_};
        if (pending_.size() == completed_.size() &&
            pending_tops_.size() == completed_tops_.size()) {
            return;
        }
        bool parked = true;
        for (const vec2i column : pending_tops_) {
            if (!std::ranges::contains(completed_tops_, column, &tops_arrival::column)) {
                parked = parked && store_->is_held(::vw::content::tile_of_column(column));
            }
        }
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

auto column_reader::try_pop_tops() -> std::optional<tops_arrival> {
    const std::scoped_lock lock{mutex_};
    if (completed_tops_.empty()) {
        return std::nullopt;
    }
    auto arrival = std::move(completed_tops_.front());
    completed_tops_.pop_front();
    pending_tops_.erase(arrival.column);
    return arrival;
}

auto column_reader::tops_pending(
    vec2i column
) const -> bool {
    const std::scoped_lock lock{mutex_};
    return pending_tops_.contains(column);
}

auto column_reader::is_pending(
    vec3i chunk
) const -> bool {
    const std::scoped_lock lock{mutex_};
    return pending_.contains(chunk);
}

auto column_reader::pending_count() const -> uint32 {
    const std::scoped_lock lock{mutex_};
    return static_cast<uint32>(pending_.size() + pending_tops_.size());
}

auto column_reader::stats() const -> column_reader_stats {
    const std::scoped_lock lock{mutex_};
    auto copy    = stats_;
    copy.pending = static_cast<uint32>(pending_.size() + pending_tops_.size());
    return copy;
}

auto column_reader::finish_(
    std::vector<chunk_arrival> arrivals, std::optional<tops_arrival> tops
) -> void {
    const std::scoped_lock lock{mutex_};
    if (tops) {
        completed_tops_.push_back(std::move(*tops));
    }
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
    std::optional<tops_arrival> tops;
    if (wanted.tops) {
        tops = tops_arrival{.column = wanted.column, .tops = nullptr};
        if (stored && !*stored) {
            tops->tops = open_tops();
        } else if (stored) {
            if (auto read = (*stored)->tops()) {
                tops->tops = std::make_shared<const ::vw::content::top_map>(std::move(*read));
            } else {
                log::error(
                    lc_reader,
                    "tops of column {}.{} are damaged: {}",
                    wanted.column.x,
                    wanted.column.y,
                    ::vw::content::describe(read.error())
                );
            }
        }
    }
    {
        const std::scoped_lock lock{mutex_};
        ++stats_.columns_read;
        stats_.last_read_us =
            std::chrono::duration<float32, std::micro>(std::chrono::steady_clock::now() - started)
                .count();
    }
    finish_(std::move(arrivals), std::move(tops));
}

}  // namespace vw::ecs
