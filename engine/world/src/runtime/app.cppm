export module vw.world.runtime:runtime.app;

import vw.core;
import vw.world.content;

export namespace vw::runtime {

class app {
public:
    virtual ~app() = default;
    virtual auto update(
        [[maybe_unused]] float32 delta_time
    ) -> void {}
};

}  // namespace vw::runtime
