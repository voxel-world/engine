#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

struct number_state {
    int32 value = 0;
};

struct linked_state {
    entity peer;
    int32 phase = 0;
};

struct owned_value {
    int32 value;
    int32* destructions;

    ~owned_value() {
        ++*destructions;
    }
};

struct owned_state {
    owned_state(
        int32 value, int32& destructions, int32* relocations = nullptr
    )
        : value{std::make_unique<owned_value>(value, &destructions)}, relocations{relocations} {}

    owned_state(const owned_state&) = delete;
    owned_state(
        owned_state&& other
    ) noexcept
        : value{std::move(other.value)}, relocations{other.relocations} {
        if (relocations != nullptr) {
            ++*relocations;
        }
    }
    auto operator=(const owned_state&) -> owned_state& = delete;
    auto operator=(owned_state&&) -> owned_state&      = delete;

    std::unique_ptr<owned_value> value;
    int32* relocations;
};

struct throwing_move_state {
    explicit throwing_move_state(
        int32& moves
    )
        : moves{&moves} {}
    throwing_move_state(const throwing_move_state&) = delete;
    throwing_move_state(throwing_move_state&& other) noexcept(false) : moves{other.moves} {
        ++*moves;
    }
    auto operator=(const throwing_move_state&) -> throwing_move_state& = delete;
    auto operator=(throwing_move_state&&) -> throwing_move_state&      = delete;

    int32* moves;
};

struct throwing_destructor_state {
    explicit throwing_destructor_state(
        int32& moves
    )
        : moves{&moves} {}
    throwing_destructor_state(const throwing_destructor_state&) = delete;
    throwing_destructor_state(
        throwing_destructor_state&& other
    ) noexcept
        : moves{other.moves} {
        ++*moves;
    }
    auto operator=(const throwing_destructor_state&) -> throwing_destructor_state& = delete;
    auto operator=(throwing_destructor_state&&) -> throwing_destructor_state&      = delete;
    ~throwing_destructor_state() noexcept(false)                                   = default;

    int32* moves;
};

struct byte_state_id {};

static_assert(!std::is_copy_constructible_v<owned_state>);
static_assert(!std::is_move_assignable_v<owned_state>);
static_assert(std::is_nothrow_move_constructible_v<owned_state>);
static_assert(!std::is_nothrow_move_constructible_v<throwing_move_state>);
static_assert(!std::is_nothrow_destructible_v<throwing_destructor_state>);

}  // namespace

TEST_CASE(
    "dormant identities leave normal registry queries until restored", "[ecs][dormancy]"
) {
    registry reg;
    const entity parked = reg.create();
    const entity active = reg.create();
    reg.add(parked, number_state{11});
    reg.add(parked, linked_state{active, 7});
    reg.add(active, number_state{29});
    REQUIRE(reg.deactivate(std::array{parked}));
    CHECK(reg.exists(parked));
    CHECK(reg.dormant(parked));
    CHECK_FALSE(reg.alive(parked));
    CHECK_FALSE(reg.has<number_state>(parked));
    CHECK(reg.try_get<number_state>(parked) == nullptr);
    CHECK(std::as_const(reg).try_get<linked_state>(parked) == nullptr);
    CHECK(reg.alive_entities() == std::vector{active});
    std::vector<uint32> components;
    reg.collect_components(parked, components);
    CHECK(components.empty());
    std::vector<entity> visited;
    reg.for_each<number_state>([&](entity owner, number_state& value) {
        visited.push_back(owner);
        CHECK(value.value == 29);
    });
    CHECK(visited == std::vector{active});
    for (const auto [owner, value] : reg.view<number_state>()) {
        CHECK(owner == active);
        CHECK(value.value == 29);
    }
    uint32 linked_count = 0;
    reg.for_each<number_state, linked_state>([&](entity, number_state&, linked_state&) {
        ++linked_count;
    });
    CHECK(linked_count == 0);
    REQUIRE(reg.reactivate(std::array{parked}));
    CHECK(reg.alive(parked));
    CHECK_FALSE(reg.dormant(parked));
    CHECK(reg.get<number_state>(parked).value == 11);
    CHECK(reg.get<linked_state>(parked).peer == active);
    CHECK(reg.get<linked_state>(parked).phase == 7);
    CHECK(reg.get<number_state>(active).value == 29);
}

