module vw.game.client;

import std;
import vw.core;
import vw.world;
import vw.gfx;

namespace vw::client {
using namespace ::vw::game;
namespace {

constexpr float32 death_fade_seconds = 1.5f;
constexpr float32 refusal_seconds    = 2.0f;
constexpr float32 chest_leave_share  = 1.5f;
constexpr int32 bag_row_step         = 4;

auto refusal_word(
    wear_refusal refusal
) -> std::string_view {
    switch (refusal) {
        case wear_refusal::not_for_class:
            return "wear.not_for_class";
        case wear_refusal::not_worn:
            return "wear.not_worn";
        case wear_refusal::not_pocketable:
            return "wear.not_pocketable";
        case wear_refusal::locked:
            return "wear.locked";
        case wear_refusal::nothing_there:
        case wear_refusal::no_room:
        case wear_refusal::not_a_wearer:
            break;
    }
    return "wear.no_room";
}

}  // namespace

auto screen_stack::push(
    std::unique_ptr<screen> shown
) -> void {
    screens_.push_back(std::move(shown));
}

auto screen_stack::pop(
    ecs::world& world
) -> void {
    if (screens_.empty()) {
        return;
    }
    screens_.back()->closed(world);
    screens_.pop_back();
}

auto screen_stack::clear(
    ecs::world& world
) -> void {
    while (!screens_.empty()) {
        pop(world);
    }
}

auto screen_stack::top() const -> screen* {
    return screens_.empty() ? nullptr : screens_.back().get();
}

auto screen_stack::is_open() const -> bool {
    return !screens_.empty();
}

auto screen_stack::shows(
    std::string_view name
) const -> bool {
    return !screens_.empty() && screens_.back()->name() == name;
}

auto game_menu_screen::show(
    screen_context& at
) -> bool {
    const ui::text_table& words = *at.skin.words;
    const std::string language =
        std::format("{}: {}", words.get("menu.language"), words.get("language.name"));
    const menu_choice chosen = draw_game_menu(
        *at.canvas,
        at.skin,
        buttons_,
        at.input,
        {
            .title    = words.get("menu.title"),
            .resume   = words.get("menu.resume"),
            .language = language,
            .quit     = words.get("menu.quit"),
        }
    );
    switch (chosen) {
        case menu_choice::resume:
            return false;
        case menu_choice::language:
            if (at.hooks != nullptr && at.hooks->switch_language) {
                at.hooks->switch_language();
            }
            break;
        case menu_choice::quit:
            if (at.hooks != nullptr && at.hooks->quit) {
                at.hooks->quit();
            }
            break;
        case menu_choice::respawn:
        case menu_choice::none:
            break;
    }
    return true;
}

auto death_screen::show(
    screen_context& at
) -> bool {
    shown_seconds_ += at.delta_time;
    const ui::text_table& words = *at.skin.words;
    const menu_choice chosen    = draw_death_screen(
        *at.canvas,
        at.skin,
        buttons_,
        at.input,
        {
               .title   = words.get("death.title"),
               .respawn = words.get("death.respawn"),
               .quit    = words.get("menu.quit"),
        },
        shown_seconds_ / death_fade_seconds
    );
    if (chosen == menu_choice::respawn) {
        at.player->respawn();
        return false;
    }
    if (chosen == menu_choice::quit && at.hooks != nullptr && at.hooks->quit) {
        at.hooks->quit();
    }
    return true;
}

auto class_choice_screen::show(
    screen_context& at
) -> bool {
    const auto& classes = at.world->system<fighter_system>().classes();
    words_.clear();
    for (const class_def& one : classes.defs()) {
        words_.push_back(at.skin.words->get(std::format("class.{}", one.id)));
    }
    const auto picked = draw_class_choice(
        *at.canvas,
        at.skin,
        buttons_,
        at.input,
        {.title = at.skin.words->get("start.title"), .classes = words_}
    );
    if (!picked) {
        return true;
    }
    at.player->become(classes.defs()[*picked].kind);
    return false;
}

inventory_screen::inventory_screen(
    ecs::entity chest
)
    : chest_{chest} {}

auto inventory_screen::closed(
    ecs::world& world
) -> void {
    if (chest_.is_valid()) {
        world.system<chest_system>().close(chest_);
    }
}

auto inventory_screen::step(
    int32 across, int32 down
) const -> int32 {
    const int32 row = slots_.focused() <= static_cast<int32>(item_slot_count) ? 1 : bag_row_step;
    return across + (down * row);
}

auto inventory_screen::show(
    screen_context& at
) -> bool {
    ecs::world& world       = *at.world;
    const ecs::entity owner = at.player->body();
    if (chest_.is_valid()) {
        const auto* chest   = world.try_get<ecs::transform_component>(chest_);
        const auto* own     = world.try_get<ecs::transform_component>(owner);
        const float32 reach = world.system<interaction_system>().tuning().reach * chest_leave_share;
        if (chest == nullptr || own == nullptr ||
            math::length(chest->get_position() - own->get_position()) > reach) {
            return false;
        }
    }

    refusal_left_ = std::max(refusal_left_ - at.delta_time, 0.0f);
    doll_         = read_doll(world, owner);
    if (doll_radius_ <= 0.0f) {
        doll_centre_ = doll_.centre;
        doll_radius_ = doll_.radius;
    }
    doll_.centre      = doll_centre_;
    doll_.radius      = doll_radius_;
    const auto picked = draw_inventory(
        *at.canvas,
        at.skin,
        slots_,
        at.input,
        read_inventory(world, owner, chest_),
        {
            .refusal     = refusal_left_ > 0.0f ? refusal_ : std::string_view{},
            .stats_open  = stats_open_,
            .stats_first = stats_first_,
            .models      = {
                     .shapes       = at.shapes,
                     .pieces       = at.pieces,
                     .spin_degrees = at.spin_degrees,
                     .doll         = &doll_,
            },
        }
    );
    stats_first_ = picked.stats_first;
    if (picked.what == inventory_choice::kind::toggle_stats) {
        stats_open_ = !stats_open_;
    }
    if (const auto done = apply_inventory_choice(world, owner, chest_, picked); !done) {
        refusal_      = refusal_word(done.error());
        refusal_left_ = refusal_seconds;
    }
    return true;
}

}  // namespace vw::client
