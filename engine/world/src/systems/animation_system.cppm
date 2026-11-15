export module vw.world:systems.animation;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :systems.scheduler;
import :components;
import :grid;
import :spatial;
import :light;
import :terrain;

export namespace vw::ecs {

class world;

struct rig_report {
    std::string rig;
    std::string clip_rig;

    std::vector<std::string> unknown_targets;

    [[nodiscard]] auto rig_matches() const -> bool {
        return rig.empty() || clip_rig.empty() || rig == clip_rig;
    }

    [[nodiscard]] auto ok() const -> bool {
        return rig_matches() && unknown_targets.empty();
    }
};

class animation_system final {
public:
    static constexpr std::string_view system_name = "animation";
    using observed_components                     = component_list<animation_player_component>;

    explicit animation_system(world& w);

    template <typename C>
        requires std::same_as<C, animation_player_component>
    auto on_add(entity e) -> void;

    template <typename C>
        requires std::same_as<C, animation_player_component>
    auto on_remove(entity e) -> void;

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto get_target_fps() const -> float32;
    auto set_target_fps(float32 fps) -> void;

    auto blend_to(
        entity root,
        std::size_t layer,
        std::shared_ptr<::vw::content::animation_clip> clip,
        std::optional<::vw::content::transition> t = std::nullopt
    ) -> void;
    auto blend_to_by_name(
        entity root,
        std::size_t layer,
        std::string_view name,
        std::optional<::vw::content::transition> t = std::nullopt
    ) -> void;
    auto apply_pose(entity root) -> void;
    auto adjustment(entity target) -> pose_adjustment_component&;
    auto rebuild_target_map(entity root) -> void;

    [[nodiscard]] auto collect_targets(entity root_ent) const -> std::vector<std::string>;

    [[nodiscard]] auto check_clip(entity root_ent, const ::vw::content::animation_clip& clip) const
        -> rig_report;

private:
    friend class world;
    auto suspend_(std::span<const entity> members) -> void;
    auto resume_(std::span<const entity> members) -> void;
    auto add_active_entity(entity root_ent) -> void;
    auto remove_active_entity(entity root_ent) -> void;
    auto build_and_cache_target_map(entity root_ent) -> void;

    [[nodiscard]] auto collect_target_list_(entity root_ent) const
        -> std::vector<std::pair<std::string, entity>>;

    [[nodiscard]] auto collect_target_map_(entity root_ent) const
        -> std::unordered_map<std::string, entity>;

    auto warn_unknown_targets_(entity root_ent) -> void;

    [[nodiscard]] auto get_cached_target_map(entity root_ent) const
        -> const std::unordered_map<std::string, entity>*;

    auto advance_layers(entity ent, animation_player_component& anim_comp, float32 delta_time)
        -> void;

    auto update_layer_time(::vw::content::animation_layer& layer, float32 delta_time) -> void;

    auto process_layer(::vw::content::animation_layer& layer, float32 delta_time, bool is_base)
        -> void;
    auto clear_fired_events_() -> void;
    auto collect_fired_events_(
        entity ent, animation_player_component& anim_comp, std::size_t layer_index
    ) -> void;
    auto apply_animation(entity root_ent, const animation_player_component& anim_comp) -> void;

    [[nodiscard]] auto compute_layer_transform(
        const ::vw::content::animation_layer& layer,
        const std::string& target_name,
        const transform& rest
    ) const -> std::optional<transform>;

    [[nodiscard]] auto compute_track_transform(
        const ::vw::content::animation_layer& layer,
        const ::vw::content::animation_track& track,
        const std::string& target_name,
        const transform& rest,
        const ::vw::content::animation_track* prev_track
    ) const -> std::optional<transform>;

    struct clip_binding {
        entity root;
        const ::vw::content::animation_clip* clip = nullptr;
        uint64 clip_revision                      = 0;
        const ::vw::content::animation_clip* prev = nullptr;
        uint64 prev_revision                      = 0;
        std::vector<entity> targets;
        std::vector<const ::vw::content::animation_track*> prev_tracks;
        std::vector<entity> prev_targets;
    };

    [[nodiscard]] auto bind_(
        entity root_ent,
        const ::vw::content::animation_layer& base,
        const std::unordered_map<std::string, entity>& target_map
    ) -> const clip_binding&;
    auto forget_binding_(entity root_ent) -> void;

    static auto merge_with_rest(
        const transform& anim, const ::vw::content::animation_track& track, const transform& rest
    ) -> transform;

    std::unordered_set<entity> active_entities_;
    std::unordered_map<entity, std::unordered_map<std::string, entity>> target_maps_;
    std::unordered_map<entity, std::unordered_set<std::string>> warned_targets_;
    std::vector<entity> to_remove_;
    std::vector<std::pair<entity, transform>> final_transforms_;
    std::vector<uint32> slot_by_entity_;
    std::vector<const ::vw::content::animation_event*> crossed_events_;
    std::vector<entity> entities_with_fired_events_;
    std::vector<clip_binding> bindings_;
    std::vector<uint32> binding_of_entity_;
    std::vector<uint32> free_bindings_;
    static constexpr uint32 no_binding            = std::numeric_limits<uint32>::max();
    static constexpr uint32 max_steps_per_update_ = 8;

    float32 accumulated_delta_time_ = 0.0F;
    float32 target_frame_time_      = 1.0F / 120.0F;

    world* world_;
};

}  // namespace vw::ecs
