module vw.core;

import std;

namespace vw {

auto read_text_file(
    const std::filesystem::path& file
) -> std::optional<std::string> {
    std::ifstream stream{file, std::ios::binary};
    if (!stream) {
        return std::nullopt;
    }
    return std::string{std::istreambuf_iterator<char>{stream}, {}};
}

}  // namespace vw
