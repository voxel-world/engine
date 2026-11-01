export module vw.core:containers.coord_map;

import std;

import :types;
import :vector;

export namespace vw {

// см. docs/architecture/world.md#мировая-сетка
template <typename Key, typename Value>
class coord_map {
public:
    coord_map() : slots_(least_capacity), values_(least_capacity) {}

    [[nodiscard]] auto find(const Key& key) const -> const Value* {
        const uint32 index = index_of_(key);
        return index != missing ? &values_[index] : nullptr;
    }

    [[nodiscard]] auto find(const Key& key) -> Value* {
        const uint32 index = index_of_(key);
        return index != missing ? &values_[index] : nullptr;
    }

    [[nodiscard]] auto contains(const Key& key) const -> bool {
        return index_of_(key) != missing;
    }

    auto try_emplace(const Key& key) -> std::pair<Value*, bool> {
        if (const uint32 index = index_of_(key); index != missing) {
            return {&values_[index], false};
        }
        if ((count_ + 1) * 2 > static_cast<uint32>(slots_.size())) {
            grow_();
        }
        const uint32 index = place_(key, tag_of_(key));
        ++count_;
        return {&values_[index], true};
    }

    auto erase(const Key& key) -> bool {
        uint32 hole = index_of_(key);
        if (hole == missing) {
            return false;
        }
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
        values_[hole]    = Value{};
        --count_;
        return true;
    }

    [[nodiscard]] auto size() const -> uint32 {
        return count_;
    }

    template <typename F>
    auto for_each(F&& each) const -> void {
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

    static constexpr uint32 least_capacity = 16;
    static constexpr uint32 missing        = ~0U;

    [[nodiscard]] static auto hash_(const vec2i& at) -> uint64 {
        uint64 mixed = (static_cast<uint64>(static_cast<uint32>(at.x)) * 0x9E3779B97F4A7C15ULL) ^
            (static_cast<uint64>(static_cast<uint32>(at.y)) * 0xC2B2AE3D27D4EB4FULL);
        mixed ^= mixed >> 32;
        return mixed * 0xBF58476D1CE4E5B9ULL;
    }

    [[nodiscard]] static auto hash_(const vec3i& at) -> uint64 {
        uint64 mixed = (static_cast<uint64>(static_cast<uint32>(at.x)) * 0x9E3779B97F4A7C15ULL) ^
            (static_cast<uint64>(static_cast<uint32>(at.y)) * 0xC2B2AE3D27D4EB4FULL) ^
            (static_cast<uint64>(static_cast<uint32>(at.z)) * 0x165667B19E3779F9ULL);
        mixed ^= mixed >> 32;
        return mixed * 0xBF58476D1CE4E5B9ULL;
    }

    [[nodiscard]] static auto tag_of_(const Key& key) -> uint32 {
        return static_cast<uint32>(hash_(key) >> 32) | 1U;
    }

    [[nodiscard]] auto index_of_(const Key& key) const -> uint32 {
        const uint32 tag  = tag_of_(key);
        const uint32 mask = static_cast<uint32>(slots_.size()) - 1;
        for (uint32 index = (tag >> 1) & mask;; index = (index + 1) & mask) {
            const slot& held = slots_[index];
            if (held.tag == tag && held.key == key) {
                return index;
            }
            if (held.tag == 0) {
                return missing;
            }
        }
    }

    auto place_(const Key& key, uint32 tag) -> uint32 {
        const uint32 mask = static_cast<uint32>(slots_.size()) - 1;
        uint32 index      = (tag >> 1) & mask;
        while (slots_[index].tag != 0) {
            index = (index + 1) & mask;
        }
        slots_[index] = {.key = key, .tag = tag};
        return index;
    }

    auto grow_() -> void {
        std::vector<slot> old_slots   = std::exchange(slots_, std::vector<slot>(slots_.size() * 2));
        std::vector<Value> old_values = std::exchange(values_, std::vector<Value>(values_.size() * 2));
        for (std::size_t index = 0; index < old_slots.size(); ++index) {
            if (old_slots[index].tag != 0) {
                values_[place_(old_slots[index].key, old_slots[index].tag)] = std::move(old_values[index]);
            }
        }
    }

    std::vector<slot> slots_;
    std::vector<Value> values_;
    uint32 count_ = 0;
};

}  // namespace vw
