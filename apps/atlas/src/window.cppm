export module vw.atlas.window;
import std;
import vw.atlas;
import vw.game.worldgen;

namespace vw::atlas {
[[nodiscard]] auto edit_generation(game::terrain_params& terrain) -> bool;
}

export namespace vw::atlas {
[[nodiscard]] auto run_window(options args) -> std::expected<void, std::string>;
}