TEST_CASE(
    "empty dormancy batches succeed and stale identities reject atomically", "[ecs][dormancy]"
) {
    registry reg;
    REQUIRE(reg.deactivate(std::span<const entity>{}));
    REQUIRE(reg.reactivate(std::span<const entity>{}));
    const entity active = reg.create();
    const entity stale  = reg.create();
    reg.add(active, number_state{41});
    reg.destroy(stale);
    const entity replacement = reg.create();
    REQUIRE(replacement.index == stale.index);
    REQUIRE(replacement.generation != stale.generation);
    entity invalid = stale;
    SECTION("stale generation") {}
    SECTION("invalid default identity") {
        invalid = invalid_entity;
    }
    const auto failed = reg.deactivate(std::array{active, invalid});
    REQUIRE_FALSE(failed);
    CHECK(failed.error() == dormancy_error::invalid_entity);
    CHECK(reg.alive(active));
    CHECK(reg.get<number_state>(active).value == 41);
    CHECK(reg.alive(replacement));
    REQUIRE(reg.deactivate(std::array{active}));
    const auto restored = reg.reactivate(std::array{active, invalid});
    REQUIRE_FALSE(restored);
    CHECK(restored.error() == dormancy_error::invalid_entity);
    CHECK(reg.dormant(active));
}

TEST_CASE(
    "duplicate dormancy batch members never move a component", "[ecs][dormancy]"
) {
    int32 destructions = 0;
    registry reg;
    const entity owner = reg.create();
    auto* pointer      = reg.emplace<owned_state>(owner, 13, destructions).value.get();
    const auto parked  = reg.deactivate(std::array{owner, owner});
    REQUIRE_FALSE(parked);
    CHECK(parked.error() == dormancy_error::duplicate_entity);
    REQUIRE(reg.alive(owner));
    CHECK(reg.get<owned_state>(owner).value.get() == pointer);
    REQUIRE(reg.deactivate(std::array{owner}));
    const auto restored = reg.reactivate(std::array{owner, owner});
    REQUIRE_FALSE(restored);
    CHECK(restored.error() == dormancy_error::duplicate_entity);
    CHECK(reg.dormant(owner));
    CHECK(destructions == 0);
    REQUIRE(reg.reactivate(std::array{owner}));
    CHECK(reg.get<owned_state>(owner).value.get() == pointer);
}

TEST_CASE(
    "mixed active and dormant batches preserve every prior state", "[ecs][dormancy]"
) {
    registry reg;
    const entity first  = reg.create();
    const entity second = reg.create();
    reg.add(first, number_state{17});
    reg.add(second, number_state{23});
    REQUIRE(reg.deactivate(std::array{second}));
    const auto parked = reg.deactivate(std::array{first, second});
    REQUIRE_FALSE(parked);
    CHECK(parked.error() == dormancy_error::wrong_state);
    CHECK(reg.alive(first));
    CHECK(reg.dormant(second));
    CHECK(reg.get<number_state>(first).value == 17);
    const auto restored = reg.reactivate(std::array{second, first});
    REQUIRE_FALSE(restored);
    CHECK(restored.error() == dormancy_error::wrong_state);
    CHECK(reg.alive(first));
    CHECK(reg.dormant(second));
    REQUIRE(reg.reactivate(std::array{second}));
    CHECK(reg.get<number_state>(second).value == 23);
}

