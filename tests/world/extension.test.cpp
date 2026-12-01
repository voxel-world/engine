#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

struct tick_journal {
    std::vector<std::string_view> ticks;
    std::vector<float32> removed_charges;
    uint32 added    = 0;
    uint32 shutdown = 0;
    uint32 deleted  = 0;
};

struct charge_component final {
    float32 amount = 0.0F;
};

struct heat_component final {
    float32 degrees = 0.0F;
};

class first_before_system final {
public:
    static constexpr std::string_view system_name = "first_before";

    first_before_system(
        world&, tick_journal& journal
    )
        : journal_{&journal} {}

    auto update(
        float32
    ) -> void {
        journal_->ticks.push_back(system_name);
    }

private:
    tick_journal* journal_;
};

class second_before_system final {
public:
    static constexpr std::string_view system_name = "second_before";

    second_before_system(
        world& w, tick_journal& journal
    )
        : world_{&w}, journal_{&journal} {}

    auto update(
        float32
    ) -> void {
        journal_->ticks.push_back(system_name);
        if (pushed_.is_valid()) {
            world_->edit<ecs::transform_component>(pushed_).translate(vec3f{1.0F, 0.0F, 0.0F});
        }
    }

    auto push(
        entity ent
    ) -> void {
        pushed_ = ent;
    }

private:
    world* world_;
    tick_journal* journal_;
    entity pushed_ = invalid_entity;
};

class after_system final {
public:
    static constexpr std::string_view system_name = "after";

    after_system(
        world& w, tick_journal& journal
    )
        : world_{&w}, journal_{&journal} {}

    auto update(
        float32
    ) -> void {
        journal_->ticks.push_back(system_name);
        moved_this_tick_ = world_->changed<transform_component>().size();
    }

    [[nodiscard]] auto moved_this_tick() const -> std::size_t {
        return moved_this_tick_;
    }

private:
    world* world_;
    tick_journal* journal_;
    std::size_t moved_this_tick_ = 0;
};

class staged_system final {
public:
    static constexpr std::string_view system_name = "staged";

    staged_system(
        world&, tick_journal& journal
    )
        : journal_{&journal} {}

    auto update(
        float32
    ) -> void {
        journal_->ticks.push_back(system_name);
    }

private:
    tick_journal* journal_;
};

template <int32 N>
struct farewell_resource final {
    explicit farewell_resource(
        std::vector<int32>& said
    )
        : said_{&said} {}
    ~farewell_resource() {
        said_->push_back(N);
    }

    farewell_resource(const farewell_resource&)                    = delete;
    auto operator=(const farewell_resource&) -> farewell_resource& = delete;

private:
    std::vector<int32>* said_;
};

template <typename W, typename C>
concept editable_through = requires(W& w, entity e) { w.template edit<C>(e); };

struct output_probe_component final {
    using written_by = staged_system;

    float32 value = 0.0F;
};

class charge_system final {
public:
    static constexpr std::string_view system_name = "charge";

    using observed_components = component_list<charge_component>;

    charge_system(
        world& w, tick_journal& journal
    )
        : world_{&w}, journal_{&journal} {}

    ~charge_system() {
        ++journal_->deleted;
    }

    charge_system(const charge_system&)                    = delete;
    auto operator=(const charge_system&) -> charge_system& = delete;

    auto update(
        float32
    ) -> void {}

    auto shutdown() -> void {
        ++journal_->shutdown;
    }

    auto set_amount(
        entity ent, float32 amount
    ) -> void {
        world_->edit<charge_component>(ent).amount = amount;
        world_->registry().notify_changed<charge_component>(ent);
    }

    template <std::same_as<charge_component> C>
    auto on_add(
        entity
    ) -> void {
        ++journal_->added;
    }

    template <std::same_as<charge_component> C>
    auto on_remove(
        entity ent
    ) -> void {
        journal_->removed_charges.push_back(world_->get<charge_component>(ent).amount);
    }

private:
    world* world_;
    tick_journal* journal_;
};

class charge_reader_system final {
public:
    static constexpr std::string_view system_name = "charge_reader";

    explicit charge_reader_system(
        world& w
    )
        : world_{&w} {}

    auto update(
        float32
    ) -> void {
        seen_ = world_->changed<charge_component>().size();
    }

