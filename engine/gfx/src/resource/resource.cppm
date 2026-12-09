export module vw.gfx:resource;

export import :resource.clusters;
export import :resource.occupancy_layout;
export import :meshing;
export import :mesh_pool;
export import :gpu_buffers;
export import :resource.palette_buffer;
export import :resource.light_buffer;
export import :resource.light_grid;
export import :resource.combined_buffer;
export import :resource.motion_ledger;
export import :resource.combined_buffer_pool;
export import :resource.image;
export import :resource.model_occupancy;
export import :resource.occupancy_clipmap;
export import :resource.emitter_tree;
export import :resource.mirrored_array;
export import :resource.light_source_pool;
export import :resource.light_tree;
export import :resource.static_emitter_set;
export import :resource.light_map;

import std;

import vw.core;
import vw.world;
import vw.gfx.window;
import :camera;
import vulkan;

namespace vw::gfx {
using namespace ::vw::ecs;
using namespace ::vw::plat;
}  // namespace vw::gfx
