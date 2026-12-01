module vw.game.client;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::client {
using namespace ::vw::game;

namespace {

using outcome = std::expected<void, std::string>;

constexpr std::array<std::string_view, 4> shape_names{"point", "sphere", "ring", "model"};

auto failure(
    const json::cursor& at, std::string_view message
) -> std::unexpected<std::string> {
    return std::unexpected{std::format("{}: {}", at.path(), message)};
}

auto known_fields(
    const json::cursor& at, std::span<const std::string_view> known, std::string_view of
) -> outcome {
    const auto fields = at.fields();
    if (!fields) {
        return std::unexpected{json::describe(fields.error())};
    }
    for (const auto& [name, field] : *fields) {
        if (!std::ranges::contains(known, name)) {
            return failure(field, std::format("'{}' is not a field of {}", name, of));
        }
    }
    return {};
}

auto read_number(
    const json::cursor& at, float32& into
) -> outcome {
    if (!at.exists()) {
        return {};
    }
    const auto read = at.number();
    if (!read) {
        return std::unexpected{json::describe(read.error())};
    }
    into = static_cast<float32>(*read);
    return {};
}

auto read_range(
    const json::cursor& at, vfx_range& into
) -> outcome {
    if (!at.exists()) {
        return {};
    }
    if (const auto single = at.number()) {
        into = {.low = static_cast<float32>(*single), .high = static_cast<float32>(*single)};
        return {};
    }
    const auto listed = at.elements();
    if (!listed || listed->size() != 2) {
        return failure(at, "a number or a pair of numbers, low and high");
    }
    const auto low  = (*listed)[0].number();
    const auto high = (*listed)[1].number();
    if (!low || !high || *high < *low) {
        return failure(at, "a pair of numbers, low and high");
    }
    into = {.low = static_cast<float32>(*low), .high = static_cast<float32>(*high)};
    return {};
}

auto read_count(
    const json::cursor& at, uint32& into, uint32 most
) -> outcome {
    if (!at.exists()) {
        return {};
    }
    const auto read = at.integer();
    if (!read || *read < 1 || *read > static_cast<int64>(most)) {
        return failure(at, std::format("a whole number from 1 to {}", most));
    }
    into = static_cast<uint32>(*read);
    return {};
}

auto read_particle(
    const json::cursor& from, gfx::particle_recipe& made
) -> outcome {
    constexpr std::array<std::string_view, 12> known{
        "seconds",
        "fade",
        "size",
        "gravity",
        "drag",
        "bounce",
        "slide",
        "glow",
        "collides",
        "size_at_end",
        "spin",
        "widen",
    };
    if (const auto checked = known_fields(from, known, "a particle"); !checked) {
        return checked;
    }
    const std::array<std::pair<std::string_view, float32*>, 11> numbers{{
        {"size_at_end", &made.size_at_end},
        {"spin", &made.spin_degrees_per_second},
        {"widen", &made.widen_per_second},
        {"seconds", &made.seconds},
        {"fade", &made.fade_seconds},
        {"size", &made.size},
        {"gravity", &made.gravity_scale},
        {"drag", &made.drag_per_second},
        {"bounce", &made.bounce},
        {"slide", &made.slide},
        {"glow", &made.glow},
    }};
    for (const auto& [name, into] : numbers) {
        if (const auto read = read_number(from[name], *into); !read) {
            return read;
        }
    }
    if (made.seconds <= 0.0f || made.size <= 0.0f) {
        return failure(from, "a particle lives and has a size above zero");
    }
    if (from["collides"].exists()) {
        const auto flag = from["collides"].boolean();
        if (!flag) {
            return std::unexpected{json::describe(flag.error())};
        }
        made.collides = *flag;
    }
    return {};
}

auto read_burst(
    const json::cursor& from, const voxel_catalog& voxels, vfx_burst& made
) -> outcome {
    constexpr std::array<std::string_view, 12> known{
        "particle",
        "shape",
        "count",
        "step",
        "radius",
        "spread",
        "swirl",
        "stagger",
        "speed",
        "lift",
        "look",
        "against",
    };
    constexpr uint32 most_particles = 4096;
    constexpr uint32 most_step      = 16;
    if (const auto checked = known_fields(from, known, "a burst"); !checked) {
        return checked;
    }
    if (const auto read = read_particle(from["particle"], made.particle); !read) {
        return read;
    }
    if (from["shape"].exists()) {
        const auto name = from["shape"].string();
        if (!name) {
            return std::unexpected{json::describe(name.error())};
        }
        const auto found = std::ranges::find(shape_names, *name);
        if (found == shape_names.end()) {
            return failure(from["shape"], std::format("'{}' is not a shape", *name));
        }
        made.shape = static_cast<vfx_shape>(found - shape_names.begin());
    }
    if (const auto read = read_count(from["count"], made.count, most_particles); !read) {
        return read;
    }
    if (const auto read = read_count(from["step"], made.step, most_step); !read) {
        return read;
    }
    const std::array<std::pair<std::string_view, float32*>, 4> numbers{{
        {"radius", &made.radius},
        {"spread", &made.spread_degrees},
        {"swirl", &made.swirl},
        {"stagger", &made.stagger},
    }};
    for (const auto& [name, into] : numbers) {
        if (const auto read = read_number(from[name], *into); !read) {
            return read;
        }
    }
    if (const auto read = read_range(from["speed"], made.speed); !read) {
        return read;
    }
    if (const auto read = read_range(from["lift"], made.lift); !read) {
        return read;
    }
    if (from["against"].exists()) {
        const auto flag = from["against"].boolean();
        if (!flag) {
            return std::unexpected{json::describe(flag.error())};
        }
        made.against = *flag;
    }
    if (from["look"].exists()) {
        const auto name = from["look"].string();
        if (!name) {
            return std::unexpected{json::describe(name.error())};
        }
        made.look = voxels.colors.find(*name);
        if (!made.look) {
            return failure(from["look"], std::format("'{}' is not a voxel", *name));
        }
    }
    return {};
}

auto steady_basis(
    const vec3f& along
) -> std::pair<vec3f, vec3f> {
    const vec3f helper =
        std::abs(along.y) < 0.9f ? vec3f{0.0f, 1.0f, 0.0f} : vec3f{1.0f, 0.0f, 0.0f};
    const vec3f side = math::normalize(math::cross(along, helper));
    return {side, math::cross(side, along)};
}

}  // namespace

auto vfx_catalog::parse(
    std::string_view text, const voxel_catalog& voxels
) -> std::expected<vfx_catalog, std::string> {
    const auto document = json::parse(text);
    if (!document) {
        return std::unexpected{json::describe(document.error())};
    }
    const json::cursor root{*document};
    const auto listed = root["effects"].fields();
    if (!listed) {
        return std::unexpected{json::describe(listed.error())};
    }

    vfx_catalog made;
    for (const auto& [id, described] : *listed) {
        const auto bursts = described.elements();
        if (!bursts) {
            return std::unexpected{json::describe(bursts.error())};
        }
        if (bursts->empty()) {
            return failure(described, "an effect holds at least one burst");
        }
        vfx_effect effect;
        effect.id = std::string{id};
        for (const json::cursor& one : *bursts) {
            vfx_burst burst;
            if (const auto read = read_burst(one, voxels, burst); !read) {
                return std::unexpected{read.error()};
            }
            effect.bursts.push_back(burst);
        }
        made.effects_.push_back(std::move(effect));
    }
    return made;
}

auto vfx_catalog::load(
    const std::filesystem::path& file, const voxel_catalog& voxels
) -> std::expected<vfx_catalog, std::string> {
    const auto text = vw::fs::read_text(file);
    if (!text) {
        return std::unexpected{text.error().describe()};
    }
    return parse(*text, voxels);
}

auto vfx_catalog::find(
    std::string_view id
) const -> std::optional<uint32> {
    const auto found = std::ranges::find(effects_, id, &vfx_effect::id);
    if (found == effects_.end()) {
        return std::nullopt;
    }
    return static_cast<uint32>(found - effects_.begin());
}

vfx_system::vfx_system(
    ecs::world& w, vfx_catalog effects
)
    : world_(&w), catalog_(std::move(effects)) {
    auto& pool = world_->system<gfx::particle_system>().pool();
    for (const vfx_effect& effect : catalog_.effects()) {
        auto& kinds = kinds_.emplace_back();
        for (const vfx_burst& burst : effect.bursts) {
            kinds.push_back(pool.add_recipe(burst.particle));
        }
    }
    death_ = catalog_.find("death");
    hits_  = {catalog_.find("hit_slash"), catalog_.find("hit_thrust"), catalog_.find("hit_blunt")};
    block_ = catalog_.find("block");
    parry_ = catalog_.find("parry");
    guard_break_ = catalog_.find("guard_break");
    whirl_dust_  = catalog_.find("whirl_dust");
    charge_dust_ = catalog_.find("charge_dust");
    stun_trail_  = catalog_.find("stun_trail");
    stun_burst_  = catalog_.find("stun_burst");
    arrow_dirt_  = catalog_.find("arrow_dirt");
    arrow_break_ = catalog_.find("arrow_break");
    for (const effect_def& effect : effect_defs) {
        if (!effect.aura.empty()) {
            auras_[std::to_underlying(effect.kind)] = catalog_.find(effect.aura);
        }
    }
    loot_glows_[std::to_underlying(item_rarity::uncommon)] = catalog_.find("loot_glow_uncommon");
    loot_glows_[std::to_underlying(item_rarity::rare)]     = catalog_.find("loot_glow_rare");
}

auto vfx_system::update(
    float32 delta_time
) -> void {
    restore_revived_();
    answer_blows_();
    shatter_fallen_();

    if (whirl_dust_) {
        whirl_pulse_.advance(delta_time, tuning_.whirl_dust_seconds, [&](float32 age) {
            raise_whirl_dust_(age);
        });
    }
    if (charge_dust_) {
        raise_charge_dust_(delta_time);
    }
    aura_pulse_.advance(delta_time, tuning_.aura_seconds, [&](float32 age) { raise_auras_(age); });
    loot_glow_pulse_.advance(delta_time, tuning_.loot_glow_seconds, [&](float32 age) {
        raise_loot_glow_(age);
    });
    answer_arrows_();
    if (stun_trail_) {
        trail_arrows_(delta_time);
    }
}

auto vfx_system::ground_at_(
    const vec3f& point, const vec3f& heading
) const -> color_id {
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return tuning_.bare_ground;
    }
    const vec3f inside =
        point + (heading * (static_cast<float32>(grid->world_units_per_voxel()) * 0.25f));
    const color_id found = grid->get_color(
        {static_cast<int32>(std::floor(inside.x)),
         static_cast<int32>(std::floor(inside.y)),
         static_cast<int32>(std::floor(inside.z))}
    );
    return found.is_empty() ? tuning_.bare_ground : found;
}

