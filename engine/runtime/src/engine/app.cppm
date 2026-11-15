export module vw.runtime:engine.app;

import vw.core;

export namespace vw::runtime {

class app {
public:
    virtual ~app() = default;
    virtual auto update(
        [[maybe_unused]] float32 delta_time
    ) -> void {}
};

}  // namespace vw::runtime
