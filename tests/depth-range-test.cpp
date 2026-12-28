#include "../src/depth-range.hpp"
#include <cstdlib>
#include <iostream>
#include <cmath>

static void check(bool result)
{
    if (!result) { std::cerr << "Depth range regression\n"; std::exit(1); }
}

int main()
{
    scene_depth::Bounds b;
    b.minimum = {{-1.0, -1.0, -1.0}};
    b.maximum = {{1.0, 1.0, 1.0}};
    check(scene_depth::half_range(b) == 2000.0); // ordinary object keeps old projection

    // Uniform scale 3 with the reported normalized far-wall bound. At zoom
    // 3.49 this fits the old 2000 range; at 4.25 it must expand past 2303.5.
    b.minimum = {{0.0, 0.0, 0.0}};
    b.maximum = {{0.0, 0.0, 1.01}};
    b.scale = {{3.0, 3.0, 3.0}};
    b.zoom = 3.49;
    check(scene_depth::half_range(b) == 2000.0);
    b.zoom = 4.25;
    check(scene_depth::half_range(b) > 2303.5);

    b.zoom = 1.0;
    b.position_z = -4200.0;
    check(scene_depth::half_range(b) > 4200.0); // negative Z translation

    b.position_z = 0.0;
    b.plane_enabled = true;
    b.plane_position = {{2.0, -1.0, 0.0}};
    b.plane_width = 24.0;
    b.plane_height = 8.0;
    b.scale = {{3.0, 3.0, 3.0}};
    b.zoom = 4.25;
    check(scene_depth::half_range(b) > 15000.0); // include plane's far corners

    // A plane yawed 90 degrees before its nonuniform model scaling can have
    // substantially more depth than an unrotated plane; bound both axes.
    b.plane_position = {{0.0, 0.0, 0.0}};
    b.plane_width = 4.0;
    b.plane_height = 0.1;
    b.plane_yaw_degrees = 90.0;
    b.scale = {{0.2, 0.2, 10.0}};
    b.zoom = 5.0;
    check(scene_depth::half_range(b) > 18000.0);

    // Pitch and roll must bound every rotated plane corner under anisotropic scale.
    b.plane_yaw_degrees = 0.0;
    b.plane_width = 0.1;
    b.plane_height = 4.0;
    b.plane_pitch_degrees = 90.0;
    check(scene_depth::half_range(b) > 18000.0);
    b.plane_pitch_degrees = 0.0;
    b.plane_width = 4.0;
    b.plane_height = 0.1;
    b.plane_roll_degrees = 90.0;
    b.scale = {{0.2, 10.0, 0.2}};
    check(scene_depth::half_range(b) > 18000.0);

    // A symmetric wider ortho range remains monotonic, preserving the same
    // GREATER depth ordering used by model, plane and guide draws.
    const double range = scene_depth::half_range(b);
    const auto depth = [range](double z) { return (z + range) / (2.0 * range); };
    check(depth(800.0) > depth(-800.0));
}