    [[nodiscard]] auto seen() const -> std::size_t {
        return seen_;
    }

private:
    world* world_;
    std::size_t seen_ = 0;
};

class charge_writer_system final {
public:
    static constexpr std::string_view system_name = "charge_writer";

    explicit charge_writer_system(
        world& w
    )
        : world_{&w} {}

    auto update(
        float32
    ) -> void {
        if (target_.is_valid()) {
            world_->registry().notify_changed<charge_component>(target_);
        }
    }

    auto aim(
        entity ent
    ) -> void {
        target_ = ent;
    }

private:
    world* world_;
    entity target_ = invalid_entity;
};

class heat_system final {
public:
    static constexpr std::string_view system_name = "heat";

    using observed_components = component_list<heat_component>;

    explicit heat_system(
        world&
    ) {}

    auto update(
        float32
    ) -> void {}

    template <std::same_as<heat_component> C>
    auto on_add(
        entity
    ) -> void {}
};

}  // namespace

TEST_CASE(
    "added systems tick around the engine in the order they were added", "[world][ext]"
) {
    tick_journal journal;
    world w;

    auto& after  = w.add_system<after_system>(tick_stage::react, journal);
    auto& first  = w.add_system<first_before_system>(tick_stage::intent, journal);
    auto& second = w.add_system<second_before_system>(tick_stage::intent, journal);
    static_cast<void>(first);

    const auto ent = w.create().with<transform_component>().get_entity();
    w.step();
    w.update(0.0F);

    second.push(ent);
    journal.ticks.clear();
    w.step();

    REQUIRE(
        journal.ticks == std::vector<std::string_view>{"first_before", "second_before", "after"}
    );
    REQUIRE(after.moved_this_tick() == 1);
    REQUIRE(w.get<transform_component>(ent).get_position().x == 1.0F);
    REQUIRE(w.registry().late_changes().empty());
}

TEST_CASE(
    "an added system is reachable by its type", "[world][ext]"
) {
    tick_journal journal;
    world w;

    REQUIRE(w.try_system<after_system>() == nullptr);
    REQUIRE(w.try_system<transform_system>() == &w.system<transform_system>());

    auto& added = w.add_system<after_system>(tick_stage::react, journal);

    REQUIRE(&w.system<after_system>() == &added);
    REQUIRE(w.try_system<after_system>() == &added);
    REQUIRE(&std::as_const(w).system<after_system>() == &added);
}

TEST_CASE(
    "a system cannot be added to the same world twice", "[world][ext]"
) {
    tick_journal journal;
    world w;

    w.add_system<after_system>(tick_stage::react, journal);
    REQUIRE_THROWS_AS(w.add_system<after_system>(tick_stage::intent, journal), std::logic_error);

    world other;
    REQUIRE_NOTHROW(other.add_system<after_system>(tick_stage::react, journal));
}

TEST_CASE(
    "an added system hears its components come and go", "[world][ext]"
) {
    tick_journal journal;
    {
        world w;
        auto& charges = w.add_system<charge_system>(tick_stage::react, journal);

        const auto kept    = w.create().with<charge_component>().get_entity();
        const auto dropped = w.create().with<charge_component>().get_entity();
        const auto killed  = w.create().with<charge_component>().get_entity();
        REQUIRE(journal.added == 3);

        charges.set_amount(kept, 1.0F);
        charges.set_amount(dropped, 2.0F);
        charges.set_amount(killed, 3.0F);

        w.modify(dropped).without<charge_component>();
        REQUIRE(journal.removed_charges == std::vector<float32>{2.0F});

        w.destroy(killed);
        REQUIRE(journal.removed_charges == std::vector<float32>{2.0F, 3.0F});

        const auto batch = w.batch_create(2).with<charge_component>().release_entities();
        REQUIRE(journal.added == 5);
        w.batch_modify(batch).without<charge_component>();
        REQUIRE(journal.removed_charges.size() == 4);

        REQUIRE(journal.shutdown == 0);
        REQUIRE(journal.deleted == 0);
    }

    REQUIRE(journal.removed_charges.size() == 5);
    REQUIRE(journal.removed_charges.back() == 1.0F);
    REQUIRE(journal.shutdown == 1);
    REQUIRE(journal.deleted == 1);
}

