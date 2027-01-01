export module vw.game.worldgen:structure_planner;

import :relief;
import std;
import vw.core;
import vw.world.content;

export namespace vw::game {

inline constexpr std::string_view altar_object     = "altar";
inline constexpr std::string_view shrine_object    = "shrine";
inline constexpr std::string_view finale_object    = "finale";
inline constexpr std::string_view ruins_object     = "ruins";
inline constexpr std::string_view graveyard_object = "graveyard";

class structure_planner {
public:
    explicit structure_planner(const relief_noise& relief);
    auto plan(::vw::content::region_plan& plan) const -> uint32;

private:
    const relief_noise* relief_;
};

}  // namespace vw::game
