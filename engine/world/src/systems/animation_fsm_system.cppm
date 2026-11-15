export module vw.world:systems.animation_fsm;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :components;
import :grid;
import :spatial;
import :light;
import :terrain;

export namespace vw::ecs {

class world;

class animation_fsm_system final {
public:
    static constexpr std::string_view system_name = "anim_fsm";

    explicit animation_fsm_system(world& w);

    auto update(float32 dt) -> void;

private:
    auto fill_builtins_(entity ent, ::vw::content::fsm_blackboard& board) const -> void;

    world* world_;
};

}  // namespace vw::ecs
