#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>

namespace scene_planes {
// Dynamic group count with a defensive allocation/UI limit. Only enabled,
// selected, distinct scenes receive GPU render targets.
inline constexpr std::size_t max_count = 32;

inline std::size_t clamp_count(long long count)
{
    return static_cast<std::size_t>(std::clamp(count, 0LL,
        static_cast<long long>(max_count)));
}

inline std::string key(std::size_t i, const std::string &field)
{
    // Plane 1 deliberately retains the v0.3.7 setting names. Upgrading an
    // existing source preserves its scene and placement without migration.
    if (i == 0) return field == "name" ? "scene_name" : "scene_plane_" + field;
    return "scene_plane_" + std::to_string(i + 1) + "_" + field;
}

// The independent width and height settings remain untouched. In absence of
// the new setting (e.g. a legacy snapshot), zero means the original 100%.
inline std::array<float, 2> scaled_dimensions(float width, float height, long long percent)
{
    const float multiplier = static_cast<float>(std::clamp(percent == 0 ? 100LL : percent, 10LL, 800LL)) / 100.0f;
    return {{std::max(0.05f, width) * multiplier, std::max(0.05f, height) * multiplier}};
}

struct Plane {
    std::string name;
    bool enabled = false;
    std::array<float, 3> position{};
    float width = 0.8f, height = 0.45f;
    float yaw = 180.0f, pitch = 0.0f, roll = 0.0f;
    int debug_mode = 0;

    bool active() const { return enabled && (!name.empty() || debug_mode == 2); }
};
} // namespace scene_planes
