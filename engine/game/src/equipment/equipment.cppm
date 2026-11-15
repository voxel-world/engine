export module vw.game:equipment;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::game {

class equipment_system;

enum class item_kind : uint8 {
    none,
    sword,
    shield,
    bow,
};

[[nodiscard]] auto held_prefab(item_kind kind) -> std::string_view;

enum class hand_side : uint8 {
    right,
    left,
};

inline constexpr std::string_view item_model_node = "root";
inline constexpr std::string_view arrow_prefab    = "p_arrow";

struct equipment_component final {
    using written_by = equipment_system;

    [[nodiscard]] auto get_item(
        hand_side hand
    ) const -> item_kind {
        return kinds[std::to_underlying(hand)];
    }

    [[nodiscard]] auto get_item_entity(
        hand_side hand
    ) const -> ecs::entity {
        return items[std::to_underlying(hand)];
    }

    [[nodiscard]] auto holds(
        item_kind kind
    ) const -> bool {
        return kind != item_kind::none && (kinds[0] == kind || kinds[1] == kind);
    }

    [[nodiscard]] auto has_weapon() const -> bool {
        return holds(item_kind::sword);
    }

    [[nodiscard]] auto has_shield() const -> bool {
        return holds(item_kind::shield);
    }

    [[nodiscard]] auto has_bow() const -> bool {
        return holds(item_kind::bow);
    }

    std::array<ecs::entity, 2> items{};
    std::array<item_kind, 2> kinds{item_kind::none, item_kind::none};
};

class equipment_system final {
public:
    static constexpr std::string_view system_name = "equipment";

    equipment_system(ecs::world& w, ::vw::content::asset_storage& assets);

    auto update(float32 delta_time) -> void;

    auto hold(ecs::entity fighter, item_kind kind) -> bool;
    auto put_away(ecs::entity fighter) -> void;

    [[nodiscard]] auto attach(
        ecs::entity part, std::string_view socket, std::string_view prefab
    ) const -> ecs::entity;
    auto detach(ecs::entity part, std::string_view socket, ecs::entity item) const -> void;

private:
    ecs::world* world_;
    ::vw::content::asset_storage* assets_;
};

}  // namespace vw::game