TEST_CASE(
    "an observing system must be added before its component is in use", "[world][ext]"
) {
    world w;
    static_cast<void>(w.create().with<heat_component>().get_entity());

    REQUIRE_THROWS_AS(w.add_system<heat_system>(tick_stage::react), std::logic_error);
}

TEST_CASE(
    "a change is seen in the same tick by a system that runs later", "[world][ext]"
) {
    world w;
    auto& writer = w.add_system<charge_writer_system>(tick_stage::intent);
    auto& reader = w.add_system<charge_reader_system>(tick_stage::react);

    const auto ent = w.create().with<charge_component>().get_entity();
    writer.aim(ent);
    w.step();

    REQUIRE(reader.seen() == 1);
    REQUIRE(w.registry().late_changes().empty());

    w.update(0.0F);
    writer.aim(invalid_entity);
    w.step();

    REQUIRE(reader.seen() == 0);
}

TEST_CASE(
    "a reader that runs before the writer is reported", "[world][ext]"
) {
    world w;
    auto& reader = w.add_system<charge_reader_system>(tick_stage::intent);
    auto& writer = w.add_system<charge_writer_system>(tick_stage::react);

    const auto ent = w.create().with<charge_component>().get_entity();
    writer.aim(ent);
    w.step();
    w.update(0.0F);
    w.step();

    REQUIRE(reader.seen() == 0);

    const auto late = w.registry().late_changes();
    REQUIRE(late.size() == 1);
    REQUIRE(late.front().component_id == component_id_of<charge_component>());
    REQUIRE(late.front().reader != late.front().writer);
}

TEST_CASE(
    "added systems report their timing in tick order", "[world][ext]"
) {
    tick_journal journal;
    world w;

    w.add_system<after_system>(tick_stage::react, journal);
    w.add_system<first_before_system>(tick_stage::intent, journal);
    w.step();

    const auto timings = w.get_system_timings();
    const auto at      = [&](std::string_view name) -> std::ptrdiff_t {
        return std::ranges::find(timings, name, &system_timing::name) - timings.begin();
    };

    REQUIRE(at("first_before") < at("physics"));
    REQUIRE(at("physics") < at("after"));
    REQUIRE(at("after") < at("world_grid"));
    REQUIRE(timings[at("first_before")].stage == tick_stage::intent);
    REQUIRE(timings[at("after")].stage == tick_stage::react);
    for (const auto& timing : timings) {
        REQUIRE(timing.ms >= 0.0F);
    }
}

TEST_CASE(
    "a system joins any stage, engine systems included", "[world][ext]"
) {
    tick_journal journal;
    world w;

    w.add_system<after_system>(tick_stage::react, journal);
    w.add_system<staged_system>(tick_stage::post_physics, journal);
    w.add_system<first_before_system>(tick_stage::intent, journal);
    w.step();

    REQUIRE(journal.ticks == std::vector<std::string_view>{"first_before", "staged", "after"});

    const auto timings = w.get_system_timings();
    const auto at      = [&](std::string_view name) -> std::ptrdiff_t {
        return std::ranges::find(timings, name, &system_timing::name) - timings.begin();
    };
    REQUIRE(at("physics") < at("staged"));
    REQUIRE(at("staged") < at("transform"));
    REQUIRE(timings[at("staged")].stage == tick_stage::post_physics);
    REQUIRE(timings[at("physics")].stage == tick_stage::simulate);
    REQUIRE(timings[at("transform")].stage == tick_stage::pose);
    REQUIRE(timings[at("world_grid")].stage == tick_stage::stream);
}

TEST_CASE(
    "a resource is kept by its type and added once", "[world][resource]"
) {
    world w;

    REQUIRE(w.try_resource<tick_journal>() == nullptr);
    REQUIRE(
        ::vw::content::model_diagnostics::inspect(w.system<model_system>().store())
            .published_models == 0
    );

    auto& journal = w.add_resource<tick_journal>();
    journal.added = 7;
    REQUIRE(&w.resource<tick_journal>() == &journal);
    REQUIRE(std::as_const(w).try_resource<tick_journal>()->added == 7);
    REQUIRE_THROWS_AS(w.add_resource<tick_journal>(), std::logic_error);
}

