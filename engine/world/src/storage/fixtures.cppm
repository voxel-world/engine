export module vw.world:storage.fixtures;

import std;

import vw.core;
import vw.world.content;
import :ecs;

export namespace vw::ecs {

class world;

// см. docs/architecture/world.md#хранилище-мира
struct stored_fixture_component final {
    ::vw::content::fixture_record record{};
    vec3i chunk{};
};

struct fixture_spawn {
    const ::vw::content::fixture_record& record;
    vec3i cell{};
    int32 world_units_per_voxel = 1;
};

class fixture_kinds final {
public:
    using spawn_fn = std::function<entity(world&, const fixture_spawn&)>;

    auto add(std::string key, spawn_fn spawn) -> void;
    [[nodiscard]] auto find(std::string_view key) const -> const spawn_fn*;
    [[nodiscard]] auto size() const -> std::size_t {
        return kinds_.size();
    }

private:
    std::vector<std::pair<std::string, spawn_fn>> kinds_;
};

struct fixture_state_codec {
    std::string tag{};
    uint16 version   = 1;
    uint32 component = 0;
    std::function<std::optional<std::vector<uint8>>(const registry&, entity)> write;
    std::function<bool(registry&, entity, uint16, std::span<const uint8>)> read;
};

class fixture_state_codecs final {
public:
    template <typename T>
    auto register_for(
        std::string tag,
        uint16 version,
        std::function<std::vector<uint8>(const T&)> write,
        std::function<bool(std::span<const uint8>, uint16, T&)> read
    ) -> void {
        codecs_.push_back({
            .tag       = std::move(tag),
            .version   = version,
            .component = component_id_of<T>(),
            .write     = [write = std::move(write)](const registry& reg, entity ent)
                -> std::optional<std::vector<uint8>> {
                const T* held = reg.try_get<T>(ent);
                return held != nullptr ? std::optional{write(*held)} : std::nullopt;
            },
            .read = [read = std::move(read)](
                        registry& reg, entity ent, uint16 stored, std::span<const uint8> bytes
                    ) -> bool {
                T* held = reg.try_get<T>(ent);
                if (held == nullptr) {
                    return false;
                }
                T restored = *held;
                if (!read(bytes, stored, restored)) {
                    return false;
                }
                *held = std::move(restored);
                reg.notify_changed<T>(ent);
                return true;
            },
        });
    }

    [[nodiscard]] auto find(std::string_view tag) const -> const fixture_state_codec*;

    [[nodiscard]] auto blocks_of(
        const registry& reg, entity ent, std::span<const ::vw::content::fixture_block> previous
    ) const -> std::vector<::vw::content::fixture_block>;

    auto restore(
        registry& reg, entity ent, std::span<const ::vw::content::fixture_block> blocks
    ) const -> void;

private:
    std::vector<fixture_state_codec> codecs_;
};

[[nodiscard]] auto fixture_records_hash(std::span<const ::vw::content::fixture_record> records)
    -> uint64;

}  // namespace vw::ecs
