#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world;

using namespace vw;
using vw::ecs::coord_map;

namespace {

template <typename Key, typename Value>
concept supported_coord_map = requires { typename coord_map<Key, Value>; };

static_assert(supported_coord_map<vec2i, int32>);
static_assert(supported_coord_map<vec3i, std::vector<int32>>);
static_assert(supported_coord_map<vec3i, std::unique_ptr<int32>>);
static_assert(!supported_coord_map<int32, int32>);
static_assert(!supported_coord_map<vec2i, bool>);
static_assert(!supported_coord_map<vec2i, int32&>);
static_assert(!supported_coord_map<vec2i, std::mutex>);
static_assert(std::is_copy_constructible_v<coord_map<vec2i, int32>>);
static_assert(std::is_copy_assignable_v<coord_map<vec2i, int32>>);
static_assert(!std::is_copy_constructible_v<coord_map<vec3i, std::unique_ptr<int32>>>);
static_assert(!std::is_copy_assignable_v<coord_map<vec3i, std::unique_ptr<int32>>>);
static_assert(std::is_nothrow_move_constructible_v<coord_map<vec3i, std::unique_ptr<int32>>>);
static_assert(std::is_nothrow_move_assignable_v<coord_map<vec3i, std::unique_ptr<int32>>>);

struct address_protected_value {
    int32 value = 0;

    auto operator&() -> address_protected_value*             = delete;
    auto operator&() const -> const address_protected_value* = delete;
};

struct counted_payload {
    int32* destroyed;
    int32 value;

    counted_payload(
        int32& counter, int32 given
    )
        : destroyed(&counter), value(given) {}

    ~counted_payload() {
        ++*destroyed;
    }
};

template <typename Key, typename Value>
auto check_empty(
    const coord_map<Key, Value>& held, const Key& key
) -> void {
    CHECK(held.size() == 0);
    CHECK_FALSE(held.contains(key));
    CHECK(held.find(key) == nullptr);
    uint32 visited = 0;
    held.for_each([&](const Key&, const Value&) { ++visited; });
    CHECK(visited == 0);
}

}  // namespace

TEST_CASE(
    "a coord map finds what was put and forgets what was erased", "[coord_map]"
) {
    coord_map<vec3i, int32> held;
    CHECK(held.find({0, 0, 0}) == nullptr);

    auto [value, made] = held.try_emplace({1, -2, 3});
    REQUIRE(made);
    *value = 7;
    CHECK(*held.find({1, -2, 3}) == 7);
    CHECK_FALSE(held.try_emplace({1, -2, 3}).second);
    CHECK(held.size() == 1);

    CHECK(held.erase({1, -2, 3}));
    CHECK_FALSE(held.erase({1, -2, 3}));
    CHECK(held.find({1, -2, 3}) == nullptr);
    CHECK(held.size() == 0);
}

TEST_CASE(
    "a coord map agrees with an ordered map through growth and erasure", "[coord_map]"
) {
    std::mt19937 dice{5U};
    std::uniform_int_distribution<int32> near{-12, 12};
    std::uniform_int_distribution<int32> act{0, 2};
    coord_map<vec3i, int32> held;
    std::map<std::tuple<int32, int32, int32>, int32> truth;

    for (int32 step = 0; step < 20000; ++step) {
        const vec3i at{near(dice), near(dice) / 4, near(dice)};
        const auto key        = std::tuple{at.x, at.y, at.z};
        const int32 operation = act(dice);
        if (operation == 0) {
            CHECK(held.erase(at) == (truth.erase(key) == 1));
        } else if (operation == 1) {
            auto [value, made] = held.try_emplace(at);
            CHECK(made == !truth.contains(key));
            *value     = step;
            truth[key] = step;
        } else {
            const auto expected = truth.find(key);
            const auto* found   = held.find(at);
            REQUIRE((found != nullptr) == (expected != truth.end()));
            if (found != nullptr) {
                CHECK(*found == expected->second);
            }
        }
        CHECK(held.size() == truth.size());
        CHECK(held.contains(at) == truth.contains(key));
    }

    CHECK(held.size() == truth.size());
    for (const auto& [key, value] : truth) {
        const int32* found = held.find({std::get<0>(key), std::get<1>(key), std::get<2>(key)});
        REQUIRE(found != nullptr);
        CHECK(*found == value);
    }
    uint32 visited = 0;
    held.for_each([&](const vec3i& at, int32 value) {
        ++visited;
        CHECK(truth.at({at.x, at.y, at.z}) == value);
    });
    CHECK(visited == truth.size());
}

