module vw.core;

import std;

namespace vw::runtime {

context::context(
    config settings
)
    : jobs_{std::make_unique<job_system>(settings.workers)} {}
context::~context() = default;

}  // namespace vw::runtime
