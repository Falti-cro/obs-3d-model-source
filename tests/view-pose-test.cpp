#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../src/view-pose.hpp"
#include <cassert>
#include <cmath>

static bool near(double a, double b) { return std::abs(a-b) < 1e-9; }
int main()
{
    using namespace view_pose;
    Pose a{}, b{};
    assert(near(slerp(a.orientation, a.orientation, 0.5).w, 1.0));
    // q and -q encode the same rotation: interpolation must stay on the short arc.
    b.orientation = {-1.0, 0.0, 0.0, 0.0};
    assert(near(slerp(a.orientation, b.orientation, 0.5).w, 1.0));
    b.orientation = {0.0, 0.0, 0.0, 1.0};
    b.position[0] = 8.0; b.pan[1] = -4.0; b.zoom = 3.0;
    const Pose start = interpolate(a, b, 0.0);
    const Pose end = interpolate(a, b, 1.0);
    assert(near(start.position[0], a.position[0]));
    assert(near(end.position[0], b.position[0]));
    assert(near(end.pan[1], b.pan[1]));
    assert(near(end.zoom, b.zoom));
    const Pose mid = interpolate(a, b, 0.5);
    assert(near(mid.position[0], 4.0));
    assert(near(mid.pan[1], -2.0));
    assert(near(mid.zoom, 2.0));
    // Retargeting starts from the actual in-flight pose and reaches the new endpoint.
    Pose c = mid; c.position[0] = -2.0;
    assert(near(interpolate(mid, c, 0.0).position[0], 4.0));
    assert(near(interpolate(mid, c, 1.0).position[0], -2.0));
    // Two poses on opposite sides of the signed yaw boundary differ by
    // six degrees, not 354. Both directions and both orbit axes must work.
    a.orbit[0] = 179.0; a.orbit[1] = 177.0;
    b.orbit[0] = -179.0; b.orbit[1] = -177.0;
    const Pose wrap_forward = interpolate(a, b, 0.5);
    const Pose wrap_reverse = interpolate(b, a, 0.5);
    assert(near(wrap_forward.orbit[0], 180.0));
    assert(near(wrap_reverse.orbit[0], -180.0));
    assert(near(wrap_forward.orbit[1], 180.0));
    assert(near(wrap_reverse.orbit[1], -180.0));
    assert(near(interpolate(a, b, 1.0).orbit[1], -177.0));
    assert(near(interpolate(b, a, 1.0).orbit[1], 177.0));
    assert(near(interpolate(wrap_forward, b, 0.5).orbit[1], 181.5));
    assert(near(interpolate(wrap_forward, a, 0.5).orbit[1], 178.5));
    // Ordinary non-wrap changes retain the existing easing trajectory.
    assert(near(interpolate_orbit_degrees(-25.0, 25.0, 0.5), 0.0));
    assert(near(interpolate_orbit_degrees(25.0, -25.0, 0.5), 0.0));
}
