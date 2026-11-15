module vw.sculptor:mcp.protocol;

import std;
import vw.core;
import vw.core.net;
import :mcp;

namespace vw::sculptor::mcp {

struct dispatch_result {
    std::optional<net::http::response> ready;
    std::function<std::optional<net::http::response>()> later;
};

class dispatcher final {
public:
    explicit dispatcher(std::vector<tool> tools);

    [[nodiscard]] auto handle(const net::http::request& request) -> dispatch_result;

    [[nodiscard]] auto request_count() const -> uint64;
    [[nodiscard]] auto last_tool() const -> const std::string&;

private:
    struct registered_tool {
        tool definition;
        json::value input_schema;
    };

    struct rpc_answer {
        std::optional<json::value> reply;
        std::function<std::optional<json::value>()> later;
    };

    [[nodiscard]] auto answer_(const json::value& message) -> rpc_answer;
    [[nodiscard]] auto initialize_(const json::value& params) const -> json::value;
    [[nodiscard]] auto list_tools_() const -> json::value;
    [[nodiscard]] auto call_tool_(const json::value& params)
        -> std::expected<tool_outcome, std::string>;

    std::vector<registered_tool> tools_;
    uint64 request_count_ = 0;
    std::string last_tool_;
};

}  // namespace vw::sculptor::mcp
