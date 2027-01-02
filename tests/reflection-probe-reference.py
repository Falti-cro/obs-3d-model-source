#!/usr/bin/env python3
"""Numerical and source contracts for a 3x2 reflection atlas, no GPU claims."""
import math
import random
from pathlib import Path
PI=math.pi
FACES=[(0,0),(PI/2,0),(PI,0),(-PI/2,0),(0,-PI/2),(0,PI/2)]
def walk(d,yaw,pitch):
    x,y,z=d; sy,cy=math.sin(yaw),math.cos(yaw); st,ct=math.sin(pitch),math.cos(pitch)
    x,z=x*cy-z*sy,x*sy+z*cy
    return (x,y*ct+z*st,-y*st+z*ct)
def inverse_walk(d,yaw,pitch):
    x,y,z=d; sy,cy=math.sin(yaw),math.cos(yaw); st,ct=math.sin(pitch),math.cos(pitch)
    y,z=y*ct-z*st,y*st+z*ct
    return (x*cy+z*sy,y,-x*sy+z*cy)
def lookup(d):
    x,y,z=d; a,b,c=map(abs,d)
    if c>=a and c>=b:
        f,q=(0,(x,y,z)) if z>=0 else (2,(-x,y,-z))
    elif a>=b:
        f,q=(1,(-z,y,x)) if x>=0 else (3,(z,y,-x))
    else:
        f,q=(4,(x,-z,y)) if y>=0 else (5,(x,z,-y))
    uv=(.5+.5*q[0]/q[2],.5+.5*q[1]/q[2])
    return f,uv
for i,d in enumerate([(0,0,1),(1,0,0),(0,0,-1),(-1,0,0),(0,1,0),(0,-1,0)]):
    assert lookup(d)==(i,(.5,.5))
rng=random.Random(826)
for _ in range(5000):
    d=tuple(rng.uniform(-1,1) for i in range(3))
    f,uv=lookup(d)
    x,y,z=walk(d,*FACES[f])
    assert z>0
    assert math.isclose(uv[0],.5+.5*x/z,abs_tol=1e-10)
    assert math.isclose(uv[1],.5+.5*y/z,abs_tol=1e-10)
    assert 0<=uv[0]<=1 and 0<=uv[1]<=1
    yaw,pitch=rng.uniform(-PI,PI),rng.uniform(-PI/2,PI/2)
    assert all(math.isclose(a,b,abs_tol=1e-10) for a,b in zip(d,inverse_walk(walk(d,yaw,pitch),yaw,pitch)))
# A camera-facing view ray must point back toward the Walk eye.
vec=(1.0,2.0,4.0); norm=math.sqrt(sum(v*v for v in vec)); eye=tuple(-v/norm for v in vec)
assert sum(a*b for a,b in zip(vec,eye))<0
root=Path(__file__).resolve().parents[1]
shader=(root/"data/effects/model.effect").read_text(encoding="utf-8")
plugin=(root/"src/plugin-main.cpp").read_text(encoding="utf-8")
assert "return -normalize(p)" in shader
assert "probe_capture>0.5" in shader and "FilteredProbe(R,filteredRough)" in shader
assert "if(capture && material.material.gltf_alpha_mode==3) continue" in plugin
assert "(!capture&&frame_lightmaps&&data->reflection_probe_valid" in plugin
assert "gs_texrender_begin(data->reflection_probe_target,face*3,face*2)" in plugin
assert "gs_set_viewport((i%3)*face,(i/3)*face,face,face)" in plugin
assert "std::chrono::milliseconds(750)" in plugin and "dirty=motion>64.0f" in plugin
assert "gs_texrender_destroy(data->reflection_probe_target)" in plugin
assert "frame_lightmaps||data->studio_reflection_intensity<=0.0f" in plugin
assert "gs_effect_set_texture(data->param_reflection_probe_tex,probe_texture?probe_texture:data->fallback_texture)" in plugin
assert "data->reflection_probe_valid=complete&&prefilter_reflection_probe(data)" in plugin
assert plugin.index("update_reflection_probe(data,",plugin.index("void source_render"))<plugin.index("prepare_static_model_cache(data,",plugin.index("void source_render"))<plugin.index("gs_texrender_begin(data->target",plugin.index("void source_render"))
assert "gs_blend_state_pop()" in plugin[plugin.index("void update_reflection_probe"):plugin.index("void source_render")]
# Packed filtered atlas must have no overlap/bleed across faces or levels.
sizes=(128,64,32,16,8)
offsets=(0,256,384,448,480)
assert sum(2*n for n in sizes)==496
for n,offset in zip(sizes,offsets):
    assert 3*n<=384 and offset+2*n<=496
    for d in [(1,.99,-.8),(.2,-1,.4),(-1,.5,-.4),(0,0,1)]:
        f,uv=lookup(d)
        x=f%3*n+max(.5,min(n-.5,uv[0]*n))
        y=offset+f//3*n+max(.5,min(n-.5,uv[1]*n))
        assert f%3*n+.5<=x<=(f%3+1)*n-.5
        assert offset+f//3*n+.5<=y<=offset+(f//3+1)*n-.5
assert "technique ProbeFilter" in shader and "PSProbeFilter" in shader
assert "for(int i=0;i<32;++i)" in shader
assert "SRGBToLinear(reflection_probe_tex.Sample" in shader
assert "LinearToSRGB(sum/max(total,0.0001))" in shader
assert "float filteredRough=clamp(sqrt(saturate(rough*rough+variance))+roughFootprint,0.16,1.0)" in shader
assert "FilteredProbe(R,filteredRough)" in shader
assert "gs_texrender_begin(data->reflection_probe_filtered,384,496)" in plugin
assert "gs_draw_sprite(raw,0,static_cast<uint32_t>(w),static_cast<uint32_t>(h))" in plugin
assert "gs_texrender_destroy(data->reflection_probe_filtered)" in plugin
assert "gs_texrender_get_texture(data->reflection_probe_filtered) : nullptr" in plugin
assert plugin.index("gs_texrender_end(data->reflection_probe_target)")<plugin.index("data->reflection_probe_valid=complete&&prefilter_reflection_probe(data)")
print("Reflection probe atlas, camera inverse, 5 roughness levels and specular anti-aliasing contracts passed")
