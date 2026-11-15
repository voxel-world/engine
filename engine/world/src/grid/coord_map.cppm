export module vw.world:grid.coord_map;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

// см. docs/architecture/world.md#мировая-сетка
template <typename Key, typename Value>
    requires(std::same_as<Key, vec2i> || std::same_as<Key, vec3i>) &&  //
    (!std::same_as<Value, bool>) &&                                    //
    std::default_initializable<Value> &&                               //
    std::is_nothrow_move_assignable_v<Value>
class coord_map {
public:
    coord_map() : slots_(least_capacity_), values_(least_capacity_) {}

    coord_map(const coord_map&)
        requires std::is_copy_constructible_v<Value>
    = default;

    coord_map(
        coord_map&& other
    ) noexcept {
        swap_(other);
    }

    auto operator=(
        coord_map other
    ) noexcept -> coord_map& {
        swap_(other);
        return *this;
    }

    [[nodiscard]] auto find(
        const Key& key
    ) const -> const Value* {
        const auto result = probe_(key, tag_of_(key));
        return result.found ? std::addressof(values_[result.index]) : nullptr;
    }

    [[nodiscard]] auto find(
        const Key& key
    ) -> Value* {
        const auto result = probe_(key, tag_of_(key));
        return result.found ? std::addressof(values_[result.index]) : nullptr;
    }

    [[nodiscard]] auto contains(
        const Key& key
    ) const -> bool {
        return probe_(key, tag_of_(key)).found;
    }

    auto try_emplace(
        Key key
    ) -> std::pair<Value*, bool> {
        const uint32 tag = tag_of_(key);
        auto result      = probe_(key, tag);
        if (result.found) {
            return {std::addressof(values_[result.index]), false};
        }
        if (count_ >= slots_.size() / 2) {
            grow_();
            result = probe_(key, tag);
        }
        slots_[result.index] = {.key = key, .tag = tag};
        ++count_;
        return {std::addressof(values_[result.index]), true};
    }

    auto erase(
        const Key& key
    ) -> bool {
        const auto result = probe_(key, tag_of_(key));
        if (!result.found) {
            return false;
        }
        Value empty{};
        uint32 hole       = result.index;
        const uint32 mask = static_cast<uint32>(slots_.size()) - 1;
        for (uint32 next = (hole + 1) & mask; slots_[next].tag != 0; next = (next + 1) & mask) {
            const uint32 home = (slots_[next].tag >> 1) & mask;
            if (((next - home) & mask) >= ((next - hole) & mask)) {
                slots_[hole]  = slots_[next];
                values_[hole] = std::move(values_[next]);
                hole          = next;
            }
        }
        slots_[hole].tag = 0;
        values_[hole]    = std::move(empty);
        --count_;
        return true;
    }

    [[nodiscard]] auto size() const -> uint32 {
        return count_;
    }

    template <typename F>
    auto for_each(
        F&& each
    ) const -> void {
        for (std::size_t index = 0; index < slots_.size(); ++index) {
            if (slots_[index].tag != 0) {
                each(slots_[index].key, values_[index]);
            }
        }
    }

private:
    struct slot {
        Key key{};
        uint32 tag = 0;
    };

    struct probe_result {
        uint32 index;
        bool found;
    };

    static constexpr uint32 least_capacity_ = 16;
    static constexpr uint32 max_capacity_   = uint32{1} << 31;

    auto swap_(
        coord_map& other
    ) noexcept -> void {
        slots_.swap(other.slots_);
        values_.swap(other.values_);
        std::swap(count_, other.count_);
    }

    [[nodiscard]] static auto hash_(
        const vec2i& at
    ) -> uint64 {
        uint64 mixed = (static_cast<uint64>(static_cast<uint32>(at.x)) * 0x9E3779B97F4A7C15ULL) ^
            (static_cast<uint64>(static_cast<uint32>(at.y)) * 0xC2B2AE3D27D4EB4FULL);
        mixed ^= mixed >> 32;
        return mixed * 0xBF58476D1CE4E5B9ULL;
    }

    [[nodiscard]] static auto hash_(
        const vec3i& at
    ) -> uint64 {
        uint64 mixed = (static_cast<uint64>(static_cast<uint32>(at.x)) * 0x9E3779B97F4A7C15ULL) ^
            (static_cast<uint64>(static_cast<uint32>(at.y)) * 0xC2B2AE3D27D4EB4FULL) ^
            (static_cast<uint64>(static_cast<uint32>(at.z)) * 0x165667B19E3779F9ULL);
        mixed ^= mixed >> 32;
        return mixed * 0xBF58476D1CE4E5B9ULL;
    }

    [[nodiscard]] static auto tag_of_(
        const Key& key
    ) -> uint32 {
        return static_cast<uint32>(hash_(key) >> 32) | 1U;
    }

    [[nodiscard]] auto probe_(
        const Key& key, uint32 tag
    ) const -> probe_result {
        if (slots_.empty()) {
            return {0, false};
        }
        const uint32 mask = static_cast<uint32>(slots_.size()) - 1;
        for (uint32 index = (tag >> 1) & mask;; index = (index + 1) & mask) {
            const slot& held = slots_[index];
            if (held.tag == tag && held.key == key) {
                return {index, true};
            }
            if (held.tag == 0) {
                return {index, false};
            }
        }
    }

    auto grow_() -> void {
        if (slots_.size() >= max_capacity_) {
            std::terminate();
        }
        const auto capacity = std::max(slots_.size() * 2, std::size_t{least_capacity_});
        std::vector<slot> old_slots(capacity);
        std::vector<Value> old_values(capacity);
        slots_.swap(old_slots);
        values_.swap(old_values);
        for (std::size_t index = 0; index < old_slots.size(); ++index) {
            if (old_slots[index].tag != 0) {
                const slot& source  = old_slots[index];
                const uint32 target = probe_(source.key, source.tag).index;
                slots_[target]      = source;
                values_[target]     = std::move(old_values[index]);
            }
        }
    }

    std::vector<slot> slots_;
    std::vector<Value> values_;
    uint32 count_ = 0;
};

}  // namespace vw::ecs
