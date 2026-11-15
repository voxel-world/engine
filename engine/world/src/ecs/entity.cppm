export module vw.world:ecs.entity;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

struct entity final {
    static constexpr uint32 invalid_index = std::numeric_limits<uint32>::max();

    uint32 index      = invalid_index;
    uint32 generation = 0;

    [[nodiscard]] auto operator==(
        const entity& rhs
    ) const -> bool {
        return index == rhs.index && generation == rhs.generation;
    }

    [[nodiscard]] auto operator!=(
        const entity& rhs
    ) const -> bool {
        return !(*this == rhs);
    }

    [[nodiscard]] auto operator<(
        const entity& rhs
    ) const -> bool {
        return index != rhs.index ? index < rhs.index : generation < rhs.generation;
    }

    [[nodiscard]] auto is_valid() const -> bool {
        return index != invalid_index;
    }
};

inline constexpr entity invalid_entity = entity{};

class entity_pool final {
public:
    static constexpr uint32 default_capacity = 1024;

    explicit entity_pool(uint32 capacity = default_capacity);

    [[nodiscard]] auto create() -> entity;
    [[nodiscard]] auto batch_create(uint32 count) -> std::vector<entity>;
    [[nodiscard]] auto has(
        entity e
    ) const -> bool {
        return e.index < identities_.size() && identities_[e.index] == e.generation;
    }
    [[nodiscard]] auto exists(entity e) const -> bool;
    [[nodiscard]] auto dormant(entity e) const -> bool;
    auto deactivate(entity e) -> void;
    auto reactivate(entity e) -> void;

    auto destroy(entity e) -> void;
    auto batch_destroy(const std::vector<entity>& entities) -> void;

    [[nodiscard]] auto alive_entities() const -> std::vector<entity>;

private:
    static constexpr uint64 dormant_state = uint64{1} << 32U;
    static constexpr uint64 free_state    = uint64{2} << 32U;
    std::vector<uint64> identities_;
    std::vector<uint32> free_indices_;
};

}  // namespace vw::ecs

export template <>
struct std::hash<vw::ecs::entity> {
    auto operator()(
        const vw::ecs::entity& ent
    ) const noexcept -> std::size_t {
        return std::hash<std::size_t>()(ent.index) ^
            (std::hash<std::size_t>()(ent.generation) << 1);
    }
};
