export module vw.game.worldgen:caves;
import :params;
import :noise;
import :relief;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::game {

inline constexpr std::string_view cave_object = "cave_network";

struct cave_section {
    int32 width  = 0;
    int32 height = 0;
};

struct cave_room {
    vec3i floor{};
    int32 radius = 0;
    int32 height = 0;

    auto operator==(const cave_room&) const -> bool = default;
};

struct cave_passage {
    static constexpr int32 open_sky = -1;

    int32 from   = open_sky;
    int32 to     = 0;
    int32 radius = 0;
    int32 height = 0;
    std::vector<vec3i> path{};

    auto operator==(const cave_passage&) const -> bool = default;
};

// см. docs/architecture/world.md#пещеры
struct cave_network {
    static constexpr cave_section passable{.width = 3, .height = 4};
    static constexpr int32 least_radius    = 4;
    static constexpr int32 least_height    = 8;
    static constexpr float32 room_swell    = 0.45F;
    static constexpr float32 passage_swell = 0.6F;
    static constexpr int32 room_dip        = 2;
    static constexpr float32 steepest      = 0.55F;

    std::vector<cave_room> rooms{};
    std::vector<cave_passage> passages{};

    [[nodiscard]] auto bounds() const -> ::vw::content::plan_box;
    [[nodiscard]] auto linked_to_sky() const -> bool;

    auto operator==(const cave_network&) const -> bool = default;
};

[[nodiscard]] auto pack_network(const cave_network& network, uint64 seed)
    -> ::vw::content::placed_object;
[[nodiscard]] auto unpack_network(const ::vw::content::placed_object& object)
    -> std::optional<cave_network>;

class cave_builder final : public ecs::object_builder {
public:
    [[nodiscard]] auto shape_of(const ::vw::content::placed_object& object) const
        -> std::shared_ptr<const ecs::object_shape> override;
};

class cave_planner {
public:
    static constexpr int32 network_half    = 176;
    static constexpr int32 network_spacing = 360;

    explicit cave_planner(const relief_noise& relief);

    auto plan(::vw::content::region_plan& plan) const -> void;

private:
    const relief_noise* relief_;
};

}  // namespace vw::game