auto vfx_system::answer_arrows_() -> void {
    for (const projectile_hit& hit : world_->tick_events<projectile_hit>(hit_cursor_)) {
        const float32 speed = math::length(hit.velocity);
        const vec3f heading =
            speed > math::epsilon ? hit.velocity * (1.0f / speed) : vec3f{0.0f, -1.0f, 0.0f};
        if (hit.stun_seconds > 0.0f && stun_burst_) {
            play(
                *stun_burst_,
                {.position = hit.point, .direction = heading, .against = heading * -1.0f}
            );
        }
        if (!hit.target.is_valid() && arrow_dirt_) {
            play(
                *arrow_dirt_,
                {
                    .position  = hit.point - heading,
                    .direction = heading * -1.0f,
                    .look      = ground_at_(hit.point, heading),
                    .against   = heading,
                }
            );
        }
    }
    for (const projectile_broken& gone : world_->tick_events<projectile_broken>(broken_cursor_)) {
        if (arrow_break_) {
            shatter(*arrow_break_, gone.model.read(), gone.placement, {0.0f, 0.0f, 0.0f});
        }
    }
}

auto vfx_system::trail_arrows_(
    float32 delta_time
) -> void {
    for (trail_mark& mark : arrows_) {
        mark.seen = false;
    }
    world_->for_each<projectile_component, ecs::transform_component>(
        [&](ecs::entity ent,
            const projectile_component& shot,
            const ecs::transform_component& placed) {
            if (shot.stuck || !shot.stuns()) {
                return;
            }
            const vec3f at = placed.get_position();
            auto mark      = std::ranges::find(arrows_, ent, &trail_mark::owner);
            if (mark == arrows_.end()) {
                arrows_.push_back(
                    {.owner = ent, .trail = {.last = at, .carried = 0.0f}, .seen = true}
                );
                return;
            }
            mark->seen = true;
            mark->trail.advance(
                at, tuning_.stun_trail_spacing, delta_time, [&](const vec3f& point, float32 age) {
                    play(
                        *stun_trail_,
                        {.position = point, .direction = shot.velocity * -1.0f, .age = age}
                    );
                }
            );
        }
    );
    std::erase_if(arrows_, [](const trail_mark& mark) { return !mark.seen; });
}

