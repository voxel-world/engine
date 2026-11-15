export module vw.world:physics.space;

import std;

import vw.core;
import vw.world.content;
import :physics.geometry;
import :physics.voxels;
import :physics.contact;

namespace vw::physics {

class broad_grid final {
public:
    auto add(const vec3i& cell, uint32 body) -> void;
    auto remove(const vec3i& cell, uint32 body) -> void;

    [[nodiscard]] auto bodies_in(const vec3i& cell) const -> std::span<const uint32>;

private:
    struct cell_slot final {
        vec3i cell{0, 0, 0};
        uint32 offset   = 0;
        uint32 count    = 0;
        uint32 capacity = 0;
    };

    [[nodiscard]] auto home_of_(const vec3i& cell) const -> std::size_t;
    [[nodiscard]] auto find_(const vec3i& cell) const -> std::size_t;
    auto grow_() -> void;
    auto erase_slot_(std::size_t at) -> void;
    auto compact_() -> void;

    std::vector<cell_slot> slots_;
    std::vector<uint32> bodies_;
    std::vector<uint32> compacted_;
    std::size_t used_   = 0;
    std::size_t wasted_ = 0;
};

}  // namespace vw::physics

export namespace vw::physics {

using layer_mask = uint32;

inline constexpr layer_mask every_layer = std::numeric_limits<layer_mask>::max();

struct body_id final {
    static constexpr uint32 no_index = std::numeric_limits<uint32>::max();

    uint32 index      = no_index;
    uint32 generation = 0;

    [[nodiscard]] auto is_valid() const -> bool {
        return index != no_index;
    }

    [[nodiscard]] auto operator==(const body_id&) const -> bool = default;
};

enum class body_motion : uint8 {
    fixed,
    driven,
    loose,
    walker,
};

[[nodiscard]] constexpr auto moves_itself(
    body_motion motion
) -> bool {
    return motion == body_motion::driven || motion == body_motion::walker;
}

struct body_matter final {
    float32 mass     = 1.0f;
    float32 friction = 0.7f;
    bool shoves      = true;
};

struct body_desc final {
    oriented_box box;
    layer_mask layer         = 0;
    uint64 owner             = 0;
    body_motion motion       = body_motion::fixed;
    body_matter matter       = {};
    layer_mask collides_with = 0;
    bool still               = false;
};

struct body_state final {
    body_desc description;
    vec3f velocity{};
    vec3f spin{};
    float32 still_seconds = 0.0F;
    bool asleep           = false;
    bool frozen           = false;
    bool supported        = false;
};

[[nodiscard]] auto valid_body_state(const body_state& state) -> bool;

class solver;

using body_filter = std::function<bool(body_id)>;

struct query_hit final {
    float32 share = 0.0f;
    vec3f point{0.0f, 0.0f, 0.0f};
    vec3f normal{0.0f, 0.0f, 0.0f};
    body_id body;
    vec3i cell{0, 0, 0};

    [[nodiscard]] auto is_voxel() const -> bool {
        return !body.is_valid();
    }
};

struct body_contact final {
    body_id other;
    contact_manifold manifold;

    [[nodiscard]] auto is_voxel() const -> bool {
        return !other.is_valid();
    }
};

class space final {
public:
    static constexpr std::array<float32, 3> level_cell_units{64.0f, 256.0f, 1024.0f};
    static constexpr uint32 most_sweep_steps  = 4096;
    static constexpr uint32 sweep_refinements = 10;

    auto add(const body_desc& desc) -> body_id;
    [[nodiscard]] auto capture(body_id body) const -> std::optional<body_state>;
    [[nodiscard]] auto restore(const body_state& state) -> std::optional<body_id>;
    auto remove(body_id body) -> void;
    auto place(body_id body, const oriented_box& box) -> void;
    auto set_layer(body_id body, layer_mask layer) -> void;

    [[nodiscard]] auto contains(
        body_id body
    ) const -> bool {
        return body.index < slots_.size() && slots_[body.index].generation == body.generation &&
            slots_[body.index].alive;
    }

    [[nodiscard]] auto box_of(
        body_id body
    ) const -> const oriented_box& {
        return slots_[body.index].box;
    }

    [[nodiscard]] auto layer_of(
        body_id body
    ) const -> layer_mask {
        return slots_[body.index].layer;
    }

    [[nodiscard]] auto owner_of(
        body_id body
    ) const -> uint64 {
        return slots_[body.index].owner;
    }

    [[nodiscard]] auto body_count() const -> std::size_t {
        return alive_count_;
    }

    auto set_motion(
        body_id body, body_motion motion, const body_matter& matter, layer_mask collides_with
    ) -> void;
    auto set_velocity(body_id body, const vec3f& velocity) -> void;
    auto set_spin(body_id body, const vec3f& spin) -> void;
    auto set_frozen(body_id body, bool frozen) -> void;
    [[nodiscard]] auto is_frozen(
        body_id body
    ) const -> bool {
        return slots_[body.index].frozen;
    }
    auto wake(body_id body) -> void;

    [[nodiscard]] auto motion_of(
        body_id body
    ) const -> body_motion {
        return slots_[body.index].motion;
    }

    [[nodiscard]] auto velocity_of(
        body_id body
    ) const -> const vec3f& {
        return slots_[body.index].velocity;
    }

    [[nodiscard]] auto spin_of(
        body_id body
    ) const -> const vec3f& {
        return slots_[body.index].spin;
    }

    [[nodiscard]] auto is_asleep(
        body_id body
    ) const -> bool {
        return slots_[body.index].asleep;
    }

