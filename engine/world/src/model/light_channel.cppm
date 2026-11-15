export module vw.world.content:model.light_channel;

import std;

import vw.core;
import :voxel.materials;
import :voxel.catalog;

export namespace vw::content {

enum class light_channel : uint8 { sky = 0, block = 1 };

[[nodiscard]] constexpr auto shift_of(
    light_channel channel
) -> int32 {
    return channel == light_channel::sky ? 0 : 4;
}

}  // namespace vw::content
