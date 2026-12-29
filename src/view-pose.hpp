#pragma once

#include <algorithm>
#include <cmath>
#include "walk-camera.hpp"

namespace view_pose {
struct Quaternion { double w = 1.0, x = 0.0, y = 0.0, z = 0.0; };
struct Pose {
    Quaternion orientation;
    double position[3]{};
    // Relative slider readouts are metadata only; orientation remains quaternion-based.
    double rotation_controls[3]{};
    bool has_rotation_controls=false;
    double pan[2]{};
    double zoom = 1.0;
    double orbit[2]{};
    double height = 0.0;
    double tilt = 0.0;
    double fov = 30.0;
    int navigation_mode = 0;
    walk_camera::Pose walk;
};

inline Quaternion normalized(Quaternion q)
{
    const double n = std::sqrt(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z);
    if (n <= 1e-12) return {};
    return {q.w/n, q.x/n, q.y/n, q.z/n};
}

inline Quaternion slerp(Quaternion a, Quaternion b, double t)
{
    a = normalized(a); b = normalized(b);
    double dot = a.w*b.w + a.x*b.x + a.y*b.y + a.z*b.z;
    if (dot < 0.0) { b = {-b.w, -b.x, -b.y, -b.z}; dot = -dot; }
    dot = std::clamp(dot, -1.0, 1.0);
    if (dot > 0.9995) return normalized({
        a.w + t*(b.w-a.w), a.x + t*(b.x-a.x),
        a.y + t*(b.y-a.y), a.z + t*(b.z-a.z)});
    const double theta = std::acos(dot);
    const double sin_theta = std::sin(theta);
    const double wa = std::sin((1.0-t)*theta) / sin_theta;
    const double wb = std::sin(t*theta) / sin_theta;
    return normalized({wa*a.w+wb*b.w, wa*a.x+wb*b.x,
                       wa*a.y+wb*b.y, wa*a.z+wb*b.z});
}

// Camera orbit values are periodic, even though OBS stores them as signed
// degrees. Crossing the +/-180 boundary must not take the long way around.
// Keep exact saved endpoint values; any numerical wrap is visually identical.
inline double interpolate_orbit_degrees(double a, double b, double t)
{
    if (t <= 0.0) return a;
    if (t >= 1.0) return b;
    return a + std::remainder(b - a, 360.0) * t;
}

inline Pose interpolate(const Pose &a, const Pose &b, double t)
{
    t = std::clamp(t, 0.0, 1.0);
    // Switching projection modes is a clean cut, not an interpolation between
    // two incompatible camera models. Within a mode all existing curves hold.
    if(a.navigation_mode!=b.navigation_mode)return t<1.0?a:b;
    Pose p;
    p.navigation_mode=a.navigation_mode;
    p.orientation = slerp(a.orientation, b.orientation, t);
    for (int i=0; i<3; ++i) p.position[i] = a.position[i] + (b.position[i]-a.position[i])*t;
    p.has_rotation_controls=a.has_rotation_controls&&b.has_rotation_controls;
    if(p.has_rotation_controls)for(int i=0;i<3;++i)
        p.rotation_controls[i]=interpolate_orbit_degrees(a.rotation_controls[i],b.rotation_controls[i],t);
    for (int i=0; i<2; ++i) {
        p.pan[i] = a.pan[i] + (b.pan[i]-a.pan[i])*t;
        p.orbit[i] = interpolate_orbit_degrees(a.orbit[i], b.orbit[i], t);
    }
    p.zoom = a.zoom + (b.zoom-a.zoom)*t;
    p.height = a.height + (b.height-a.height)*t;
    p.tilt = a.tilt + (b.tilt-a.tilt)*t;
    p.fov = a.fov + (b.fov-a.fov)*t;
    for(int i=0;i<3;++i) p.walk.position[i]=a.walk.position[i]+(b.walk.position[i]-a.walk.position[i])*t;
    p.walk.yaw=interpolate_orbit_degrees(a.walk.yaw,b.walk.yaw,t);
    p.walk.pitch=a.walk.pitch+(b.walk.pitch-a.walk.pitch)*t;
    p.walk.fov=a.walk.fov+(b.walk.fov-a.walk.fov)*t;
    p.walk.zoom=a.walk.zoom+(b.walk.zoom-a.walk.zoom)*t;
    p.walk.focus=a.walk.focus+(b.walk.focus-a.walk.focus)*t;
    if(p.navigation_mode==1)walk_camera::preserve_coupled_flight(p.walk,a.walk,b.walk,t);
    return p;
}
} // namespace view_pose