auto vfx_system::raise_whirl_dust_(
    float32 age
) -> void {
    world_->for_each<sword_moves_component, ecs::transform_component>(
        [&](
            ecs::entity, const sword_moves_component& moves, const ecs::transform_component& placed
        ) {
            if (moves.whirl_phase == whirl_phase::spinning) {
                play(
                    *whirl_dust_,
                    {.position = placed.get_position() + vec3f{0.0f, tuning_.feet_lift, 0.0f},
                     .age      = age}
                );
            }
        }
    );
}

auto vfx_system::raise_auras_(
    float32 age
) -> void {
    world_->for_each<effects_component, body_status_component, humanoid_rig_component>(
        [&](ecs::entity,
            const effects_component& held,
            const body_status_component& status,
            const humanoid_rig_component& body) {
            if (status.dead) {
                return;
            }
            for (std::size_t kind = 0; kind < auras_.size(); ++kind) {
                if (!auras_[kind] || !held.is_active(static_cast<effect_kind>(kind))) {
                    continue;
                }
                for (const ecs::entity part : body.get_parts()) {
                    const auto* placed = world_->try_get<ecs::transform_component>(part);
                    const auto* shown  = world_->try_get<ecs::model_component>(part);
                    if (placed == nullptr || shown == nullptr || !shown->has_model()) {
                        continue;
                    }
                    const vec3i size = shown->size();
                    const vec3f inside{
                        static_cast<float32>(size.x) * unit_(),
                        static_cast<float32>(size.y) * unit_(),
                        static_cast<float32>(size.z) * unit_(),
                    };
                    play(
                        *auras_[kind],
                        {.position =
                             ecs::model_matrix(ecs::world_matrix_of(*world_, part), *shown) *
                             inside,
                         .age = age}
                    );
                }
            }
        }
    );
}

