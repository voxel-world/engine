export module vw.world:grid.chunk_storage;

import std;

import vw.core;
import vw.world.content;
import :grid.chunk;
import :grid.coord_map;

export namespace vw::ecs {

class chunk_storage final {
public:
    chunk_storage()                                        = default;
    chunk_storage(const chunk_storage&)                    = delete;
    auto operator=(const chunk_storage&) -> chunk_storage& = delete;
    chunk_storage(chunk_storage&&)                         = delete;
    auto operator=(chunk_storage&&) -> chunk_storage&      = delete;

    [[nodiscard]] auto find(
        vec3i coord
    ) const -> const chunk* {
        const auto* index = index_.find(coord);
        return index != nullptr ? entries_[*index].held.get() : nullptr;
    }

    [[nodiscard]] auto find(
        vec3i coord
    ) -> chunk* {
        const auto* index = index_.find(coord);
        return index != nullptr ? entries_[*index].held.get() : nullptr;
    }

    auto insert(
        vec3i coord, std::unique_ptr<chunk> held
    ) -> std::pair<chunk*, bool> {
        if (auto* existing = find(coord)) {
            return {existing, false};
        }
        if (held == nullptr) {
            return {nullptr, false};
        }
        if (entries_.size() >= std::numeric_limits<uint32>::max()) {
            std::terminate();
        }
        if (entries_.size() == entries_.capacity()) {
            entries_.reserve(std::max(std::size_t{16}, entries_.capacity() * 2));
        }
        const uint32 index            = static_cast<uint32>(entries_.size());
        const auto [stored, inserted] = index_.try_emplace(coord);
        if (!inserted) {
            std::terminate();
        }
        *stored = index;
        entries_.push_back({.coord = coord, .held = std::move(held)});
        return {entries_.back().held.get(), true};
    }

    auto erase(
        vec3i coord
    ) -> bool {
        return take(coord) != nullptr;
    }

    auto take(
        vec3i coord
    ) -> std::unique_ptr<chunk> {
        const auto* found = index_.find(coord);
        if (found == nullptr) {
            return nullptr;
        }
        const uint32 index = *found;
        auto removed       = std::move(entries_[index].held);
        index_.erase(coord);
        if (index + 1 != entries_.size()) {
            entries_[index]                     = std::move(entries_.back());
            *index_.find(entries_[index].coord) = index;
        }
        entries_.pop_back();
        return removed;
    }

    [[nodiscard]] auto size() const -> uint32 {
        return static_cast<uint32>(entries_.size());
    }

    template <typename F>
    auto for_each(
        F&& each
    ) const -> void {
        for (const auto& entry : entries_) {
            each(entry.coord, std::as_const(*entry.held));
        }
    }

private:
    struct entry {
        vec3i coord;
        std::unique_ptr<chunk> held;
    };

    coord_map<vec3i, uint32> index_;
    std::vector<entry> entries_;
};

}  // namespace vw::ecs
