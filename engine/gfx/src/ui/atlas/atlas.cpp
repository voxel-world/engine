module vw.gfx;

import std;
import vw.core;

namespace vw::ui {

namespace {

auto whole_numbers(
    const json::cursor& at, std::size_t count
) -> std::expected<std::vector<int32>, std::string> {
    const auto items = at.elements();
    if (!items) {
        return std::unexpected(json::describe(items.error()));
    }
    if (items->size() != count) {
        return std::unexpected(
            std::format("{} needs {} numbers, has {}", at.path(), count, items->size())
        );
    }
    std::vector<int32> out;
    for (const auto& item : *items) {
        const auto number = item.integer();
        if (!number) {
            return std::unexpected(json::describe(number.error()));
        }
        out.push_back(static_cast<int32>(*number));
    }
    return out;
}

}  // namespace

auto atlas::parse(
    std::string_view text
) -> std::expected<atlas, std::string> {
    const auto root = json::parse(text);
    if (!root) {
        return std::unexpected(json::describe(root.error()));
    }
    const json::cursor top{*root};

    atlas made;
    const auto size = whole_numbers(top["size"], 2);
    if (!size) {
        return std::unexpected(size.error());
    }
    made.size_ = {(*size)[0], (*size)[1]};
    if (made.size_.x <= 0 || made.size_.y <= 0) {
        return std::unexpected(std::string{"$.size must be positive"});
    }

    const auto fields = top["regions"].fields();
    if (!fields) {
        return std::unexpected(json::describe(fields.error()));
    }
    for (const auto& [name, described] : *fields) {
        const auto box = whole_numbers(described["rect"], 4);
        if (!box) {
            return std::unexpected(box.error());
        }
        region one;
        one.name = std::string{name};
        one.at   = {(*box)[0], (*box)[1]};
        one.size = {(*box)[2], (*box)[3]};
        if (one.size.x <= 0 || one.size.y <= 0 || one.at.x < 0 || one.at.y < 0 ||
            one.at.x + one.size.x > made.size_.x || one.at.y + one.size.y > made.size_.y) {
            return std::unexpected(std::format("region {} does not lie inside the atlas", name));
        }

        if (const auto border = described["border"]; border.exists()) {
            const auto sides = whole_numbers(border, 4);
            if (!sides) {
                return std::unexpected(sides.error());
            }
            one.border = {(*sides)[0], (*sides)[1], (*sides)[2], (*sides)[3]};
            if (one.border.left < 0 || one.border.top < 0 || one.border.right < 0 ||
                one.border.bottom < 0 || one.border.left + one.border.right > one.size.x ||
                one.border.top + one.border.bottom > one.size.y) {
                return std::unexpected(
                    std::format("region {} has a border wider than itself", name)
                );
            }
        }
        made.regions_.push_back(std::move(one));
    }
    return made;
}

auto atlas::find(
    std::string_view name
) const -> const region* {
    const auto found = std::ranges::find(regions_, name, &region::name);
    return found != regions_.end() ? &*found : nullptr;
}

}  // namespace vw::ui