auto vfx_system::raise_loot_glow_(
    float32 age
) -> void {
    world_->for_each<dropped_component, ecs::transform_component, ecs::collider_component>(
        [&](ecs::entity,
            const dropped_component& lying,
            const ecs::transform_component& placed,
            const ecs::collider_component& collider) {
            const auto& glow = loot_glows_[std::to_underlying(lying.get_rarity())];
            const auto* box  = collider.body();
            if (!glow || box == nullptr) {
                return;
            }
            const vec3f size = box->size;
            const vec3f inside{
                (unit_() - 0.5f) * size.x, (unit_() - 0.5f) * size.y, (unit_() - 0.5f) * size.z
            };
            play(*glow, {.position = placed.get_position() + box->position + inside, .age = age});
        }
    );
}

auto vfx_system::raise_charge_dust_(
    float32 delta_time
) -> void {
    for (trail_mark& mark : charging_) {
        mark.seen = false;
    }
    world_->for_each<shield_moves_component, ecs::transform_component>(
        [&](ecs::entity ent,
            const shield_moves_component& moves,
            const ecs::transform_component& placed) {
            if (!moves.charging) {
                return;
            }
            const vec3f feet = placed.get_position() + vec3f{0.0f, tuning_.feet_lift, 0.0f};
            auto mark        = std::ranges::find(charging_, ent, &trail_mark::owner);
            if (mark == charging_.end()) {
                charging_.push_back(
                    {.owner = ent, .trail = {.last = feet, .carried = 0.0f}, .seen = true}
                );
                play(*charge_dust_, {.position = feet});
                return;
            }
            mark->seen = true;
            mark->trail.advance(
                feet, tuning_.charge_dust_spacing, delta_time, [&](const vec3f& at, float32 age) {
                    play(*charge_dust_, {.position = at, .age = age});
                }
            );
        }
    );
    std::erase_if(charging_, [](const trail_mark& mark) { return !mark.seen; });
}

