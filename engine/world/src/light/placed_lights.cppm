export module vw.world:light.placed_lights;

import std;

import vw.core;
import :ecs.entity;

export namespace vw::ecs {

struct placed_light {
    vec3i at{};
    uint8 level = 0;
};

class placed_lights {
public:
    auto place(entity owner, std::optional<placed_light> light) -> void;

    auto collect(vec2i column, std::vector<placed_light>& out) const -> void;

    [[nodiscard]] auto size() const -> uint32 {
        return static_cast<uint32>(by_owner_.size());
    }

private:
    struct entry {
        entity owner;
        placed_light light;
    };

    struct owner_hash {
        [[nodiscard]] auto operator()(
            entity owner
        ) const noexcept -> std::size_t {
            return std::hash<uint64>{}((uint64{owner.generation} << 32U) | owner.index);
        }
    };

    auto drop_(entity owner, const placed_light& light) -> void;

    std::unordered_map<entity, placed_light, owner_hash> by_owner_;
    std::unordered_map<vec2i, std::vector<entry>> by_column_;
};

[[nodiscard]] auto placed_light_column(vec3i voxel) -> vec2i;

}  // namespace vw::ecs