TEST_CASE(
    "resources are destroyed in reverse order of adding", "[world][resource]"
) {
    std::vector<int32> said;
    tick_journal journal;
    {
        world w;
        w.add_system<charge_system>(tick_stage::react, journal);
        w.add_resource<farewell_resource<1>>(said);
        w.add_resource<farewell_resource<2>>(said);
    }
    REQUIRE(journal.deleted == 1);
    REQUIRE(said == std::vector<int32>{2, 1});
}

TEST_CASE(
    "an edit of a watched component is a request to its owner", "[world][edit]"
) {
    world w;
    const auto ent = w.create().with<transform_component>().with<charge_component>().get_entity();
    w.step();
    w.update(0.0F);
    REQUIRE(w.registry().requested<transform_component>().empty());

    w.edit<charge_component>(ent).amount = 2.0F;
    REQUIRE(w.get<charge_component>(ent).amount == 2.0F);
    REQUIRE(w.registry().requested<charge_component>().empty());

    static_cast<void>(w.edit<transform_component>(ent));
    REQUIRE(w.registry().requested<transform_component>().size() == 1);
    w.step();
    w.update(0.0F);
    REQUIRE(w.registry().requested<transform_component>().empty());

    w.for_each<transform_component>([](entity, const transform_component&) {});
    REQUIRE(w.registry().requested<transform_component>().empty());
    w.for_each<edit<transform_component>>([](entity, transform_component&) {});
    REQUIRE(w.registry().requested<transform_component>().size() == 1);
}

TEST_CASE(
    "an output component is not edited from outside", "[world][edit]"
) {
    STATIC_REQUIRE(system_output<output_probe_component>);
    STATIC_REQUIRE_FALSE(editable_through<world, output_probe_component>);
    STATIC_REQUIRE(editable_through<world, charge_component>);
    STATIC_REQUIRE_FALSE(editable_through<const world, charge_component>);
}

TEST_CASE(
    "a system can run immediately before an installed system in the same stage", "[world][ext]"
) {
    tick_journal journal;
    world w;
    w.add_system<first_before_system>(tick_stage::intent, journal);
    w.add_system<after_system>(tick_stage::intent, journal);
    w.add_system_before<second_before_system, after_system>(tick_stage::intent, journal);
    w.step();

    REQUIRE(
        journal.ticks == std::vector<std::string_view>{"first_before", "second_before", "after"}
    );
    const auto timings = w.get_system_timings();
    const auto before  = std::ranges::find(timings, "second_before", &system_timing::name);
    const auto anchor  = std::ranges::find(timings, "after", &system_timing::name);
    REQUIRE(before != timings.end());
    REQUIRE(anchor != timings.end());
    CHECK(before + 1 == anchor);
    CHECK(before->stage == tick_stage::intent);
}

TEST_CASE(
    "invalid system insertion anchors leave registration and construction untouched", "[world][ext]"
) {
    tick_journal journal;
    world w;
    SECTION("the anchor is missing") {}
    SECTION("the anchor belongs to another stage") {
        w.add_system<after_system>(tick_stage::react, journal);
    }
    const auto installed = w.get_system_timings().size();
    REQUIRE_THROWS_AS(
        (w.add_system_before<charge_system, after_system>(tick_stage::intent, journal)),
        std::logic_error
    );
    CHECK(w.try_system<charge_system>() == nullptr);
    CHECK(w.get_system_timings().size() == installed);
    CHECK(journal.deleted == 0);
    w.add_system<charge_system>(tick_stage::intent, journal);
    CHECK(w.try_system<charge_system>() != nullptr);
    w.step();
}

namespace {

struct notification_probe final {};

class notification_writer final {
public:
    static constexpr std::string_view system_name = "notification_writer";

    explicit notification_writer(
        world& value
    )
        : world_{&value} {}

    auto update(
        float32
    ) -> void {
        if (calls < targets.size()) {
            const entity target = targets[calls];
            if (destroy_targets) {
                world_->destroy(target);
            } else {
                world_->registry().notify_changed<notification_probe>(target);
            }
        }
        ++calls;
    }

    std::vector<entity> targets;
    uint32 calls         = 0;
    bool destroy_targets = false;

private:
    world* world_;
};

}  // namespace