auto vfx_system::is_shattered(
    ecs::entity fighter
) const -> bool {
    return std::ranges::contains(shattered_, fighter, &shattered_body::fighter);
}

auto vfx_system::answer_blows_() -> void {
    const auto away_from = [&](ecs::entity striker, ecs::entity struck) -> vec3f {
        const auto* theirs = world_->try_get<ecs::transform_component>(struck);
        const auto* own    = world_->try_get<ecs::transform_component>(striker);
        if (theirs == nullptr || own == nullptr) {
            return {0.0f, 0.0f, 0.0f};
        }
        const vec3f apart{
            theirs->get_position().x - own->get_position().x,
            0.0f,
            theirs->get_position().z - own->get_position().z
        };
        const float32 far = math::length(apart);
        return far > math::epsilon ? apart * (1.0f / far) : vec3f{0.0f, 0.0f, 0.0f};
    };

    for (const tick_death& death : world_->tick_events<tick_death>(death_cursor_)) {
        shatter_body_(
            death.fighter, away_from(death.slayer, death.fighter) * tuning_.death_push_speed
        );
    }
    for (const blow_outcome& outcome : world_->tick_events<blow_outcome>(blow_cursor_)) {
        const bool wounded = outcome.result == blow_result::hurt ||
            outcome.result == blow_result::staggered || outcome.result == blow_result::guard_broken;
        const bool turned = outcome.result == blow_result::blocked ||
            outcome.result == blow_result::parried || outcome.result == blow_result::guard_broken;
        if (!wounded && !turned) {
            continue;
        }
        const vec3f away = away_from(outcome.attacker, outcome.target);
        if (turned) {
            const auto sparks = outcome.result == blow_result::parried ? parry_ : block_;
            if (sparks) {
                play(
                    *sparks, {.position = outcome.point, .direction = away * -1.0f, .against = away}
                );
            }
        }
        if (outcome.result == blow_result::guard_broken && guard_break_) {
            const auto* hands = world_->try_get<equipment_component>(outcome.target);
            const ecs::entity plate =
                hands != nullptr ? hands->get_item_entity(hand_side::left) : ecs::invalid_entity;
            const auto* placed =
                plate.is_valid() ? world_->try_get<ecs::transform_component>(plate) : nullptr;
            const auto* shown =
                plate.is_valid() ? world_->try_get<ecs::model_component>(plate) : nullptr;
            if (placed != nullptr && shown != nullptr && shown->has_model()) {
                shatter(
                    *guard_break_,
                    shown->read(),
                    ecs::model_matrix(ecs::world_matrix_of(*world_, plate), *shown),
                    away * -20.0f
                );
            }
        }
        const auto* gore = world_->try_get<fighter_component>(outcome.target);
        const auto hit   = hits_[std::to_underlying(outcome.manner)];
        if (hit && gore != nullptr && outcome.damage > 0) {
            play(
                *hit,
                {
                    .position = outcome.point - (away * tuning_.hit_back_off),
                    .direction =
                        math::length(outcome.travel) > math::epsilon ? outcome.travel : away,
                    .look    = gore->innards,
                    .against = away * -1.0f,
                }
            );
        }
    }
}

auto vfx_system::shatter_body_(
    ecs::entity fighter, const vec3f& push
) -> void {
    if (is_shattered(fighter)) {
        return;
    }
    shattered_body gone{.fighter = fighter, .hidden = {}, .shadow = {}};
    if (const auto* shadow = world_->try_get<ecs::blob_shadow_component>(fighter)) {
        gone.shadow = *shadow;
        world_->modify(fighter).without<ecs::blob_shadow_component>();
    }

    walk_.clear();
    walk_.push_back(fighter);
    while (!walk_.empty()) {
        const ecs::entity node = walk_.back();
        walk_.pop_back();
        if (const auto* links = world_->try_get<ecs::hierarchy_component>(node)) {
            const auto& children = links->children;
            walk_.insert(walk_.end(), children.begin(), children.end());
        }
        const auto* placed = world_->try_get<ecs::transform_component>(node);
        const auto* shown  = world_->try_get<ecs::model_component>(node);
        if (placed == nullptr || shown == nullptr || !shown->has_model() || !shown->visible) {
            continue;
        }
        if (death_) {
            shatter(
                *death_,
                shown->read(),
                ecs::model_matrix(ecs::world_matrix_of(*world_, node), *shown),
                push
            );
        }
        world_->edit<ecs::model_component>(node).visible = false;
        gone.hidden.push_back(node);
    }

    shattered_.push_back(std::move(gone));
}

