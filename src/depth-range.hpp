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
    double plane_pitch_degrees = 0.0;
    double plane_roll_degrees = 0.0;
};

inline double half_range(const Bounds &b)
{
    double model_radius_sq = 0.0;
    double plane_radius_sq = 0.0;
    const double rad = 0.01745329251994329577;
    const double yaw = b.plane_yaw_degrees * rad;
    const double pitch = b.plane_pitch_degrees * rad;
    const double roll = b.plane_roll_degrees * rad;
    // Match VSScenePlane: Y yaw, X pitch, Z roll, followed by translation
    // and nonuniform model scale. The projected basis widths bound all corners.
    const auto rotate = [&](std::array<double, 3> p) {
        const double cy = std::cos(yaw), sy = std::sin(yaw);
        p = {{p[0] * cy + p[2] * sy, p[1], -p[0] * sy + p[2] * cy}};
        const double cp = std::cos(pitch), sp = std::sin(pitch);
        p = {{p[0], p[1] * cp - p[2] * sp, p[1] * sp + p[2] * cp}};
        const double cr = std::cos(roll), sr = std::sin(roll);
        return std::array<double, 3>{{p[0] * cr - p[1] * sr, p[0] * sr + p[1] * cr, p[2]}};
    };
    const auto u = rotate({{std::abs(b.plane_width) * 0.5, 0.0, 0.0}});
    const auto v = rotate({{0.0, std::abs(b.plane_height) * 0.5, 0.0}});
    const std::array<double, 3> plane_half_extents{{
        std::abs(u[0]) + std::abs(v[0]),
        std::abs(u[1]) + std::abs(v[1]),
        std::abs(u[2]) + std::abs(v[2])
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
