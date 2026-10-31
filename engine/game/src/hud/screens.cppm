export module vw.game:hud.screens;

import std;

import vw.core;
import vw.ecs;
import vw.ui;
import :hud.showcase;
import :hud.views;
import :hud.draw;
import :hud.menus;
import :player;

// см. docs/architecture/ui.md#интерфейс-игры
export namespace vw::game {

struct screen_hooks final {
    std::function<void()> quit;
    std::function<void()> switch_language;
};

struct screen_context final {
    ecs::world* world   = nullptr;
    local_player* player = nullptr;
    ui::canvas* canvas  = nullptr;
    hud_skin skin;
    ui::menu_input input;
    float32 delta_time = 0.0f;
    const screen_hooks* hooks = nullptr;
    std::span<const showcase_shape> shapes;
    std::vector<showcase_piece>* pieces = nullptr;
    float32 spin_degrees                = 0.0f;
};

class screen {
public:
    virtual ~screen() = default;

    [[nodiscard]] virtual auto show(screen_context& at) -> bool = 0;

    virtual auto closed(ecs::world& world) -> void {
        static_cast<void>(world);
    }

    [[nodiscard]] virtual auto name() const -> std::string_view = 0;

    [[nodiscard]] virtual auto closes_on_escape() const -> bool {
        return true;
    }

    [[nodiscard]] virtual auto step(int32 across, int32 down) const -> int32 {
        static_cast<void>(across);
        return down;
    }
};

class screen_stack final {
public:
    auto push(std::unique_ptr<screen> shown) -> void;
    auto pop(ecs::world& world) -> void;
    auto clear(ecs::world& world) -> void;

    [[nodiscard]] auto top() const -> screen*;
    [[nodiscard]] auto is_open() const -> bool;
    [[nodiscard]] auto shows(std::string_view name) const -> bool;

private:
    std::vector<std::unique_ptr<screen>> screens_;
};

// см. docs/architecture/ui.md#интерфейс-игры
class game_menu_screen final : public screen {
public:
    [[nodiscard]] auto show(screen_context& at) -> bool override;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "menu";
    }

private:
    ui::menu buttons_;
};

// см. docs/architecture/ui.md#интерфейс-игры
class death_screen final : public screen {
public:
    [[nodiscard]] auto show(screen_context& at) -> bool override;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "death";
    }

    [[nodiscard]] auto closes_on_escape() const -> bool override {
        return false;
    }

private:
    ui::menu buttons_;
    float32 shown_seconds_ = 0.0f;
};

// см. docs/architecture/ui.md#интерфейс-игры
class class_choice_screen final : public screen {
public:
    [[nodiscard]] auto show(screen_context& at) -> bool override;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "class_choice";
    }

    [[nodiscard]] auto closes_on_escape() const -> bool override {
        return false;
    }

private:
    ui::menu buttons_;
    std::vector<std::string_view> words_;
};

// см. docs/architecture/ui.md#интерфейс-игры
class inventory_screen final : public screen {
public:
    explicit inventory_screen(ecs::entity chest = ecs::invalid_entity);

    [[nodiscard]] auto show(screen_context& at) -> bool override;
    auto closed(ecs::world& world) -> void override;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "inventory";
    }

    [[nodiscard]] auto step(int32 across, int32 down) const -> int32 override;

private:
    ecs::entity chest_;
    ui::menu slots_;
    std::string_view refusal_;
    float32 refusal_left_    = 0.0f;
    bool stats_open_         = false;
    std::size_t stats_first_ = 0;
    showcase_shape doll_;
    vec3f doll_centre_{0.0f, 0.0f, 0.0f};
    float32 doll_radius_ = 0.0f;
};

}  // namespace vw::game