auto vfx_system::shatter_fallen_() -> void {
    fallen_.clear();
    world_->for_each<body_status_component>(
        [&](ecs::entity ent, const body_status_component& body) {
            if (body.dead && !is_shattered(ent)) {
                fallen_.push_back(ent);
            }
        }
    );
    for (const ecs::entity ent : fallen_) {
        shatter_body_(ent, {0.0f, 0.0f, 0.0f});
    }
}

auto vfx_system::restore_revived_() -> void {
    if (shattered_.empty()) {
        return;
    }
    std::erase_if(shattered_, [&](const shattered_body& gone) {
        const auto* body = world_->try_get<body_status_component>(gone.fighter);
        if (body != nullptr && body->dead) {
            return false;
        }
        for (const ecs::entity node : gone.hidden) {
            if (world_->has<ecs::model_component>(node)) {
                world_->edit<ecs::model_component>(node).visible = true;
            }
        }
        if (gone.shadow && body != nullptr) {
            world_->modify(gone.fighter).with(ecs::blob_shadow_component{*gone.shadow});
        }
        return true;
    });
}

auto vfx_system::unit_() -> float32 {
    return static_cast<float32>(dice_() - std::mt19937::min()) /
        static_cast<float32>(std::mt19937::max() - std::mt19937::min());
}

auto vfx_system::roll_(
    const vfx_range& range
) -> float32 {
    return range.low + ((range.high - range.low) * unit_());
}

auto vfx_system::emit_(
    const vfx_burst& burst,
    gfx::particle_kind kind,
    const vec3f& position,
    const vec3f& direction,
    color_id look
) -> void {
    world_->system<gfx::particle_system>().pool().spawn(
        kind,
        {
            .position = position,
            .velocity = (direction * roll_(burst.speed)) + vec3f{0.0f, roll_(burst.lift), 0.0f},
            .look     = burst.look.value_or(look),
            .age      = birth_age_ + (burst.stagger > 0.0f ? burst.stagger * unit_() : 0.0f),
            .anchor   = position,
        }
    );
}

auto vfx_system::play(
    std::string_view id, const vfx_order& order
) -> void {
    if (const auto found = catalog_.find(id)) {
        play(*found, order);
    }
}

auto vfx_system::play(
    uint32 effect, const vfx_order& order
) -> void {
    if (effect >= catalog_.effects().size()) {
        return;
    }
    constexpr float32 full_turn = 2.0f * math::pi;
    const auto axis_of          = [](const vec3f& asked) {
        const float32 heading = math::length(asked);
        return heading > math::epsilon ? asked * (1.0f / heading) : vec3f{0.0f, 1.0f, 0.0f};
    };
    const vec3f forward      = axis_of(order.direction);
    const vec3f back         = axis_of(order.against);
    const auto forward_basis = steady_basis(forward);
    const auto back_basis    = steady_basis(back);

    birth_age_ = std::max(order.age, 0.0f);

    const auto& bursts = catalog_.effects()[effect].bursts;
    for (std::size_t index = 0; index < bursts.size(); ++index) {
        const vfx_burst& burst        = bursts[index];
        const gfx::particle_kind kind = kinds_[effect][index];
        if (burst.shape == vfx_shape::model) {
            continue;
        }
        for (uint32 made = 0; made < burst.count; ++made) {
            if (burst.shape == vfx_shape::ring) {
                const float32 angle = full_turn * unit_();
                const vec3f outward{std::cos(angle), 0.0f, std::sin(angle)};
                const vec3f around{-outward.z, 0.0f, outward.x};
                world_->system<gfx::particle_system>().pool().spawn(
                    kind,
                    {
                        .position = order.position + (outward * burst.radius),
                        .velocity = (outward * roll_(burst.speed)) + (around * burst.swirl) +
                            vec3f{0.0f, roll_(burst.lift), 0.0f},
                        .look = burst.look.value_or(order.look),
                        .age = birth_age_ + (burst.stagger > 0.0f ? burst.stagger * unit_() : 0.0f),
                        .anchor = order.position,
                    }
                );
                continue;
            }

            const vec3f along        = burst.against ? back : forward;
            const auto& [side, over] = burst.against ? back_basis : forward_basis;
            const float32 tilt       = math::radians(burst.spread_degrees) * std::sqrt(unit_());
            const float32 turn       = full_turn * unit_();
            const vec3f thrown       = (along * std::cos(tilt)) +
                (((side * std::cos(turn)) + (over * std::sin(turn))) * std::sin(tilt));
            const vec3f from = burst.shape == vfx_shape::sphere ?
                order.position + (thrown * (burst.radius * std::cbrt(unit_()))) :
                order.position;
            emit_(burst, kind, from, thrown, order.look);
        }
    }
}

