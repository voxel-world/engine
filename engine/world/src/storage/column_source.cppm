export module vw.world:storage.column_source;
import :terrain.column;

import std;

import vw.core;

export namespace vw::ecs {

enum class column_load_status : uint8 { ready, deferred };

struct column_load_result {
    column_load_status status = column_load_status::ready;
    std::unique_ptr<terrain_column_draft> column{};
};

// см. docs/architecture/world.md#хранилище-мира
class column_source {
public:
    using resubmit = std::function<void(vec2i)>;

    virtual ~column_source() = default;

    [[nodiscard]] virtual auto load(vec2i coord, const resubmit& again) -> column_load_result = 0;
};

}  // namespace vw::ecs
