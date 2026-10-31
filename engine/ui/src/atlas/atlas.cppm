export module vw.ui:atlas;

import std;

import vw.core;

// см. docs/architecture/ui.md#интерфейс-игры
export namespace vw::ui {

struct edges final {
    int32 left   = 0;
    int32 top    = 0;
    int32 right  = 0;
    int32 bottom = 0;

    [[nodiscard]] auto operator==(const edges&) const -> bool = default;
};

struct region final {
    std::string name;
    vec2i at{0, 0};
    vec2i size{0, 0};
    edges border;

    [[nodiscard]] auto operator==(const region&) const -> bool = default;
};

class atlas final {
public:
    [[nodiscard]] static auto parse(std::string_view text) -> std::expected<atlas, std::string>;

    [[nodiscard]] auto find(std::string_view name) const -> const region*;

    [[nodiscard]] auto size() const -> vec2i {
        return size_;
    }

    [[nodiscard]] auto regions() const -> std::span<const region> {
        return regions_;
    }

private:
    vec2i size_{0, 0};
    std::vector<region> regions_;
};

}  // namespace vw::ui
