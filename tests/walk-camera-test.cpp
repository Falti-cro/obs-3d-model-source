#include "../src/walk-camera.hpp"
#include "../src/view-pose.hpp"
#include "../src/walk-focus.hpp"
#include <iostream>
#include <cstdlib>
static void check(bool b,const char *label) {if(!b){std::cerr<<label<<"\n";std::exit(1);}}
static bool near(double a,double b){return std::abs(a-b)<1e-8;}
int main() {
 using namespace walk_camera;
 Pose p; p.position={{0,0,0}};
 auto f=move(p,0,1,0);check(near(f.position[2],1),"Forward +Z");
 auto r=move(p,1,0,0);check(near(r.position[0],1),"Strafe +X");
 // Independent Q/E height, even while looking up and sideways.
 Pose high=p;high.yaw=71;high.pitch=44;
 auto raised=move(high,0,0,.001),lowered=move(high,0,0,-.001);
 check(near(raised.position[1],.001)&&near(lowered.position[1],-.001)&&
       near(raised.position[0],high.position[0])&&near(raised.position[2],high.position[2])&&
       near(raised.yaw,high.yaw)&&near(raised.pitch,high.pitch),"Q/E world-height only");
 // Alt orbit has a stationary center and untouched lens. Press/release
 // itself never changes the pose; repeated gestures hold the same pivot.
 Pose orbit=high;orbit.position={{.1,.2,-.4}};orbit.fov=30;orbit.zoom=2;
 constexpr double radius=.32;
 const auto initial=sightline(orbit);
 const std::array<double,3> pivot{{orbit.position[0]+radius*initial[0],
       orbit.position[1]+radius*initial[1],orbit.position[2]+radius*initial[2]}};
 auto zero=orbit_focus(orbit,0,0,radius);
 check(same_viewpoint(zero,orbit),"Alt start causes no camera jump");
 for(int n=0;n<100;n++)orbit=orbit_focus(orbit,2.1,-.4,radius);
 const auto direction=sightline(orbit);
 for(int i=0;i<3;i++)check(near(orbit.position[i]+radius*direction[i],pivot[i]),"Fixed orbit pivot");
 check(near(orbit.fov,30)&&near(orbit.zoom,2)&&near(orbit.focus,radius),"Orbit preserves lens and radius");
 Pose edge;edge.position={{29.99,0,0}};edge.yaw=0;
 check(same_viewpoint(edge,orbit_focus(edge,-45,0,1)),"Orbit does not jump beyond bounds");
 p.yaw=90; f=move(p,0,1,0);r=move(p,1,0,0);
 check(near(f.position[0],1)&&near(f.position[2],0),"Forward relative to yaw");
 check(near(r.position[2],-1)&&near(r.position[0],0),"Strafe relative to yaw");
 p.pitch=30;f=move(p,0,1,0);check(near(f.position[1],0.5),"Move toward elevated view");
 auto target=view(p,180,0,0);check(target[2]>0 && near(target[0],0),"Yaw transforms camera-facing target");
 p={};p.position={{0,0,0}};
 const auto n=clip(p,{{0,0,near_clip}},16.0/9.0),far=clip(p,{{0,0,far_clip}},16.0/9.0),behind=clip(p,{{0,0,-1}},16.0/9.0),close=clip(p,{{0,0,1}},16.0/9.0);
 check(near(n[2]/n[3],1)&&near(far[2]/far[3],0),"Reversed Z clip");
 check(behind[3]<0 && close[2]>close[3],"Behind/near clips correctly");
 auto a=clip(p,{{1,0,100}},1),b=clip(p,{{1,0,200}},1);
 check(a[0]/a[3] > b[0]/b[3] && a[2]/a[3] > b[2]/b[3],"Parallax and near occlusion");
 // Moving forward changes camera-space depth, not model scale.
 const auto base=view(p,180,0,360), forward=view(move(p,0,1,0),180,0,360);
 check(near(base[0],forward[0])&&near(base[2]-forward[2],180),"True camera translation");
 auto fine=pan_drag(p,100,50,1000,500,false),fast=pan_drag(p,100,50,1000,500,true);
 check(near(fine.position[0],-.06)&&near(fine.position[1],.06),"Fine Walk pan");
 check(near(fast.position[0],5*fine.position[0])&&near(fast.position[1],5*fine.position[1]),"Shift restores original pan");
 auto resized=pan_drag(p,200,100,2000,1000,false);
 check(near(fine.position[0],resized.position[0])&&near(fine.position[1],resized.position[1]),"Pan is proportional to preview size");
 p.yaw=90; auto turned=pan_drag(p,100,50,1000,500,false);
 check(near(turned.position[0],0)&&near(turned.position[2],.06)&&near(turned.position[1],.06),"Fine pan remains camera-relative");
 p.yaw=0;p.fov=30;auto narrow=clip(p,{{1,0,100}},1);
 p.fov=90;auto wide=clip(p,{{1,0,100}},1);
 check(narrow[0]/narrow[3]>wide[0]/wide[3]&&near(narrow[2],wide[2])&&near(narrow[3],wide[3]),"Lens projection changes angle");
 p.zoom=2;auto no_digital=clip(p,{{1,0,100}},1);
 check(near(no_digital[0],wide[0])&&near(no_digital[3],wide[3]),"Zoom setting alone never scales projection");
 p.zoom=0;check(near(sanitized(p).zoom,1),"Legacy missing Walk zoom defaults to 1x");

 // The real reference plane must retain exactly the same projected scale.
 Pose lens;lens.position={{0,0,0}};lens.fov=60;
 auto zoomed=distance_zoom(lens,2.0,.5);
 check(near(zoomed.pose.fov,lens.fov)&&near(zoomed.pose.position[2],.25)&&near(zoomed.focus,.25),"Zoom travels toward reference at fixed FOV");
 auto zoom_before=clip(lens,view(lens,18,0,90),1);
 auto zoom_after=clip(zoomed.pose,view(zoomed.pose,18,0,90),1);
 check(near(zoom_after[0]/zoom_after[3],2*zoom_before[0]/zoom_before[3]),"Zoom doubles size at reference plane");
 auto unzoom=distance_zoom(zoomed.pose,1.0,zoomed.focus);
 check(near(unzoom.pose.position[2],lens.position[2])&&near(unzoom.focus,.5),"Zoom reverses physical travel");
 auto z2=distance_zoom(zoomed.pose,4.0,zoomed.focus);
 auto direct_z=distance_zoom(lens,4.0,.5);
 check(near(z2.pose.position[2],direct_z.pose.position[2]),"Repeated zoom preserves reference plane");
 // Numerical regression of Andy's four Orbit screenshots. Match the exact
 // Orbit projection above its special near clamp using real Walk camera depth.
 const double F=540.0/std::tan(20*pi/360.0);
 Pose jet;jet.fov=20;jet.zoom=1.96;jet.focus=F/(jet.zoom*world_scale);
 jet.position={{0,0,-jet.focus}};
 auto check_orbit=[&](const Pose& q) {
     const double focal=540.0/std::tan(q.fov*pi/360.0);
     for(const double depth:{-75.0,0.0,75.0}) {
         const double orbit=35.0*q.zoom*focal/(focal+q.zoom*depth);
         const auto walk=clip(q,view(q,35,0,depth),1.0);
         check(near(orbit,540.0*walk[0]/walk[3]),"Walk matches Orbit projection");
     }
 };
 check_orbit(jet);
 auto jet2=distance_zoom(jet,4.54,jet.focus);check_orbit(jet2.pose);
 auto jet3=dolly_zoom(jet2.pose,29.5,jet2.focus);check_orbit(jet3.pose);
 auto jet4=dolly_zoom(jet3.pose,76.8,jet3.focus);check_orbit(jet4.pose);
 view_pose::Pose flightA,flightB;
 flightA.navigation_mode=flightB.navigation_mode=1;
 flightA.walk=jet3.pose;flightB.walk=jet4.pose;
 for(int i=1;i<100;++i) {
    auto flying=view_pose::interpolate(flightA,flightB,i/100.0);
    auto viewA=clip(flightA.walk,view(flightA.walk,35,0,0),1);
    auto viewMid=clip(flying.walk,view(flying.walk,35,0,0),1);
    check(near(viewA[0]/viewA[3],viewMid[0]/viewMid[3]),"Coupled FOV flight keeps framing");
 }
 // Ray pick uses the nearest opaque model surface or selected live plane.
 obj::Mesh focusMesh;obj::Material opaque,glass;opaque.name="opaque";glass.name="glass";glass.gltf_alpha_mode=3;
 focusMesh.materials={opaque,glass};
 auto triangle=[](float depth,const char*material) {
     obj::Submesh m;m.material_name=material;
     for(auto xy:std::array<std::array<float,2>,3>{{{{-1,-1}},{{1,-1}},{{0,1}}}}) {
         obj::Vertex v;v.position={{xy[0],xy[1],depth}};m.vertices.push_back(v);
     }
     return m;
 };
 focusMesh.submeshes={triangle(3,"opaque"),triangle(.5f,"glass"),triangle(2,"opaque")};
 auto bounds=walk_focus::build_bounds(focusMesh);
 walk_focus::Ray ray{{{0,0,0}},{{0,0,1}}};
 auto hit=walk_focus::pick(ray,focusMesh,bounds,{});
 check(hit&&near(*hit,2),"Nearest opaque surface, transparent glass skipped");
 scene_planes::Plane plane;plane.enabled=true;plane.name="live";plane.position={{0,0,1}};
 auto planeHit=walk_focus::pick(ray,focusMesh,bounds,{plane});
 check(planeHit&&near(*planeHit,1),"Live plane is picked in front of geometry");
 ray.origin[0]=10;check(!walk_focus::pick(ray,focusMesh,bounds,{}),"Empty center falls back");
 ray.origin[0]=0;ray.direction[2]=.5;
 auto nonUnit=walk_focus::pick(ray,focusMesh,bounds,{});
 check(nonUnit&&near(*nonUnit,4),"Inverse-scaled ray parameter remains world distance");
 check(!walk_focus::pick(ray,focusMesh,bounds,{},std::chrono::milliseconds(0)),"Time-budget timeout fallback");
 auto d1=dolly_zoom(lens,90,.5);
 check(d1.pose.position[2]>0&&d1.focus<.5,"Widening dollies forward");
 auto clip_before=clip(lens,view(lens,18,0,90),1);
 auto clip_after=clip(d1.pose,view(d1.pose,18,0,90),1);
 check(near(clip_before[0]/clip_before[3],clip_after[0]/clip_after[3]),"Dolly framing invariant");
 auto d2=dolly_zoom(d1.pose,30,d1.focus);
 auto direct=dolly_zoom(lens,30,.5);
 check(near(d2.pose.position[2],direct.pose.position[2])&&near(d2.focus,direct.focus),"Repeated dolly edits keep one reference plane");
 lens.yaw=90;lens.pitch=30;auto angled=dolly_zoom(lens,90,.5);
 check(angled.pose.position[0]>0&&angled.pose.position[1]>0&&near(angled.pose.position[2],0),"Dolly follows view direction");
 lens.position={{29.99,0,0}};auto limited=dolly_zoom(lens,110,.5);
 check(limited.pose.position[0]<=30&&limited.pose.fov<110&&limited.focus>=min_focus,"Dolly preserves framing within travel limits");
 check(same_viewpoint(lens,lens)&&!same_viewpoint(lens,angled.pose),"Only lens-only edits may trigger a dolly");
 view_pose::Pose x,y;x.navigation_mode=y.navigation_mode=1;
 x.walk.yaw=170;y.walk.yaw=-170;x.walk.position={{0,0,-3}};y.walk.position={{1,2,3}};
 x.walk.zoom=1.0;y.walk.zoom=2.0;x.walk.focus=.5;y.walk.focus=1.0;
 x.has_rotation_controls=y.has_rotation_controls=true;
 x.rotation_controls[0]=350;y.rotation_controls[0]=10;
 auto mid=view_pose::interpolate(x,y,0.5);
 check(near(mid.walk.position[0],.5)&&near(mid.walk.position[1],1)&&near(mid.walk.position[2],0),"Walk flight");
 check(near(std::abs(mid.walk.yaw),180),"Walk yaw short route");
 check(near(mid.walk.zoom,1.5)&&near(mid.walk.focus,.75),"Walk zoom and reference interpolate between saved views");
 check(mid.has_rotation_controls&&near(mid.rotation_controls[0],360),"Relative control metadata short path");
 check(near(view_pose::interpolate(x,y,1).rotation_controls[0],10),"Relative control metadata exact endpoint");
 x.navigation_mode=0;
 check(view_pose::interpolate(x,y,.99).navigation_mode==0&&view_pose::interpolate(x,y,1).navigation_mode==1,"Mode cut");
 std::cout<<"Walk relative movement, pitch and yaw, clipping, parallax, depth, camera recalls passed\n";
}