TEST_CASE(
    "repeated dormancy preserves unique ownership and internal entity references", "[ecs][dormancy]"
) {
    int32 destructions = 0;
    {
        registry reg;
        const entity first    = reg.create();
        const entity neighbor = reg.create();
        const entity second   = reg.create();
        reg.emplace<owned_state>(first, 31, destructions);
        reg.emplace<owned_state>(neighbor, 47, destructions);
        reg.emplace<owned_state>(second, 59, destructions);
        reg.add(first, linked_state{second, 3});
        reg.add(second, linked_state{first, 5});
        const auto* first_pointer    = reg.get<owned_state>(first).value.get();
        const auto* neighbor_pointer = reg.get<owned_state>(neighbor).value.get();
        const auto* second_pointer   = reg.get<owned_state>(second).value.get();
        for (int32 cycle = 0; cycle < 5; ++cycle) {
            REQUIRE(reg.deactivate(std::array{first, second}));
            CHECK(reg.get<owned_state>(neighbor).value.get() == neighbor_pointer);
            CHECK(reg.get<owned_state>(neighbor).value->value == 47);
            CHECK(destructions == 0);
            REQUIRE(reg.reactivate(std::array{first, second}));
            CHECK(reg.get<owned_state>(first).value.get() == first_pointer);
            CHECK(reg.get<owned_state>(second).value.get() == second_pointer);
            CHECK(reg.get<linked_state>(first).peer == second);
            CHECK(reg.get<linked_state>(second).peer == first);
            CHECK(reg.get<linked_state>(first).phase == 3 + cycle);
            ++reg.get<linked_state>(first).phase;
        }
        CHECK(destructions == 0);
    }
    CHECK(destructions == 3);
}

TEST_CASE(
    "parking clears notifications and restoration publishes every returned component",
    "[ecs][dormancy]"
) {
    registry reg;
    const entity first    = reg.create();
    const entity second   = reg.create();
    const entity neighbor = reg.create();
    reg.add(first, number_state{1});
    reg.add(first, linked_state{second, 2});
    reg.add(second, linked_state{first, 3});
    reg.add(neighbor, number_state{4});
    for (const entity owner : {first, neighbor}) {
        reg.notify_changed<number_state>(owner);
        reg.request_change<number_state>(owner);
    }
    for (const entity owner : {first, second}) {
        reg.notify_changed<linked_state>(owner);
        reg.request_change<linked_state>(owner);
    }
    REQUIRE(reg.deactivate(std::array{first, second}));
    CHECK(reg.changed<number_state>() == std::vector{neighbor});
    CHECK(reg.requested<number_state>() == std::vector{neighbor});
    CHECK(reg.changed<linked_state>().empty());
    CHECK(reg.requested<linked_state>().empty());
    CHECK(reg.destroyed().empty());
    REQUIRE(reg.reactivate(std::array{first, second}));
    CHECK(std::ranges::contains(reg.changed<number_state>(), first));
    CHECK(std::ranges::contains(reg.requested<number_state>(), first));
    CHECK(std::ranges::contains(reg.changed<number_state>(), neighbor));
    for (const entity owner : {first, second}) {
        CHECK(std::ranges::contains(reg.changed<linked_state>(), owner));
        CHECK(std::ranges::contains(reg.requested<linked_state>(), owner));
        CHECK(reg.has<linked_state>(reg.get<linked_state>(owner).peer));
    }
    CHECK(reg.destroyed().empty());
}

TEST_CASE(
    "unsupported component relocation rejects the whole batch before moving ownership",
    "[ecs][dormancy]"
) {
    int32 destructions    = 0;
    int32 moves           = 0;
    int32 supported_moves = 0;
    registry reg;
    const entity first  = reg.create();
    const entity second = reg.create();
    auto* pointer = reg.emplace<owned_state>(first, 67, destructions, &supported_moves).value.get();
    SECTION("potentially throwing move constructor") {
        reg.emplace<throwing_move_state>(second, moves);
    }
    SECTION("potentially throwing destructor") {
        reg.emplace<throwing_destructor_state>(second, moves);
    }
    const auto parked = reg.deactivate(std::array{first, second});
    REQUIRE_FALSE(parked);
    CHECK(parked.error() == dormancy_error::unsupported_component);
    CHECK(reg.alive(first));
    CHECK(reg.alive(second));
    CHECK(reg.get<owned_state>(first).value.get() == pointer);
    CHECK(moves == 0);
    CHECK(supported_moves == 0);
    CHECK(destructions == 0);
}

