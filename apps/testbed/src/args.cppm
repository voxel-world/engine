export module vw.testbed:args;

import std;

import vw.core;
import vw.gfx;

export namespace vw::testbed {

class arg_reader {
public:
    arg_reader(
        int argc, char** argv
    ) {
        args_.reserve(static_cast<std::size_t>(std::max(argc - 1, 0)));
        for (int i = 1; i < argc; ++i) {
            args_.emplace_back(argv[i]);
        }
    }

    [[nodiscard]] auto flag(
        std::string_view name
    ) const -> bool {
        return std::ranges::find(args_, name) != args_.end();
    }

    [[nodiscard]] auto text(
        std::string_view name
    ) const -> std::optional<std::string_view> {
        for (const auto arg : args_) {
            if (arg.starts_with(name) && arg.size() > name.size() && arg[name.size()] == '=') {
                return arg.substr(name.size() + 1);
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] auto integer(
        std::string_view name, int32 fallback
    ) const -> int32 {
        return static_cast<int32>(count(name, static_cast<uint32>(std::max(fallback, 0))));
    }

    [[nodiscard]] auto count(
        std::string_view name, uint32 fallback
    ) const -> uint32 {
        const auto value = text(name);
        if (!value) {
            return fallback;
        }

        uint32 parsed   = 0;
        const auto* end = value->data() + value->size();
        const auto done = std::from_chars(value->data(), end, parsed);

        return (done.ec == std::errc{} && done.ptr == end) ? parsed : fallback;
    }

    [[nodiscard]] auto real(
        std::string_view name, float32 fallback
    ) const -> float32 {
        const auto value = text(name);
        if (!value) {
            return fallback;
        }

        float32 parsed  = 0.0F;
        const auto* end = value->data() + value->size();
        const auto done = std::from_chars(value->data(), end, parsed);

        return (done.ec == std::errc{} && done.ptr == end) ? parsed : fallback;
    }

private:
    std::vector<std::string_view> args_;
};

[[nodiscard]] auto quality_of(
    const arg_reader& args
) -> gfx::quality_tier {
    const auto wanted = args.text("--quality");
    if (!wanted) {
        return gfx::default_quality;
    }

    if (const auto tier = gfx::find_quality(*wanted)) {
        return *tier;
    }

    throw std::runtime_error(
        std::format(
            "unknown quality '{}'; known ones are: minimal, low, medium, high, ultra", *wanted
        )
    );
}

struct window_size {
    int32 width    = 1280;
    int32 height   = 720;
    bool decorated = true;
};

[[nodiscard]] auto resolution_of(
    const arg_reader& args
) -> window_size {
    const auto wanted = args.text("--resolution");
    if (!wanted) {
        return {};
    }

    const auto split = wanted->find('x');
    if (split != std::string_view::npos) {
        const std::string_view wide = wanted->substr(0, split);
        const std::string_view high = wanted->substr(split + 1);

        window_size size{.width = 0, .height = 0, .decorated = false};
        const auto wide_done = std::from_chars(wide.data(), wide.data() + wide.size(), size.width);
        const auto high_done = std::from_chars(high.data(), high.data() + high.size(), size.height);
        const bool parsed    = wide_done.ec == std::errc{} &&
            wide_done.ptr == wide.data() + wide.size() && high_done.ec == std::errc{} &&
            high_done.ptr == high.data() + high.size();
        if (parsed && size.width > 0 && size.height > 0) {
            return size;
        }
    }

    throw std::runtime_error(std::format("resolution '{}' is not WIDTHxHEIGHT", *wanted));
}

}  // namespace vw::testbed
