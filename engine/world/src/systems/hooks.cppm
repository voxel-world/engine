export module vw.world:systems.hooks;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :components;
import :grid;
import :spatial;
import :light;
import :generation;

export namespace vw::ecs {

class world;

template <typename S, typename C>
concept has_on_add = requires(S& s, entity e) { s.template on_add<C>(e); };

template <typename S, typename C>
concept has_on_remove = requires(S& s, entity e) { s.template on_remove<C>(e); };

template <typename S>
concept has_shutdown = requires(S& s) { s.shutdown(); };

}  // namespace vw::ecs