TEST_CASE(
    "dynamic component dormancy preserves all bytes and its active neighbor", "[ecs][dormancy]"
) {
    registry reg;
    const entity first     = reg.create();
    const entity neighbor  = reg.create();
    constexpr uint32 bytes = 37;
    const uint32 id        = component_id_of<byte_state_id>();
    auto& pool             = reg.ensure_pool(id, {.size = bytes, .align = 1});
    std::array<uint8, bytes> expected;
    std::array<uint8, bytes> other;
    for (uint32 index = 0; index < bytes; ++index) {
        expected[index] = static_cast<uint8>(index * 7U + 3U);
        other[index]    = static_cast<uint8>(index * 3U + 11U);
    }
    std::memcpy(pool.emplace(first), expected.data(), bytes);
    std::memcpy(pool.emplace(neighbor), other.data(), bytes);
    REQUIRE(reg.deactivate(std::array{first}));
    CHECK(pool.get(first) == nullptr);
    REQUIRE(pool.get(neighbor) != nullptr);
    CHECK(std::memcmp(pool.get(neighbor), other.data(), bytes) == 0);
    REQUIRE(reg.reactivate(std::array{first}));
    REQUIRE(pool.get(first) != nullptr);
    CHECK(std::memcmp(pool.get(first), expected.data(), bytes) == 0);
    CHECK(std::memcmp(pool.get(neighbor), other.data(), bytes) == 0);
    CHECK(std::ranges::contains(reg.changed_set(id), first));
    CHECK(std::ranges::contains(reg.requested_set(id), first));
}

TEST_CASE(
    "a restoration conflict retains every archived member for a later retry", "[ecs][dormancy]"
) {
    int32 destructions = 0;
    registry reg;
    const entity first  = reg.create();
    const entity second = reg.create();
    reg.emplace<owned_state>(first, 71, destructions);
    reg.emplace<owned_state>(second, 73, destructions);
    reg.add(second, number_state{79});
    const auto* first_pointer  = reg.get<owned_state>(first).value.get();
    const auto* second_pointer = reg.get<owned_state>(second).value.get();
    REQUIRE(reg.deactivate(std::array{first, second}));
    reg.pool_of<number_state>().emplace(second, number_state{83});
    const auto restored = reg.reactivate(std::array{first, second});
    REQUIRE_FALSE(restored);
    CHECK(restored.error() == dormancy_error::component_conflict);
    CHECK(reg.dormant(first));
    CHECK(reg.dormant(second));
    CHECK(reg.try_get<owned_state>(first) == nullptr);
    REQUIRE(reg.try_get<number_state>(second) != nullptr);
    CHECK(reg.get<number_state>(second).value == 83);
    CHECK(destructions == 0);
    CHECK(reg.pool_of<number_state>().get(second)->value == 83);
    reg.pool_of<number_state>().remove(second);
    REQUIRE(reg.reactivate(std::array{first, second}));
    CHECK(reg.get<owned_state>(first).value.get() == first_pointer);
    CHECK(reg.get<owned_state>(second).value.get() == second_pointer);
    CHECK(reg.get<number_state>(second).value == 79);
}

