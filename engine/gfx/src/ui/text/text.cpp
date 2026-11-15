module vw.gfx;

import std;
import vw.core;

namespace vw::ui {

auto text_table::parse(
    std::string_view text
) -> std::expected<text_table, std::string> {
    const auto root = json::parse(text);
    if (!root) {
        return std::unexpected(json::describe(root.error()));
    }
    const auto fields = json::cursor{*root}.fields();
    if (!fields) {
        return std::unexpected(json::describe(fields.error()));
    }

    text_table made;
    for (const auto& [key, line] : *fields) {
        const auto words = line.string();
        if (!words) {
            return std::unexpected(json::describe(words.error()));
        }
        made.lines_.emplace_back(std::string{key}, std::string{*words});
    }
    std::ranges::sort(made.lines_, {}, &std::pair<std::string, std::string>::first);
    return made;
}

auto text_table::get(
    std::string_view key
) const -> std::string_view {
    const auto found =
        std::ranges::lower_bound(lines_, key, {}, &std::pair<std::string, std::string>::first);
    if (found == lines_.end() || found->first != key) {
        return key;
    }
    return found->second;
}

auto text_table::has(
    std::string_view key
) const -> bool {
    const auto found =
        std::ranges::lower_bound(lines_, key, {}, &std::pair<std::string, std::string>::first);
    return found != lines_.end() && found->first == key;
}

}  // namespace vw::ui
