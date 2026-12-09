export module vw.world:light.seeds;

import std;

import vw.core;
import :ecs.entity;
import :light.column;

export namespace vw::ecs {

class light_seeds {
public:
    auto place(entity owner, std::optional<light_seed> seed) -> void;

    [[nodiscard]] auto level_at(vec3i voxel) const -> uint8;
    auto collect(vec2i column, vec3i origin, std::vector<light_seed>& out) const -> void;
    [[nodiscard]] auto serial(vec2i column) const -> uint64;
    auto take_changes(std::vector<vec3i>& out) -> void;

    [[nodiscard]] auto size() const -> uint32 {
        return static_cast<uint32>(by_owner_.size());
    }

private:
    struct entry {
        entity owner;
        light_seed seed;
    };

    struct owner_hash {
        [[nodiscard]] auto operator()(
            entity owner
        ) const noexcept -> std::size_t {
            return std::hash<uint64>{}((uint64{owner.generation} << 32U) | owner.index);
        }
    };

    auto drop_(entity owner, const light_seed& seed) -> void;
    auto bump_(vec2i column) -> void;

    std::unordered_map<entity, light_seed, owner_hash> by_owner_;
    std::unordered_map<vec2i, std::vector<entry>> by_column_;
    std::unordered_map<vec2i, uint64> serials_;
    std::vector<vec3i> changed_;
    uint64 next_serial_ = 1;
};

[[nodiscard]] auto light_seed_column(vec3i voxel) -> vec2i;

}  // namespace vw::ecs
