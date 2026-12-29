#include "../src/walk-camera.hpp"
#include "../src/view-pose.hpp"
#include <iostream>
#include <cstdlib>
static void check(bool b,const char *label) {if(!b){std::cerr<<label<<"\n";std::exit(1);}}
static bool near(double a,double b){return std::abs(a-b)<1e-8;}
int main() {
 using namespace walk_camera;
 Pose p; p.position={{0,0,0}};
 auto f=move(p,0,1,0);check(near(f.position[2],1),"Forward +Z");
 auto r=move(p,1,0,0);check(near(r.position[0],1),"Strafe +X");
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
 check(narrow[0]/narrow[3]>wide[0]/wide[3]&&near(narrow[2],wide[2])&&near(narrow[3],wide[3]),"Walk FOV changes lens, not viewpoint depth");
 view_pose::Pose x,y;x.navigation_mode=y.navigation_mode=1;
 x.walk.yaw=170;y.walk.yaw=-170;x.walk.position={{0,0,-3}};y.walk.position={{1,2,3}};
 auto mid=view_pose::interpolate(x,y,0.5);
 check(near(mid.walk.position[0],.5)&&near(mid.walk.position[1],1)&&near(mid.walk.position[2],0),"Walk flight");
 check(near(std::abs(mid.walk.yaw),180),"Walk yaw short route");
 x.navigation_mode=0;
 check(view_pose::interpolate(x,y,.99).navigation_mode==0&&view_pose::interpolate(x,y,1).navigation_mode==1,"Mode cut");
 std::cout<<"Walk relative movement, pitch and yaw, clipping, parallax, depth, camera recalls passed\n";
}
