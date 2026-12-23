export module vw.game:drops.chest;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :items;

export namespace vw::game {

class chest_system;

struct chest_component final {
    using written_by = chest_system;

    static constexpr std::size_t slots = 8;

    std::array<std::optional<item>, slots> contents{};
    std::string kind;
    uint32 tier = 1;
    bool opened = false;
    bool rolled = false;
    std::optional<uint64> loot_seed{};
};

inline constexpr std::string_view chest_state_tag = "chest";
inline constexpr uint16 chest_state_version       = 1;

[[nodiscard]] auto encode_chest_state(const chest_component& chest) -> std::vector<uint8>;
[[nodiscard]] auto decode_chest_state(
    std::span<const uint8> bytes, uint16 version, chest_component& chest
) -> bool;
auto register_chest_state(ecs::fixture_state_codecs& codecs) -> void;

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

    chest_system(ecs::world& w, ::vw::content::asset_storage& assets);

    auto update(float32 delta_time) -> void;

    auto make_chest(
        ecs::entity chest, std::string_view prefab, uint32 tier = 1, std::string_view kind = {}
    ) -> void;
    auto open(ecs::entity opener, ecs::entity chest) -> bool;
    auto close(ecs::entity chest) -> void;
    auto take(
        ecs::entity taker,
        ecs::entity chest,
        std::size_t index,
        std::optional<std::size_t> into = std::nullopt
    ) -> uint32;
    auto store(
        ecs::entity giver,
        std::size_t bag_index,
        ecs::entity chest,
        std::optional<std::size_t> into = std::nullopt
    ) -> uint32;
    auto store(
        ecs::entity giver,
        item_slot slot,
        ecs::entity chest,
        std::optional<std::size_t> into = std::nullopt
    ) -> uint32;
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
    ::vw::content::asset_storage* assets_;
    chest_tuning tuning_;
    ecs::tick_event_cursor use_cursor_;
};

}  // namespace vw::game
