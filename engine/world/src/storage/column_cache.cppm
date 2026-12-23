export module vw.world:storage.column_cache;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

struct cached_chunk {
    int32 y = 0;
    ::vw::content::encoded_chunk chunk{};
};

struct column_cache_stats {
    uint64 hits    = 0;
    uint64 misses  = 0;
    uint64 bytes   = 0;
    uint64 columns = 0;
};

class column_cache {
public:
    static constexpr uint64 default_limit = 48ULL * 1024ULL * 1024ULL;

    explicit column_cache(uint64 byte_limit = default_limit);

    auto put(vec2i coord, std::vector<cached_chunk> chunks) -> void;
    [[nodiscard]] auto find(vec2i coord) -> std::optional<std::vector<cached_chunk>>;
    [[nodiscard]] auto stats() const -> column_cache_stats;

private:
    struct entry {
        std::vector<cached_chunk> chunks;
        uint64 bytes = 0;
        uint64 used  = 0;
    };

    auto trim_() -> void;

    uint64 limit_;
    mutable std::mutex mutex_;
    std::unordered_map<vec2i, entry> entries_;
    uint64 clock_ = 0;
    column_cache_stats stats_;
};

}  // namespace vw::ecs
