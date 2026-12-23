module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

column_cache::column_cache(
    uint64 byte_limit
)
    : limit_{byte_limit} {}

auto column_cache::put(
    vec2i coord, std::vector<cached_chunk> chunks
) -> void {
    uint64 bytes = sizeof(entry);
    for (const auto& held : chunks) {
        bytes += sizeof(cached_chunk) + held.chunk.frame.size();
    }
    const std::scoped_lock lock{mutex_};
    if (const auto found = entries_.find(coord); found != entries_.end()) {
        stats_.bytes -= found->second.bytes;
        entries_.erase(found);
    }
    entries_[coord] = {.chunks = std::move(chunks), .bytes = bytes, .used = ++clock_};
    stats_.bytes += bytes;
    trim_();
    stats_.columns = entries_.size();
}

auto column_cache::find(
    vec2i coord
) -> std::optional<std::vector<cached_chunk>> {
    const std::scoped_lock lock{mutex_};
    const auto found = entries_.find(coord);
    if (found == entries_.end()) {
        ++stats_.misses;
        return std::nullopt;
    }
    ++stats_.hits;
    found->second.used = ++clock_;
    return found->second.chunks;
}

auto column_cache::stats() const -> column_cache_stats {
    const std::scoped_lock lock{mutex_};
    return stats_;
}

auto column_cache::trim_() -> void {
    while (stats_.bytes > limit_ && entries_.size() > 1) {
        auto oldest = std::ranges::min_element(entries_, {}, [](const auto& item) {
            return item.second.used;
        });
        stats_.bytes -= oldest->second.bytes;
        entries_.erase(oldest);
    }
}

}  // namespace vw::ecs
