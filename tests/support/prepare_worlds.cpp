import std;

import vw.core;
import vw.testing;

auto main(
    int argc, char** argv
) -> int {
    const std::filesystem::path root =
        argc > 1 ? std::filesystem::path{argv[1]} : vw::testing::prepared_worlds_root();
    vw::int32 result = 0;
    for (const auto terrain : vw::testing::prepared_terrains) {
        const auto started = std::chrono::steady_clock::now();
        const auto name    = vw::testing::prepared_name(terrain);
        if (auto made = vw::testing::prepare_world(terrain, root / name); !made) {
            std::println(std::cerr, "{}", made.error());
            result = 1;
            continue;
        }
        const std::chrono::duration<vw::float64> spent = std::chrono::steady_clock::now() - started;
        std::println("prepared {} in {:.2f} s", name, spent.count());
    }
    return result;
}
