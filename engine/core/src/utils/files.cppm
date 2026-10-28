export module vw.core:files;

import std;

export namespace vw {

[[nodiscard]] auto read_text_file(const std::filesystem::path& file) -> std::optional<std::string>;

}  // namespace vw
