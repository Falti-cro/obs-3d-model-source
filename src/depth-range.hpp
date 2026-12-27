#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace scene_depth {
struct Bounds {
    std::array<double, 3> minimum{};
    std::array<double, 3> maximum{};
    std::array<double, 3> scale{{1.0, 1.0, 1.0}};
    double zoom = 1.0;
    double position_z = 0.0;
    double camera_height = 0.0;
    bool plane_enabled = false;
    std::array<double, 3> plane_position{};
    double plane_width = 0.0;
    double plane_height = 0.0;
    double plane_yaw_degrees = 0.0;
};

inline double half_range(const Bounds &b)
{
    double model_radius_sq = 0.0;
    double plane_radius_sq = 0.0;
    const double yaw = b.plane_yaw_degrees * 0.01745329251994329577;
    const double plane_half_width = std::abs(b.plane_width) * 0.5;
    const std::array<double, 3> plane_half_extents{{
        plane_half_width * std::abs(std::cos(yaw)),
        std::abs(b.plane_height) * 0.5,
        plane_half_width * std::abs(std::sin(yaw))
    }};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double model_extent = std::max(std::abs(b.minimum[axis]),
                                             std::abs(b.maximum[axis])) *
                                   std::abs(b.scale[axis]) * 180.0;
        model_radius_sq += model_extent * model_extent;

        if (b.plane_enabled) {
            // Plane yaw precedes nonuniform model scale in VSScenePlane.
            double plane_extent = std::abs(b.plane_position[axis]) + plane_half_extents[axis];
            plane_extent *= std::abs(b.scale[axis]) * 180.0;
            plane_radius_sq += plane_extent * plane_extent;
        }
    }
    const double radius = std::sqrt(std::max(model_radius_sq, plane_radius_sq));
    const double extent = radius * std::abs(b.zoom) + std::abs(b.position_z) +
                          std::abs(b.camera_height) * std::abs(b.zoom);
    return std::max(2000.0, extent + std::max(1.0, extent * 0.01));
}
} // namespace scene_depth