TEST_CASE(
    "ordinary component removal cannot erase a dormant archive", "[ecs][dormancy]"
) {
    int32 destructions = 0;
    registry reg;
    const entity owner = reg.create();
    auto* pointer      = reg.emplace<owned_state>(owner, 89, destructions).value.get();
    reg.add(owner, number_state{97});
    REQUIRE(reg.deactivate(std::array{owner}));
    reg.remove<owned_state>(owner);
    reg.batch_remove<number_state>(std::vector{owner});
    reg.remove_all(owner);
    CHECK(reg.dormant(owner));
    CHECK(destructions == 0);
    REQUIRE(reg.reactivate(std::array{owner}));
    CHECK(reg.get<owned_state>(owner).value.get() == pointer);
    CHECK(reg.get<number_state>(owner).value == 97);
}

TEST_CASE(
    "destroying dormant ownership releases it once and invalidates its generation",
    "[ecs][dormancy]"
) {
    int32 destructions = 0;
    {
        registry reg;
        const entity owner    = reg.create();
        const entity neighbor = reg.create();
        reg.emplace<owned_state>(owner, 101, destructions);
        reg.add(neighbor, number_state{103});
        REQUIRE(reg.deactivate(std::array{owner}));
        reg.destroy(owner);
        CHECK(destructions == 1);
        CHECK_FALSE(reg.exists(owner));
        CHECK_FALSE(reg.alive(owner));
        CHECK_FALSE(reg.dormant(owner));
        CHECK(reg.destroyed() == std::vector{owner});
        const entity replacement = reg.create();
        REQUIRE(replacement.index == owner.index);
        CHECK(replacement.generation != owner.generation);
        CHECK(reg.alive(replacement));
        CHECK_FALSE(reg.has<owned_state>(replacement));
        const auto restored = reg.reactivate(std::array{owner});
        REQUIRE_FALSE(restored);
        CHECK(restored.error() == dormancy_error::invalid_entity);
        CHECK(reg.get<number_state>(neighbor).value == 103);
    }
    CHECK(destructions == 1);
}

TEST_CASE(
    "serial singleton dormancy grows storage with amortized ownership relocation", "[ecs][dormancy]"
) {
    constexpr uint32 count = 512;
    int32 destructions     = 0;
    int32 relocations      = 0;
    {
        registry reg;
        reg.reserve<owned_state>(count);
        std::array<entity, count> owners;
        std::array<const owned_value*, count> pointers;
        for (uint32 index = 0; index < count; ++index) {
            owners[index] = reg.create();
            pointers[index] =
                reg.emplace<owned_state>(
                       owners[index], static_cast<int32>(index), destructions, &relocations
                )
                    .value.get();
        }
        relocations = 0;
        for (const entity owner : owners) {
            REQUIRE(reg.deactivate(std::array{owner}));
        }
        CHECK(relocations < static_cast<int32>(count * 16U));
        CHECK(destructions == 0);
        for (uint32 index = 0; index < count; ++index) {
            REQUIRE(reg.reactivate(std::array{owners[index]}));
            const auto& value = reg.get<owned_state>(owners[index]).value;
            CHECK(value.get() == pointers[index]);
            CHECK(value->value == static_cast<int32>(index));
        }
        CHECK(relocations < static_cast<int32>(count * 16U));
        CHECK(destructions == 0);
    }
    CHECK(destructions == static_cast<int32>(count));
}

TEST_CASE(
    "entity pool dormancy reserves an identity until its actual destruction", "[ecs][dormancy]"
) {
    entity_pool pool;
    const entity owner = pool.create();
    pool.deactivate(owner);
    CHECK(pool.exists(owner));
    CHECK(pool.dormant(owner));
    CHECK_FALSE(pool.has(owner));
    const entity neighbor = pool.create();
    CHECK(neighbor.index != owner.index);
    CHECK(pool.alive_entities() == std::vector{neighbor});
    pool.reactivate(owner);
    CHECK(pool.has(owner));
    CHECK_FALSE(pool.dormant(owner));
    pool.deactivate(owner);
    pool.destroy(owner);
    CHECK_FALSE(pool.exists(owner));
    const entity replacement = pool.create();
    CHECK(replacement.index == owner.index);
    CHECK(replacement.generation != owner.generation);
}
