export module vw.game:drops.chest;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import :items;

// см. docs/ENGINE.md#сундук
export namespace vw::game {

class chest_system;

struct chest_component final {
    static constexpr std::size_t slots = 8;

    [[nodiscard]] auto get_contents() const -> std::span<const std::optional<item>> {
        return contents_;
    }

    [[nodiscard]] auto is_open() const -> bool {
        return opened_;
    }

private:
    friend class chest_system;

    std::array<std::optional<item>, slots> contents_{};
    std::string kind_;
    uint32 tier_ = 1;
    bool opened_ = false;
    bool rolled_ = false;
};

struct tick_chest_open final {
    ecs::entity opener;
    ecs::entity chest;
};

struct chest_tuning final {
    std::string_view lid_open_parameter = "open";
};

class chest_system final {
public:
    static constexpr std::string_view system_name = "chests";

    chest_system(ecs::world& w, asset::asset_storage& assets);

    auto update(float32 delta_time) -> void;

    auto make_chest(
        ecs::entity chest, std::string_view prefab, uint32 tier = 1, std::string_view kind = {}
    ) -> void;
    auto open(ecs::entity opener, ecs::entity chest) -> bool;
    auto close(ecs::entity chest) -> void;
    auto take(ecs::entity taker, ecs::entity chest, std::size_t index, std::optional<std::size_t> into = std::nullopt)
        -> uint32;
    auto store(
        ecs::entity giver, std::size_t bag_index, ecs::entity chest, std::optional<std::size_t> into = std::nullopt
    ) -> uint32;
    auto store(ecs::entity giver, item_slot slot, ecs::entity chest, std::optional<std::size_t> into = std::nullopt)
        -> uint32;
    auto shift(ecs::entity chest, std::size_t from, std::size_t to) -> bool;
    auto take_out(ecs::entity chest, std::size_t index) -> std::optional<item>;

    [[nodiscard]] auto tuning() -> chest_tuning& {
        return tuning_;
    }

private:
    auto fill_(chest_component& chest, ecs::entity opener) -> void;
    auto spill_broken_() -> void;
    auto show_lid_(ecs::entity chest, bool open) -> void;
    [[nodiscard]] auto room_in_(const chest_component& chest, const item& thing) const -> uint32;
    auto put_(chest_component& chest, const item& thing, std::optional<std::size_t> into) -> uint32;

    ecs::world* world_;
    asset::asset_storage* assets_;
    chest_tuning tuning_;
    ecs::tick_event_cursor use_cursor_;
};

}  // namespace vw::game
