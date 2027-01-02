module vw.gfx;

import std;
import vw.core;

namespace vw::gfx {
namespace {
auto spread_bits(
    uint32 value
) -> uint32 {
    value = (value | (value << 16)) & 0x030000FFU;
    value = (value | (value << 8)) & 0x0300F00FU;
    value = (value | (value << 4)) & 0x030C30C3U;
    return (value | (value << 2)) & 0x09249249U;
}
}  // namespace

auto cell_ray_tree::split_(
    uint32 node, uint32 first, uint32 count, uint32 skip
) -> uint32 {
    if (count == 1) {
        branches_[node] = {order_[first].slot, skip, true};
        return 1;
    }
    const auto bit = std::bit_floor(order_[first].code ^ order_[first + count - 1].code);
    uint32 left    = count / 2;
    if (bit) {
        const auto start = order_.begin() + first;
        const auto cut   = std::partition_point(start, start + count, [bit](key entry) {
            return (entry.code & bit) == 0;
        });
        left             = static_cast<uint32>(cut - start);
    }
    const auto child = static_cast<uint32>(branches_.size());
    branches_.resize(branches_.size() + 2);
    branches_[node] = {child, skip, false};
    const auto a    = split_(child, first, left, child + 1);
    const auto b    = split_(child + 1, first + left, count - left, skip);
    return 1 + std::max(a, b);
}

auto cell_ray_tree::rebuild_(
    vec3f low, vec3f high
) -> void {
    reference_       = lows_;
    const auto size  = high - low;
    const auto scale = 1023.0F / std::max({size.x, size.y, size.z, 1.0F});
    const auto bits  = [scale](float32 value) {
        return spread_bits(static_cast<uint32>(std::min(1023.0F, value * scale)));
    };
    order_.resize(lows_.size());
    scratch_.resize(lows_.size());
    for (uint32 i = 0; i < lows_.size(); ++i) {
        const auto at = lows_[i] - low;
        order_[i]     = {bits(at.x) | (bits(at.y) << 1) | (bits(at.z) << 2), i};
    }
    for (uint32 shift = 0; shift < 30; shift += 10) {
        std::array<uint32, 1024> offsets{};
        const auto bucket = [shift](key entry) { return (entry.code >> shift) & 1023U; };
        for (const auto entry : order_) {
            ++offsets[bucket(entry)];
        }
        uint32 cursor = 0;
        for (auto& offset : offsets) {
            cursor += std::exchange(offset, cursor);
        }
        for (const auto entry : order_) {
            scratch_[offsets[bucket(entry)]++] = entry;
        }
        order_.swap(scratch_);
    }
    branches_.resize(1);
    depth_ = split_(0, 0, static_cast<uint32>(order_.size()), model_ray_skip_end);
}

auto cell_ray_tree::append(
    std::span<const vec3f> centers, vec4f grid, vec3f eye, model_ray_scene& scene
) -> uint32 {
    lows_.clear();
    const vec3f origin{grid.x, grid.y, grid.z};
    const auto low  = eye - vec3f{model_ray_set::reach_voxels + 1.0F};
    const auto high = eye + vec3f{model_ray_set::reach_voxels};
    auto first      = high;
    auto last       = low;
    for (const auto center : centers) {
        const auto at = (center - origin) * grid.w - vec3f{0.5F};
        if (at.x >= low.x && at.y >= low.y && at.z >= low.z && at.x <= high.x && at.y <= high.y &&
            at.z <= high.z) {
            lows_.push_back(at);
            first = math::min(first, at);
            last  = math::max(last, at);
        }
    }
    if (lows_.empty()) {
        return 0;
    }
    if (scene.nodes.size() + 2 * lows_.size() - 1 > model_ray_skip_end) {
        std::terminate();
    }
    bool rebuild = reference_.size() != lows_.size();
    if (!rebuild) {
        const auto shift = lows_.front() - reference_.front();
        for (std::size_t i = 1; i < lows_.size(); ++i) {
            const auto delta = (lows_[i] - reference_[i]) - shift;
            if (std::abs(delta.x) > 1.0F || std::abs(delta.z) > 1.0F || std::abs(delta.y) > 4.0F) {
                rebuild = true;
                break;
            }
        }
    }
    if (rebuild) {
        rebuild_(first, last);
    }
    const auto base = static_cast<uint32>(scene.nodes.size());
    if (base) {
        uint32 at = 0;
        for (;;) {
            auto& node       = scene.nodes[at];
            const auto count = model_ray_node_models(node);
            node.count       = (base << model_ray_skip_shift) | count;
            if (count) {
                break;
            }
            at = node.first + 1;
        }
    }
    scene.nodes.resize(base + branches_.size());
    for (auto i = branches_.size(); i > 0; --i) {
        const auto& plan = branches_[i - 1];
        const auto skip  = plan.skip == model_ray_skip_end ? plan.skip : base + plan.skip;
        auto& node       = scene.nodes[base + i - 1];
        node.count       = (skip << model_ray_skip_shift) | static_cast<uint32>(plan.leaf);
        if (plan.leaf) {
            node.first = model_ray_cell;
            node.low   = lows_[plan.first];
            node.high  = node.low + vec3f{1.0F};
        } else {
            node.first    = base + plan.first;
            const auto& a = scene.nodes[node.first];
            const auto& b = scene.nodes[node.first + 1];
            node.low      = math::min(a.low, b.low);
            node.high     = math::max(a.high, b.high);
        }
    }
    return depth_;
}

}  // namespace vw::gfx
