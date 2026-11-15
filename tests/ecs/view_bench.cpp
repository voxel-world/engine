import std;

import vw.core;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

using bench_clock = std::chrono::steady_clock;

struct pos_component {
    float32 x = 0.0f;
    float32 y = 0.0f;
    float32 z = 0.0f;
};

struct vel_component {
    float32 dx = 0.0f;
    float32 dy = 0.0f;
    float32 dz = 0.0f;
};

struct tag_component {
    int32 id = 0;
};

struct shown_component {
    float32 alpha = 1.0f;
};

constexpr uint32 entity_count  = 200000;
constexpr uint32 rounds        = 200;
constexpr std::size_t repeats  = 7;
constexpr uint32 lookup_count  = 65536;
constexpr uint32 changed_count = 16384;

template <typename Body>
auto measure(std::string_view label, uint32 operations, Body&& body) -> void {
    std::vector<float64> takes;
    float64 sum = 0.0;
    for (std::size_t repeat = 0; repeat < repeats; ++repeat) {
        sum              = 0.0;
        const auto start = bench_clock::now();
        for (uint32 round = 0; round < rounds; ++round) {
            body(sum);
        }
        takes.push_back(std::chrono::duration<float64, std::nano>(bench_clock::now() - start).count() / rounds);
    }
    std::ranges::sort(takes);
    const float64 median = takes[takes.size() / 2];
    std::println(
        "{:<22} {:>10.3f} ms/round {:>8.2f} ns/op   check {:.0f}", label, median / 1.0e6,
        median / static_cast<float64>(operations), sum
    );
}

}  // namespace

auto main() -> int {
    registry reg;
    std::vector<entity> made;
    made.reserve(entity_count);
    for (uint32 index = 0; index < entity_count; ++index) {
        const entity e = reg.create();
        made.push_back(e);
        reg.add<pos_component>(e, {static_cast<float32>(index), 0.0f, 0.0f});
        if (index % 5 != 0) {
            reg.add<vel_component>(e, {1.0f, 0.0f, 0.0f});
        }
        if (index % 3 == 0) {
            reg.add<tag_component>(e, {static_cast<int32>(index)});
        }
    }

    std::mt19937 dice{7U};
    std::vector<entity> picks;
    picks.reserve(lookup_count);
    std::uniform_int_distribution<uint32> any{0, entity_count - 1};
    for (uint32 index = 0; index < lookup_count; ++index) {
        picks.push_back(made[any(dice)]);
    }

    measure("view.pos_vel", entity_count, [&](float64& sum) {
        for (const auto& [e, p, v] : reg.view<pos_component, vel_component>()) {
            sum += static_cast<float64>(p.x) * v.dx;
        }
    });
    measure("for_each.pos_vel", entity_count, [&](float64& sum) {
        reg.for_each<pos_component, vel_component>([&](entity, const pos_component& p, const vel_component& v) {
            sum += static_cast<float64>(p.x) * v.dx;
        });
    });
    measure("for_each.pos", entity_count, [&](float64& sum) {
        reg.for_each<pos_component>([&](entity, const pos_component& p) { sum += static_cast<float64>(p.x); });
    });
    measure("for_each.tag_pos_vel", entity_count, [&](float64& sum) {
        reg.for_each<tag_component, pos_component, vel_component>(
            [&](entity, const tag_component& t, const pos_component& p, const vel_component& v) {
                sum += static_cast<float64>(t.id) + (static_cast<float64>(p.x) * v.dx);
            }
        );
    });
    measure("try_get.random", lookup_count, [&](float64& sum) {
        for (const entity e : picks) {
            if (const auto* v = reg.try_get<vel_component>(e)) {
                sum += static_cast<float64>(v->dx);
            }
        }
    });
    measure("has_get.random", lookup_count, [&](float64& sum) {
        for (const entity e : picks) {
            if (reg.has<vel_component>(e)) {
                sum += static_cast<float64>(reg.get<vel_component>(e).dx);
            }
        }
    });
    measure("try_get.missing_pool", lookup_count, [&](float64& sum) {
        for (const entity e : picks) {
            sum += reg.try_get<shown_component>(e) != nullptr ? 1.0 : 0.0;
        }
    });

    reg.add_change_dep(component_id_of<pos_component>(), component_id_of<vel_component>());
    reg.add_change_dep(component_id_of<pos_component>(), component_id_of<tag_component>());
    measure("notify_changed.read", changed_count, [&](float64& sum) {
        for (uint32 index = 0; index < changed_count; ++index) {
            reg.notify_changed<pos_component>(picks[index]);
        }
        sum += static_cast<float64>(reg.changed<pos_component>().size());
        sum += static_cast<float64>(reg.changed<vel_component>().size());
        reg.clear_changed();
    });
    return 0;
}
