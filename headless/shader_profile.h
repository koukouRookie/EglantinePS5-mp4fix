// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Eden::ShaderProfile {
namespace fs = std::filesystem;

struct Selection {
    fs::path directory;
    bool reused;
};

// Stable across launches and standard libraries. The name is only an index;
// the complete manifest must also match before a cache can be reused.
inline std::string Key(std::string_view manifest) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char byte : manifest) {
        hash ^= byte;
        hash *= 1099511628211ULL;
    }
    constexpr char digits[] = "0123456789abcdef";
    std::string result(16, '0');
    for (int i = 15; i >= 0; --i) {
        result[i] = digits[hash & 15];
        hash >>= 4;
    }
    return result;
}

inline bool Matches(const fs::path& file, std::string_view expected) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::string actual(expected.size(), '\0');
    in.read(actual.data(), static_cast<std::streamsize>(actual.size()));
    if (in.gcount() != static_cast<std::streamsize>(expected.size()) || actual != expected)
        return false;
    return in.peek() == std::char_traits<char>::eof() && !in.bad();
}

inline Selection Select(const fs::path& original_shader_dir, std::string_view manifest) {
    if (manifest.empty()) throw std::runtime_error("Empty shader cache profile");
    const auto root = original_shader_dir / "profiles-v1";
    fs::create_directories(root);
    const auto key = Key(manifest);
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        const auto candidate = root / (attempt == 0 ? key : key + "-" + std::to_string(attempt));
        const auto marker = candidate / "profile.json";
        if (fs::create_directory(candidate)) {
            // Do not import older shared cache files. A crash during writing leaves an
            // incomplete manifest; it will never match, so the next launch uses a new directory.
            std::ofstream out(marker, std::ios::binary);
            if (!out) throw std::runtime_error("Cannot create shader cache profile");
            out.write(manifest.data(), static_cast<std::streamsize>(manifest.size()));
            out.close();
            if (!out) throw std::runtime_error("Cannot write shader cache profile");
            return {candidate, false};
        }
        if (fs::is_directory(candidate) && Matches(marker, manifest))
            return {candidate, true};
        // An unknown directory or hash collision is never used or deleted.
    }
    throw std::runtime_error("Cannot select a compatible shader cache profile");
}
} // namespace Eden::ShaderProfile