TEST_CASE(
    "initial world notifications survive the first update and expire at the next",
    "[world][notifications]"
) {
    world w;
    const entity ent = w.create().get_entity();
    w.registry().notify_changed<notification_probe>(ent);
    REQUIRE(w.changed<notification_probe>() == std::vector{ent});

    w.update(0.0F);
    CHECK(w.tick_count() == 0);
    CHECK(w.changed<notification_probe>() == std::vector{ent});

    w.update(0.0F);
    CHECK(w.changed<notification_probe>().empty());
}

TEST_CASE(
    "world notifications emitted after update remain visible and survive processing",
    "[world][notifications]"
) {
    world w;
    const entity ent = w.create().get_entity();
    w.update(0.0F);
    for (uint32 repetition = 0; repetition < 3; ++repetition) {
        w.registry().notify_changed<notification_probe>(ent);
    }
    REQUIRE(w.changed<notification_probe>() == std::vector{ent});

    w.update(0.0F);
    CHECK(w.changed<notification_probe>() == std::vector{ent});
    w.update(0.0F);
    CHECK(w.changed<notification_probe>().empty());
}

TEST_CASE(
    "a world notification boundary leaves unprocessed owner requests intact",
    "[world][notifications]"
) {
    world w;
    const entity ent = w.create().get_entity();
    w.registry().request_change<notification_probe>(ent);
    w.registry().notify_changed<notification_probe>(ent);

    w.update(0.0F);
    w.update(0.0F);

    CHECK(w.changed<notification_probe>().empty());
    CHECK(w.registry().requested<notification_probe>() == std::vector{ent});
}

TEST_CASE(
    "one world update accumulates notifications from all its physical ticks",
    "[world][notifications]"
) {
    world w;
    auto& writer        = w.add_system<notification_writer>(tick_stage::intent);
    const entity first  = w.create().get_entity();
    const entity second = w.create().get_entity();
    writer.targets      = {first, second};

    w.update(world::tick_seconds * 2.25F);

    REQUIRE(writer.calls == 2);
    CHECK(w.changed<notification_probe>() == std::vector{first, second});
    w.update(0.0F);
    CHECK(w.changed<notification_probe>().empty());
}

TEST_CASE(
    "a deferred world consumer retains handles across notification expiration",
    "[world][notifications]"
) {
    world w;
    auto& writer        = w.add_system<notification_writer>(tick_stage::intent);
    const entity first  = w.create().get_entity();
    const entity second = w.create().get_entity();
    writer.targets      = {first, second};
    std::vector<entity> pending;

    w.step();
    pending.insert(
        pending.end(),
        w.changed<notification_probe>().begin(),
        w.changed<notification_probe>().end()
    );
    w.step();
    pending.insert(
        pending.end(),
        w.changed<notification_probe>().begin(),
        w.changed<notification_probe>().end()
    );
    w.update(0.0F);

    CHECK(w.changed<notification_probe>().empty());
    CHECK(pending == std::vector{first, second});
    CHECK(std::ranges::all_of(pending, [&](entity ent) { return w.registry().alive(ent); }));
}

TEST_CASE(
    "deferred notification handles cannot alias recycled entities", "[world][notifications]"
) {
    world w;
    const entity original = w.create().get_entity();
    w.registry().notify_changed<notification_probe>(original);
    w.update(0.0F);
    const auto pending = w.changed<notification_probe>();
    w.destroy(original);
    const entity replacement = w.create().get_entity();
    REQUIRE(replacement.index == original.index);
    REQUIRE(replacement != original);
    w.registry().notify_changed<notification_probe>(replacement);
    w.registry().notify_changed<notification_probe>(replacement);

    w.update(0.0F);

    CHECK(pending == std::vector{original});
    CHECK_FALSE(w.registry().alive(pending.front()));
    CHECK(w.registry().alive(replacement));
    CHECK(w.changed<notification_probe>() == std::vector{replacement});
    CHECK(w.destroyed() == std::vector{original});
    w.update(0.0F);
    CHECK(w.destroyed().empty());
}

TEST_CASE(
    "destroyed notifications produced within a world step expire automatically",
    "[world][notifications]"
) {
    world w;
    auto& writer           = w.add_system<notification_writer>(tick_stage::intent);
    const entity ent       = w.create().get_entity();
    writer.targets         = {ent};
    writer.destroy_targets = true;

    w.step();
    REQUIRE(w.destroyed() == std::vector{ent});
    w.update(0.0F);
    CHECK(w.destroyed().empty());
}
