export module vw.gfx:presentation;

export import :presentation.lod;
export import :presentation.particle;

import vw.world;

export namespace vw::gfx {

inline auto install_presentation(
    ecs::world& world
) -> void {
    world.add_system<lod_system>(ecs::tick_stage::prepare);
    world.add_system<particle_system>(ecs::tick_stage::stream);
}

}  // namespace vw::gfx
