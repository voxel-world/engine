export module vw.atlas.window;
import std;
import vw.atlas;

export namespace vw::atlas {
[[nodiscard]] auto run_window(options args) -> std::expected<void, std::string>;
}