    [[nodiscard]] auto is_supported(
        body_id body
    ) const -> bool {
        return slots_[body.index].supported;
    }

    [[nodiscard]] auto overlap(
        const voxel_field* voxels,
        const oriented_box& box,
        layer_mask layers,
        std::vector<body_id>& bodies_out
    ) const -> bool;

    [[nodiscard]] auto cast_ray(
        const voxel_field* voxels, const vec3f& from, const vec3f& to, layer_mask layers
    ) const -> std::optional<query_hit>;
    [[nodiscard]] auto cast_ray(
        const voxel_field* voxels,
        const vec3f& from,
        const vec3f& to,
        layer_mask layers,
        const body_filter& counts
    ) const -> std::optional<query_hit>;

    auto bodies_along(
        const vec3f& from, const vec3f& to, layer_mask layers, std::vector<body_id>& out
    ) const -> void;

    [[nodiscard]] auto sweep(
        const voxel_field* voxels,
        const oriented_box& box,
        const vec3f& motion,
        layer_mask layers,
        body_id ignored = {}
    ) const -> std::optional<query_hit>;
    [[nodiscard]] auto sweep(
        const voxel_field* voxels,
        const oriented_box& box,
        const vec3f& motion,
        layer_mask layers,
        const body_filter& counts
    ) const -> std::optional<query_hit>;

    auto touching(
        const voxel_field* voxels,
        body_id body,
        layer_mask layers,
        std::vector<body_contact>& out,
        float32 margin = 0.0f
    ) const -> bool;

private:
    friend class solver;

    struct slot final {
        oriented_box box;
        spatial::aabb bounds;
        vec3i low_cell{0, 0, 0};
        vec3i high_cell{-1, -1, -1};
        uint8 level              = 0;
        bool still               = false;
        layer_mask layer         = 0;
        uint64 owner             = 0;
        uint32 generation        = 0;
        bool alive               = false;
        body_motion motion       = body_motion::fixed;
        body_matter matter       = {};
        layer_mask collides_with = 0;
        vec3f velocity{0.0f, 0.0f, 0.0f};
        vec3f spin{0.0f, 0.0f, 0.0f};
        float32 still_seconds = 0.0f;
        bool asleep           = false;
        bool frozen           = false;
        bool supported        = false;
        bool marked_moved     = false;
        oriented_box marked_box;
    };

    auto touching_bodies_(
        body_id body,
        layer_mask layers,
        std::vector<body_contact>& out,
        float32 margin,
        float32 reach,
        std::span<const float32> awake_reach
    ) const -> void;
    auto touching_voxels_(
        const voxel_field* voxels, body_id body, std::vector<body_contact>& out, float32 margin
    ) const -> bool;
    auto mark_moved_(uint32 index) -> void;
    auto clear_moved_() -> void;
    struct level final {
        broad_grid still;
        broad_grid moving;
        uint32 still_bodies  = 0;
        uint32 moving_bodies = 0;
    };

    [[nodiscard]] static auto level_of_(const spatial::aabb& bounds) -> uint8;
    [[nodiscard]] static auto broad_cells_of_(uint8 level, const spatial::aabb& bounds)
        -> std::pair<vec3i, vec3i>;
    [[nodiscard]] auto grid_of_(const slot& one) -> broad_grid&;
    [[nodiscard]] auto count_of_(const slot& one) -> uint32&;
    auto enter_cells_(uint32 index) -> void;
    auto leave_cells_(uint32 index) -> void;
    auto gather_(const spatial::aabb& bounds, layer_mask layers) const -> void;
    auto fresh_stamp_() const -> void;
    template <typename Visit>
    auto march_levels_(
        const vec3f& from, const vec3f& to, const query_hit* const& best, Visit&& visit
    ) const -> void;
    [[nodiscard]] auto touches_voxels_(
        const voxel_field& voxels, const oriented_box& box, const cell_overlap& meeting
    ) const -> std::optional<vec3i>;
    auto collect_voxels_(
        const voxel_field& voxels, const oriented_box& box, std::vector<vec3i>& out
    ) const -> void;
    [[nodiscard]] auto touches_bodies_(const oriented_box& box, layer_mask layers) const
        -> std::optional<body_id>;
    [[nodiscard]] auto ray_through_voxels_(
        const voxel_field& voxels, const vec3f& from, const vec3f& to
    ) const -> std::optional<query_hit>;
    [[nodiscard]] auto ray_through_bodies_(
        const vec3f& from, const vec3f& to, layer_mask layers, const body_filter* counts
    ) const -> std::optional<query_hit>;
    [[nodiscard]] auto cast_ray_(
        const voxel_field* voxels,
        const vec3f& from,
        const vec3f& to,
        layer_mask layers,
        const body_filter* counts
    ) const -> std::optional<query_hit>;
    [[nodiscard]] auto sweep_(
        const voxel_field* voxels,
        const oriented_box& box,
        const vec3f& motion,
        layer_mask layers,
        body_id ignored,
        const body_filter* counts
    ) const -> std::optional<query_hit>;

    std::vector<slot> slots_;
    std::vector<uint32> free_slots_;
    std::array<level, level_cell_units.size()> levels_;
    std::vector<uint32> oversized_;
    std::size_t alive_count_ = 0;
    std::vector<uint32> moved_;
    mutable std::vector<uint32> seen_stamp_;
    mutable uint32 stamp_ = 0;
    mutable std::vector<uint32> gathered_;
    mutable voxel_block block_;
    mutable voxel_contact_finder finder_;
    mutable std::vector<vec3i> skipped_cells_;
    mutable std::vector<contact_manifold> found_manifolds_;
};

}  // namespace vw::physics