auto vfx_system::shatter(
    uint32 effect, ::vw::content::model_view voxels, const mat4f& placement, const vec3f& push
) -> void {
    if (effect >= catalog_.effects().size()) {
        return;
    }
    const vec3i size   = voxels.size();
    const vec3f middle = placement *
        vec3f{
            static_cast<float32>(size.x) * 0.5f,
            static_cast<float32>(size.y) * 0.5f,
            static_cast<float32>(size.z) * 0.5f,
        };
    const auto buried = [&](int32 x, int32 y, int32 z) {
        return x > 0 && y > 0 && z > 0 && x + 1 < size.x && y + 1 < size.y && z + 1 < size.z &&
            !voxels.voxel_at({x - 1, y, z}).is_empty() &&
            !voxels.voxel_at({x + 1, y, z}).is_empty() &&
            !voxels.voxel_at({x, y - 1, z}).is_empty() &&
            !voxels.voxel_at({x, y + 1, z}).is_empty() &&
            !voxels.voxel_at({x, y, z - 1}).is_empty() &&
            !voxels.voxel_at({x, y, z + 1}).is_empty();
    };

    auto& pool         = world_->system<gfx::particle_system>().pool();
    const auto& bursts = catalog_.effects()[effect].bursts;
    for (std::size_t index = 0; index < bursts.size(); ++index) {
        const vfx_burst& burst        = bursts[index];
        const gfx::particle_kind kind = kinds_[effect][index];
        if (burst.shape != vfx_shape::model) {
            continue;
        }
        const auto stride = [&](int32 side) {
            const auto asked = static_cast<int32>(burst.step);
            return side <= asked * 2 ? 1 : asked;
        };
        const vec3i step{stride(size.x), stride(size.y), stride(size.z)};
        for (int32 z = 0; z < size.z; z += step.z) {
            for (int32 y = 0; y < size.y; y += step.y) {
                for (int32 x = 0; x < size.x; x += step.x) {
                    const color_id own = voxels.voxel_at({x, y, z}).color;
                    if (own.is_empty() || buried(x, y, z)) {
                        continue;
                    }
                    const vec3f at = placement *
                        vec3f{
                            static_cast<float32>(x) + 0.5f,
                            static_cast<float32>(y) + 0.5f,
                            static_cast<float32>(z) + 0.5f,
                        };
                    const vec3f away  = at - middle;
                    const float32 far = math::length(away);
                    const vec3f thrown =
                        far > math::epsilon ? away * (1.0f / far) : vec3f{0.0f, 1.0f, 0.0f};
                    pool.spawn(
                        kind,
                        {
                            .position = at,
                            .velocity = (thrown * roll_(burst.speed)) + push +
                                vec3f{0.0f, roll_(burst.lift), 0.0f},
                            .look = burst.look.value_or(own),
                            .age  = burst.stagger > 0.0f ? burst.stagger * unit_() : 0.0f,
                        }
                    );
                }
            }
        }
    }

    play(effect, {.position = middle, .direction = push, .look = color_id{}});
}

}  // namespace vw::client
