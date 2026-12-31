export module vw.game.worldgen:dungeon_layout;

import std;
import vw.core;
import vw.world.content;

export namespace vw::game {

inline constexpr std::string_view dungeon_object      = "dungeon";
inline constexpr std::string_view dungeon_site_object = "dungeon_site";

enum class room_kind : uint8 { landing, junction, hall, treasury, heart };

struct dungeon_room {
    ::vw::content::plan_box bounds{};
    int32 floor    = 0;
    room_kind kind = room_kind::landing;

    auto operator==(const dungeon_room&) const -> bool = default;
};

struct dungeon_layout {
    static constexpr int32 floor_drop    = 12;
    static constexpr int32 half_width    = 40;
    static constexpr int32 half_length   = 36;
    static constexpr int32 facade_height = 8;

    vec3i entrance{};
    vec3i heart{};
    std::vector<dungeon_room> rooms{};
    std::vector<::vw::content::plan_box> passages{};

    auto operator==(const dungeon_layout&) const -> bool = default;
};

[[nodiscard]] auto dungeon_bounds(vec3i centre) -> ::vw::content::plan_box;
[[nodiscard]] auto unpack_dungeon(const ::vw::content::placed_object& object)
    -> std::optional<dungeon_layout>;

}  // namespace vw::game