TEST_CASE(
    "a coord map keeps the buffer of a moved value", "[coord_map]"
) {
    coord_map<vec2i, std::vector<int32>> columns;
    *columns.try_emplace({0, 0}).first = {1, 2, 3};
    const int32* first                 = columns.find({0, 0})->data();
    for (int32 x = 1; x < 200; ++x) {
        *columns.try_emplace({x, -x}).first = {x};
    }
    CHECK(columns.find({0, 0})->data() == first);
    CHECK(*columns.find({0, 0}) == std::vector<int32>{1, 2, 3});
}

TEST_CASE(
    "a coord map returns real pointers when values forbid address operators", "[coord_map]"
) {
    coord_map<vec2i, address_protected_value> held;
    constexpr vec2i key{7, 0};
    auto [first, inserted] = held.try_emplace(key);
    REQUIRE(inserted);
    REQUIRE(first != nullptr);
    first->value = 91;

    const auto [duplicate, repeated] = held.try_emplace(key);
    CHECK_FALSE(repeated);
    CHECK(duplicate == first);
    CHECK(held.find(key) == first);
    CHECK(std::as_const(held).find(key) == first);

    for (int32 index = 100; index < 116; ++index) {
        auto [value, made] = held.try_emplace({index, -index});
        REQUIRE(made);
        value->value = index;
    }
    REQUIRE(held.erase({100, -100}));
    CHECK_FALSE(held.contains({100, -100}));
    for (int32 index = 101; index < 116; ++index) {
        const auto* found = std::as_const(held).find({index, -index});
        REQUIRE(found != nullptr);
        CHECK(found->value == index);
    }
    const auto* preserved = std::as_const(held).find(key);
    REQUIRE(preserved != nullptr);
    CHECK(preserved->value == 91);
    CHECK(held.find(key) == preserved);
    CHECK(held.erase(key));
    CHECK(held.find(key) == nullptr);
}

TEST_CASE(
    "a coord map move constructor leaves its source reusable", "[coord_map]"
) {
    coord_map<vec3i, std::unique_ptr<int32>> source;
    constexpr vec3i key{3, -7, 11};
    *source.try_emplace(key).first = std::make_unique<int32>(42);
    const int32* payload           = source.find(key)->get();

    auto destination = std::move(source);
    REQUIRE(destination.find(key) != nullptr);
    CHECK(destination.find(key)->get() == payload);
    CHECK(**destination.find(key) == 42);
    check_empty(source, key);
    CHECK(source.find(key) == nullptr);
    CHECK_FALSE(source.erase(key));

    auto [value, inserted] = source.try_emplace(key);
    REQUIRE(inserted);
    *value = std::make_unique<int32>(99);
    CHECK(**source.find(key) == 99);
    CHECK(**destination.find(key) == 42);
    CHECK(source.erase(key));
    check_empty(source, key);

    auto empty = std::move(source);
    check_empty(source, key);
    check_empty(empty, key);
    REQUIRE(source.try_emplace(key).second);
    REQUIRE(empty.try_emplace(key).second);
}

TEST_CASE(
    "a coord map move assignment releases old values and leaves its source reusable", "[coord_map]"
) {
    int32 destroyed = 0;
    {
        coord_map<vec2i, std::unique_ptr<counted_payload>> source;
        coord_map<vec2i, std::unique_ptr<counted_payload>> destination;
        constexpr vec2i incoming{4, -8};
        constexpr vec2i old{-3, 9};
        *source.try_emplace(incoming).first = std::make_unique<counted_payload>(destroyed, 17);
        *destination.try_emplace(old).first = std::make_unique<counted_payload>(destroyed, 23);
        const auto* payload                 = source.find(incoming)->get();

        destination = std::move(source);
        CHECK(destroyed == 1);
        CHECK(destination.size() == 1);
        CHECK_FALSE(destination.contains(old));
        REQUIRE(destination.find(incoming) != nullptr);
        CHECK(destination.find(incoming)->get() == payload);
        CHECK((*destination.find(incoming))->value == 17);
        check_empty(source, incoming);
        CHECK_FALSE(source.erase(incoming));
        *source.try_emplace(old).first = std::make_unique<counted_payload>(destroyed, 31);
        CHECK((*source.find(old))->value == 31);

        auto& same  = destination;
        destination = std::move(same);
        CHECK(destroyed == 1);
        REQUIRE(destination.find(incoming) != nullptr);
        CHECK(destination.find(incoming)->get() == payload);

        coord_map<vec2i, std::unique_ptr<counted_payload>> empty;
        destination = std::move(empty);
        CHECK(destroyed == 2);
        check_empty(destination, incoming);
        check_empty(empty, incoming);
        REQUIRE(empty.try_emplace(incoming).second);
    }
    CHECK(destroyed == 3);
}

