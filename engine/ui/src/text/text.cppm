export module vw.ui:text;

import std;

import vw.core;

// см. docs/architecture/ui.md#интерфейс-игры
export namespace vw::ui {

class text_table final {
public:
    [[nodiscard]] static auto parse(std::string_view text) -> std::expected<text_table, std::string>;

    [[nodiscard]] auto get(std::string_view key) const -> std::string_view;
    [[nodiscard]] auto has(std::string_view key) const -> bool;

    [[nodiscard]] auto size() const -> std::size_t {
        return lines_.size();
    }

private:
    std::vector<std::pair<std::string, std::string>> lines_;
};

}  // namespace vw::ui
