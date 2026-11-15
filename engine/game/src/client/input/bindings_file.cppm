export module vw.game.client:input.bindings_file;

import vw.game;
import std;

import vw.core;
import :input.mapper;

namespace vw::client {
using namespace ::vw::game;
}

export namespace vw::client {

[[nodiscard]] auto parse_input_bindings(std::string_view text)
    -> std::expected<input_bindings, std::string>;

[[nodiscard]] auto load_input_bindings(const std::filesystem::path& file)
    -> std::expected<input_bindings, std::string>;

[[nodiscard]] auto dump_input_bindings(const input_bindings& bindings) -> std::string;

}  // namespace vw::client
