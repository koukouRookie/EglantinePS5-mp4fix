// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -Wall -Wextra -Werror tools/check-shader-profile.cpp -o /tmp/check-shader-profile
#include "../headless/shader_profile.h"
#include <cassert>
#include <chrono>
#include <iostream>

int main() {
    namespace fs = std::filesystem;
    using namespace Eden::ShaderProfile;
    const auto root = fs::temp_directory_path() / ("eglantine-shader-test-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "shader" / "010019a01e2f2000");
    const auto shader = root / "shader";
    std::ofstream(shader / "010019a01e2f2000" / "old-cache") << "legacy";
    const std::string first = R"({"filter":"nearest","mods":["4k"],"title":"010019a01e2f2000"})";
    const std::string second = R"({"filter":"fsr3","mods":["4k"],"title":"010019a01e2f2000"})";
    const std::string third = R"({"filter":"fsr3","mods":["lod"],"title":"010019a01e2f2000"})";
    const auto a = Select(shader, first);
    assert(!a.reused && Matches(a.directory / "profile.json", first));
    std::ofstream(a.directory / "pipeline") << "compiled";
    const auto b = Select(shader, second);
    assert(!b.reused && b.directory != a.directory);
    const auto c = Select(shader, third);
    assert(!c.reused && c.directory != b.directory && c.directory != a.directory);
    const auto again = Select(shader, first);
    assert(again.reused && again.directory == a.directory && fs::exists(again.directory / "pipeline"));
    // A truncated/wrong manifest may never cause an old pipeline to be loaded.
    std::ofstream(b.directory / "profile.json") << second.substr(0, second.size() - 1);
    const auto fresh = Select(shader, second);
    assert(!fresh.reused && fresh.directory != b.directory);
    assert(Select(shader, second).directory == fresh.directory);
    // A manifest with trailing extra bytes may not be accepted either.
    std::ofstream(c.directory / "profile.json", std::ios::app) << "x";
    assert(Select(shader, third).directory != c.directory);
    assert(fs::exists(shader / "010019a01e2f2000" / "old-cache"));
    assert(fs::exists(a.directory / "pipeline"));
    fs::remove_all(root);
    std::cout << "PASS: profiles isolated by graphics/mods, restored on switch back, incomplete and wrong manifests isolated, legacy cache preserved\n";
}