TEST_CASE(
    "a coord map copies independent values", "[coord_map]"
) {
    coord_map<vec2i, std::vector<int32>> original;
    constexpr vec2i key{-12, 19};
    *original.try_emplace(key).first = {1, 2, 3};

    auto copied = original;
    coord_map<vec2i, std::vector<int32>> assigned;
    *assigned.try_emplace({8, 8}).first = {99};
    assigned                            = original;
    copied.find(key)->push_back(4);
    assigned.find(key)->push_back(5);
    CHECK(*original.find(key) == std::vector<int32>{1, 2, 3});
    CHECK(*copied.find(key) == std::vector<int32>{1, 2, 3, 4});
    CHECK(*assigned.find(key) == std::vector<int32>{1, 2, 3, 5});
    CHECK_FALSE(assigned.contains({8, 8}));
    CHECK(original.erase(key));
    CHECK(copied.contains(key));
    CHECK(assigned.contains(key));
}

TEST_CASE(
    "a coord map accepts a new key from its own values while growing", "[coord_map]"
) {
    coord_map<vec2i, vec2i> held;
    for (int32 index = 0; index < 8; ++index) {
        *held.try_emplace({index, index + 1}).first = {1000 + index, -1000 - index};
    }
    const auto* aliased = held.find({0, 1});
    REQUIRE(aliased != nullptr);
    const vec2i key = *aliased;
    REQUIRE_FALSE(held.contains(key));

    auto [value, inserted] = held.try_emplace(*aliased);
    REQUIRE(inserted);
    *value = {-42, 42};
    CHECK(held.size() == 9);
    REQUIRE(held.find(key) != nullptr);
    CHECK(*held.find(key) == vec2i{-42, 42});
    CHECK_FALSE(held.try_emplace(key).second);
    for (int32 index = 0; index < 8; ++index) {
        const auto* found = held.find({index, index + 1});
        REQUIRE(found != nullptr);
        CHECK(*found == vec2i{1000 + index, -1000 - index});
    }
}

TEST_CASE(
    "a coord map erases wrapped collision chains without losing neighbors", "[coord_map]"
) {
    constexpr std::array<vec2i, 6> keys{{{7, 0}, {14, 0}, {22, 0}, {40, 0}, {63, 0}, {78, 0}}};
    for (const uint32 erased : {0U, 2U, 5U}) {
        CAPTURE(erased);
        coord_map<vec2i, int32> held;
        for (uint32 index = 0; index < keys.size(); ++index) {
            *held.try_emplace(keys[index]).first = static_cast<int32>(index) + 100;
        }
        REQUIRE(held.erase(keys[erased]));
        CHECK_FALSE(held.contains(keys[erased]));
        CHECK(held.size() == keys.size() - 1);
        for (uint32 index = 0; index < keys.size(); ++index) {
            if (index == erased) {
                continue;
            }
            const auto* found = held.find(keys[index]);
            REQUIRE(found != nullptr);
            CHECK(*found == static_cast<int32>(index) + 100);
        }
        auto [value, inserted] = held.try_emplace(keys[erased]);
        REQUIRE(inserted);
        *value = -1;
        CHECK(*held.find(keys[erased]) == -1);
    }
}

TEST_CASE(
    "a coord map preserves an entry at home while shifting a wrapped chain", "[coord_map]"
) {
    coord_map<vec2i, int32> held;
    constexpr std::array<vec2i, 4> keys{{{7, 0}, {14, 0}, {3, 0}, {22, 0}}};
    for (uint32 index = 0; index < keys.size(); ++index) {
        *held.try_emplace(keys[index]).first = static_cast<int32>(index);
    }
    REQUIRE(held.erase(keys[0]));
    for (uint32 index = 1; index < keys.size(); ++index) {
        const auto* found = held.find(keys[index]);
        REQUIRE(found != nullptr);
        CHECK(*found == static_cast<int32>(index));
    }
    REQUIRE(held.erase(keys[2]));
    CHECK(held.contains(keys[1]));
    CHECK(held.contains(keys[3]));
}

TEST_CASE(
    "a coord map distinguishes signed coordinate extremes", "[coord_map]"
) {
    constexpr int32 low  = std::numeric_limits<int32>::min();
    constexpr int32 high = std::numeric_limits<int32>::max();
    constexpr std::array<vec3i, 5> keys{
        {{low, high, -1}, {high, low, 0}, {-1, -1, -1}, {0, 0, 0}, {high, high, high}}
    };
    coord_map<vec3i, int32> held;
    for (uint32 index = 0; index < keys.size(); ++index) {
        auto [value, inserted] = held.try_emplace(keys[index]);
        REQUIRE(inserted);
        *value = static_cast<int32>(index);
    }
    CHECK(held.size() == keys.size());
    for (uint32 index = 0; index < keys.size(); ++index) {
        const auto* found = held.find(keys[index]);
        REQUIRE(found != nullptr);
        CHECK(*found == static_cast<int32>(index));
    }
    REQUIRE(held.erase(keys[1]));
    CHECK_FALSE(held.contains(keys[1]));
    CHECK(held.contains(keys[0]));
    CHECK(held.contains(keys[4]));
}
