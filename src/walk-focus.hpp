#pragma once
#include "obj-loader.hpp"
#include "scene-planes.hpp"
#include "walk-camera.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>

namespace walk_focus {
using Vec=std::array<double,3>;
struct Ray {Vec origin{},direction{};};
inline Vec sub(const Vec&a,const Vec&b){return {{a[0]-b[0],a[1]-b[1],a[2]-b[2]}};}
inline Vec cross(const Vec&a,const Vec&b){return {{a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]}};}
inline double dot(const Vec&a,const Vec&b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
inline Vec point(const obj::Vertex&v){return {{v.position[0],v.position[1],v.position[2]}};}
struct Bounds {
    static constexpr double inf=std::numeric_limits<double>::infinity();
    Vec lo{{inf,inf,inf}},hi{{-inf,-inf,-inf}};
    bool eligible=false;
};
inline std::vector<Bounds> build_bounds(const obj::Mesh &mesh) {
    std::vector<Bounds> out(mesh.submeshes.size());
    for(size_t i=0;i<mesh.submeshes.size();++i) {
        const auto &submesh=mesh.submeshes[i];
        bool opaque=true;
        for(const auto&m:mesh.materials)if(m.name==submesh.material_name) {
            // Do not pick glass, transparent/cutout textures or low-opacity
            // material as the subject; exact per-texel alpha is not available.
            opaque=m.gltf_alpha_mode!=2&&m.gltf_alpha_mode!=3&&m.opacity>=0.95f;
            break;
        }
        auto &b=out[i];b.eligible=opaque&&!submesh.vertices.empty();
        if(!b.eligible)continue;
        for(const auto &v:submesh.vertices)for(int j=0;j<3;++j) {
            b.lo[j]=std::min(b.lo[j],static_cast<double>(v.position[j]));
            b.hi[j]=std::max(b.hi[j],static_cast<double>(v.position[j]));
        }
    }
    return out;
}
inline std::optional<double> box_entry(const Ray&r,const Bounds&b,double maximum) {
    if(!b.eligible)return std::nullopt;
    double lo=walk_camera::min_focus,hi=maximum;
    for(int i=0;i<3;++i) {
        if(std::abs(r.direction[i])<1e-12) {
            if(r.origin[i]<b.lo[i]||r.origin[i]>b.hi[i])return std::nullopt;
            continue;
        }
        double a=(b.lo[i]-r.origin[i])/r.direction[i],z=(b.hi[i]-r.origin[i])/r.direction[i];
        if(a>z)std::swap(a,z);
        lo=std::max(lo,a);hi=std::min(hi,z);
        if(lo>hi)return std::nullopt;
    }
    return lo;
}
inline std::optional<double> triangle_hit(const Ray&r,const Vec&a,const Vec&b,const Vec&c,double maximum) {
    const auto e1=sub(b,a),e2=sub(c,a),p=cross(r.direction,e2);
    const double det=dot(e1,p);
    if(std::abs(det)<1e-12)return std::nullopt;
    const auto tvec=sub(r.origin,a);
    const double inv=1.0/det,u=dot(tvec,p)*inv;
    if(u<0.0||u>1.0)return std::nullopt;
    const auto q=cross(tvec,e1);const double v=dot(r.direction,q)*inv;
    if(v<0.0||u+v>1.0)return std::nullopt;
    const double t=dot(e2,q)*inv;
    if(t<walk_camera::min_focus||t>maximum)return std::nullopt;
    return t;
}
inline Vec inverse_plane_rotation(Vec v,const scene_planes::Plane&p) {
    // Undo roll, then pitch, then yaw, matching VSScenePlane.
    const double r=p.roll*walk_camera::pi/180.0,t=p.pitch*walk_camera::pi/180.0,y=p.yaw*walk_camera::pi/180.0;
    auto c=std::cos(r),s=std::sin(r);v={{v[0]*c+v[1]*s,-v[0]*s+v[1]*c,v[2]}};
    c=std::cos(t);s=std::sin(t);v={{v[0],v[1]*c+v[2]*s,-v[1]*s+v[2]*c}};
    c=std::cos(y);s=std::sin(y);v={{v[0]*c-v[2]*s,v[1],v[0]*s+v[2]*c}};
    return v;
}
inline std::optional<double> plane_hit(const Ray&r,const scene_planes::Plane&p,double max) {
    if(!p.active())return std::nullopt;
    // A selected live scene's plane can serve as the reference even if some
    // of its pixels are transparent (e.g. presenter or flipchart).
    const auto o=inverse_plane_rotation(sub(r.origin,{{p.position[0],p.position[1],p.position[2]}}),p);
    const auto d=inverse_plane_rotation(r.direction,p);
    if(std::abs(d[2])<1e-12)return std::nullopt;
    const double t=-o[2]/d[2];
    if(t<walk_camera::min_focus||t>max)return std::nullopt;
    if(std::abs(o[0]+d[0]*t)>p.width*0.5||std::abs(o[1]+d[1]*t)>p.height*0.5)return std::nullopt;
    return t;
}
inline std::optional<double> pick(const Ray&r,const obj::Mesh&mesh,const std::vector<Bounds>&bounds,
    const std::vector<scene_planes::Plane>&planes,
    std::chrono::milliseconds budget=std::chrono::milliseconds(12)) {
    double best=walk_camera::max_focus;
    std::optional<double> result;
    for(const auto &plane:planes)if(auto hit=plane_hit(r,plane,best)){best=*hit;result=best;}
    std::vector<std::pair<double,size_t>> candidates;
    for(size_t i=0;i<bounds.size()&&i<mesh.submeshes.size();++i)
        if(auto entry=box_entry(r,bounds[i],best))candidates.emplace_back(*entry,i);
    std::sort(candidates.begin(),candidates.end());
    const auto deadline=std::chrono::steady_clock::now()+budget;
    size_t tested=0;
    for(const auto &candidate:candidates) {
        if(candidate.first>best)break;
        const auto &verts=mesh.submeshes[candidate.second].vertices;
        for(size_t i=0;i+2<verts.size();i+=3) {
            if((tested++&1023)==0&&std::chrono::steady_clock::now()>=deadline)
                return std::nullopt; // caller keeps its prior stable reference
            if(auto hit=triangle_hit(r,point(verts[i]),point(verts[i+1]),point(verts[i+2]),best)){
                best=*hit;result=best;
            }
        }
    }
    return result;
}
} // namespace walk_focus
