#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace walk_camera {
inline constexpr double pi=3.14159265358979323846;
inline constexpr double world_scale=180.0;
inline constexpr double near_clip=2.0;
inline constexpr double far_clip=50000.0;
struct Pose {
    std::array<double,3> position{{0,0,-3}};
    double yaw=0, pitch=0, fov=60;
};
inline double bounded(double x,double fallback,double lo,double hi) {
    return std::isfinite(x)?std::clamp(x,lo,hi):fallback;
}
inline Pose sanitized(Pose p) {
    p.position[0]=bounded(p.position[0],0,-30,30);
    p.position[1]=bounded(p.position[1],0,-30,30);
    p.position[2]=bounded(p.position[2],-3,-30,30);
    p.yaw=std::isfinite(p.yaw)?std::remainder(p.yaw,360.0):0.0;
    p.pitch=bounded(p.pitch,0,-89,89);
    p.fov=bounded(p.fov,60,20,110);
    return p;
}
// Camera-local movement through world space. Settings Y is up;
// render-space Y is down, so the vertex transform negates camera Y.
inline Pose move(Pose p,double right,double forward,double up) {
    const double y=p.yaw*pi/180.0, t=p.pitch*pi/180.0;
    const double sy=std::sin(y),cy=std::cos(y),st=std::sin(t),ct=std::cos(t);
    p.position[0]+=right*cy+forward*sy*ct;
    p.position[1]+=forward*st+up;
    p.position[2]+=-right*sy+forward*cy*ct;
    return sanitized(p);
}
// The original Walk drag traversed three model units across the preview.
// Fine positioning uses one fifth of that; Shift restores the old speed.
inline Pose pan_drag(Pose p,double dx,double dy,double width,double height,bool fast) {
    const double units=fast?3.0:0.6;
    return move(p,-dx*units/std::max(1.0,width),0.0,dy*units/std::max(1.0,height));
}
inline std::array<double,3> view(const Pose &p,double x,double y,double z) {
    x-=p.position[0]*world_scale; y+=p.position[1]*world_scale; z-=p.position[2]*world_scale;
    const double sy=std::sin(p.yaw*pi/180.0),cy=std::cos(p.yaw*pi/180.0);
    const double st=std::sin(p.pitch*pi/180.0),ct=std::cos(p.pitch*pi/180.0);
    const double vx=x*cy-z*sy, vz=x*sy+z*cy;
    return {{vx,y*ct+vz*st,-y*st+vz*ct}};
}
inline std::array<double,4> clip(const Pose &camera,const std::array<double,3>& v,double aspect) {
    const double focal=1.0/std::tan(camera.fov*pi/360.0);
    return {{v[0]*focal/aspect,-v[1]*focal,
             near_clip*(far_clip-v[2])/(far_clip-near_clip),v[2]}};
}
} // namespace walk_camera
