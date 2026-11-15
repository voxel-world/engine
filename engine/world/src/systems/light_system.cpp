module vw.world;

import std;
import vw.core;

namespace vw::ecs {

light_system::light_system(
    world& w
)
    : world_(&w) {}

template <typename C>
    requires std::same_as<C, light_component>
auto light_system::on_add(
    entity e
) -> void {
    world_->registry().request_change<light_component>(e);
}

auto light_system::update(
    float32
) -> void {
    auto& reg       = world_->registry();
    auto& requested = reg.requested<light_component>();
    if (requested.empty()) {
        return;
    }

    for (entity ent : requested) {
        reg.notify_changed<light_component>(ent);
    }

    reg.clear_requested<light_component>();
}

template void light_system::on_add<light_component>(entity);

}  // namespace vw::ecs