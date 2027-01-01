export module vw.game.worldgen:dungeon_layout;

import std;
import vw.core;
import vw.world.content;

export namespace vw::game {

inline constexpr std::string_view dungeon_object = "dungeon";

enum class room_kind : uint8 { landing, junction, hall, treasury, heart };

struct dungeon_room {
    ::vw::content::plan_box bounds{};
    int32 floor    = 0;
    room_kind kind = room_kind::landing;

    [[nodiscard]] auto centre() const -> vec3i {
        return {
            std::midpoint(bounds.low.x, bounds.high.x),
            bounds.low.y,
            std::midpoint(bounds.low.z, bounds.high.z)
        };
    }

    auto operator==(const dungeon_room&) const -> bool = default;
};

struct dungeon_stairs {
    vec3i top{};
    vec3i bottom{};
    int32 floor               = 0;
    std::size_t first_passage = 0;
    std::size_t step_count    = 0;

    auto operator==(const dungeon_stairs&) const -> bool = default;
};

struct dungeon_layout {
    static constexpr int32 floor_drop     = 12;
    static constexpr int32 facade_height  = 8;
    static constexpr int32 hall_height    = 8;
    static constexpr int32 passage_height = 5;

    vec3i entrance{};
    vec3i heart{};
    int32 floors = 0;
    bool compact = false;
    std::vector<dungeon_room> rooms{};
    std::vector<::vw::content::plan_box> passages{};
    std::vector<dungeon_stairs> stairs{};
    std::vector<vec3i> route{};

    [[nodiscard]] auto floor_y(
        int32 floor
    ) const -> int32 {
        return heart.y + ((floors - 1 - floor) * floor_drop);
    }
    [[nodiscard]] auto is_step(
        std::size_t index
    ) const -> bool {
        return std::ranges::any_of(stairs, [index](const dungeon_stairs& run) {
            return index >= run.first_passage && index < run.first_passage + run.step_count;
        });
    }

    auto operator==(const dungeon_layout&) const -> bool = default;
};

struct dungeon_spec {
    static constexpr int32 lap_drop      = 4 * dungeon_layout::floor_drop;
    static constexpr int32 deepest_entry = dungeon_layout::floor_drop + 8 * lap_drop;

    int32 floors    = 2;
    int32 rooms     = 0;
    int32 descent   = dungeon_layout::floor_drop;
    int32 branching = 50;
    bool compact    = false;

    [[nodiscard]] auto half_pitch() const -> int32 {
        return compact ? 6 : 9;
    }
    [[nodiscard]] auto max_descent() const -> int32 {
        return compact ? 22 : 36;
    }
    [[nodiscard]] auto folded() const -> bool {
        return descent > max_descent();
    }
    [[nodiscard]] auto half_size() const -> vec2i;
    [[nodiscard]] auto entrance_offset(uint64 seed) const -> vec2i;
};

[[nodiscard]] auto dungeon_bounds(vec3i centre, dungeon_spec spec = {}) -> ::vw::content::plan_box;
[[nodiscard]] auto pack_dungeon(vec3i centre, uint64 seed, dungeon_spec spec)
    -> ::vw::content::placed_object;
[[nodiscard]] auto unpack_dungeon(const ::vw::content::placed_object& object)
    -> std::optional<dungeon_layout>;

}  // namespace vw::game
