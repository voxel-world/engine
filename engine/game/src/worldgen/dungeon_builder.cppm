export module vw.game.worldgen:dungeon_builder;

import std;
import vw.world.content;
import vw.world;

export namespace vw::game {

class dungeon_builder final : public ecs::object_builder {
public:
    [[nodiscard]] auto shape_of(const ::vw::content::placed_object& object) const
        -> std::shared_ptr<const ecs::object_shape> override;
};

auto add_structure_builders(ecs::object_registry& registry) -> void;

}  // namespace vw::game
