#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace walk_camera {
inline constexpr double pi=3.14159265358979323846;
inline constexpr double world_scale=180.0;
inline constexpr double near_clip=2.0;
inline constexpr double far_clip=50000.0;
inline constexpr double min_focus=0.02, max_focus=60.0, default_focus=0.5;
struct Pose {
    std::array<double,3> position{{0,0,-3}};
    double yaw=0, pitch=0, fov=60, zoom=1.0, focus=default_focus;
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
    p.zoom=bounded(p.zoom>0.0?p.zoom:1.0,1.0,0.10,5.0);
    p.focus=bounded(p.focus>0.0?p.focus:default_focus,default_focus,min_focus,max_focus);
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
// Dolly zoom maintains the projected scale at a reference depth, moving the
// camera along its sightline as the physical lens angle changes.
inline double focus_distance(double d) {return bounded(d>0.0?d:default_focus,default_focus,min_focus,max_focus);}
inline bool same_viewpoint(const Pose &a,const Pose &b) {
    for(int i=0;i<3;++i)if(std::abs(a.position[i]-b.position[i])>1e-8)return false;
    return std::abs(std::remainder(a.yaw-b.yaw,360.0))<=1e-8 &&
           std::abs(a.pitch-b.pitch)<=1e-8;
}
struct DollyResult { Pose pose; double focus; };
// Clamp the travel along a single ray. Never clamp X/Y/Z independently:
// that would shift the selected reference plane away from the view center.
inline double bounded_travel(const Pose &p,double desired,double focus) {
    const double yaw=p.yaw*pi/180.0,pitch=p.pitch*pi/180.0;
    const std::array<double,3> forward{{std::sin(yaw)*std::cos(pitch),
        std::sin(pitch),std::cos(yaw)*std::cos(pitch)}};
    double lo=focus-max_focus,hi=focus-min_focus;
    for(int i=0;i<3;++i) {
        if(std::abs(forward[i])<1e-12)continue;
        const double a=(-30.0-p.position[i])/forward[i];
        const double b=(30.0-p.position[i])/forward[i];
        lo=std::max(lo,std::min(a,b));hi=std::min(hi,std::max(a,b));
    }
    return std::clamp(desired,lo,hi);
}
// Orbit's zoom q places its camera at focalLength/q. For Walk, preserve the
// physical lens and change the reference distance by the old/new zoom ratio.
inline DollyResult distance_zoom(Pose p,double target_zoom,double focus) {
    p=sanitized(p);
    focus=focus_distance(focus);
    target_zoom=bounded(target_zoom,p.zoom,0.10,5.0);
    const double desired=focus-focus*p.zoom/target_zoom;
    const double travel=bounded_travel(p,desired,focus);
    const double new_focus=focus-travel;
    auto moved=move(p,0.0,travel,0.0);
    moved.zoom=std::abs(travel-desired)<1e-9?target_zoom:
        bounded(p.zoom*focus/new_focus,p.zoom,0.10,5.0);
    moved.focus=new_focus;
    return {moved,new_focus};
}
// Orbit FOV changes focalLength and distance together. Reproduce that
// physically at the current Walk reference plane, preserving its framing.
inline DollyResult dolly_zoom(Pose p,double target_fov,double focus) {
    p=sanitized(p);
    focus=focus_distance(focus);
    target_fov=bounded(target_fov,p.fov,20.0,110.0);
    const double old_tan=std::tan(p.fov*pi/360.0);
    const double target_tan=std::tan(target_fov*pi/360.0);
    const double desired=focus-focus*old_tan/target_tan;
    const double travel=bounded_travel(p,desired,focus);
    const double new_focus=focus-travel;
    auto moved=move(p,0.0,travel,0.0);
    moved.fov=std::abs(travel-desired)<1e-9?target_fov:
        bounded(360.0/pi*std::atan(focus*old_tan/new_focus),p.fov,20.0,110.0);
    moved.focus=new_focus;
    return {moved,new_focus};
}
// Couple interpolation only for two shots that genuinely share the same
// reference point and sightline (i.e. an actual zoom/FOV-only move).
inline std::array<double,3> sightline(const Pose&p) {
    const double y=p.yaw*pi/180.0,t=p.pitch*pi/180.0;
    return {{std::sin(y)*std::cos(t),std::sin(t),std::cos(y)*std::cos(t)}};
}
// Temporary orbit stays in the Walk projection. Rotate yaw/pitch around
// the current centered focus point; do not switch to a different camera or
// alter FOV/zoom. Refuse out-of-range poses instead of clamping the axes
// independently and moving the pivot.
inline Pose orbit_focus(Pose p,double yaw_delta,double pitch_delta,double distance) {
    p=sanitized(p);
    if(!std::isfinite(yaw_delta)||!std::isfinite(pitch_delta))return p;
    const auto old=sightline(p);
    const double radius=focus_distance(distance);
    Pose next=p;
    next.yaw=std::remainder(p.yaw+yaw_delta,360.0);
    next.pitch=std::clamp(p.pitch+pitch_delta,-89.0,89.0);
    const auto direction=sightline(next);
    for(int i=0;i<3;++i) {
        next.position[i]=p.position[i]+radius*(old[i]-direction[i]);
        if(next.position[i]<-30.0||next.position[i]>30.0)return p;
    }
    next.focus=radius;
    return next;
}
inline void preserve_coupled_flight(Pose &p,const Pose&a,const Pose&b,double t) {
    if(t<=0||t>=1)return;
    const auto da=sightline(a),db=sightline(b);
    std::array<double,3> anchor{};
    for(int i=0;i<3;++i) {
        if(std::abs(da[i]-db[i])>1e-7)return;
        anchor[i]=a.position[i]+da[i]*a.focus;
        if(std::abs(anchor[i]-(b.position[i]+db[i]*b.focus))>1e-6)return;
    }
    const double c0=a.focus*std::tan(a.fov*pi/360.0)*a.zoom;
    const double c1=b.focus*std::tan(b.fov*pi/360.0)*b.zoom;
    if(std::abs(c0-c1)>std::max(1e-6,std::abs(c0)*1e-5))return;
    const double focus=c0/(std::tan(p.fov*pi/360.0)*p.zoom);
    if(!std::isfinite(focus)||focus<min_focus||focus>max_focus)return;
    std::array<double,3> pos{};
    for(int i=0;i<3;++i) {
        pos[i]=anchor[i]-da[i]*focus;
        if(pos[i]<-30.0||pos[i]>30.0)return;
    }
    p.position=pos;p.focus=focus;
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
