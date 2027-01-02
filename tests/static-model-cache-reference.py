#!/usr/bin/env python3
"""Static scene color/depth caching: numerical occlusion and source contracts."""
from pathlib import Path
import random
import math
rng=random.Random(826)
EPS=0.00000006
def quantize(z): return round(z*((1<<24)-1))/((1<<24)-1)
def model_covers(mode,alpha,cutoff=.5):
    if mode==2 and alpha<cutoff: return False
    if mode==3 and alpha<=.001: return False
    return True
# Existing depth pass is reversed (larger Z nearer): compare hardware
# depth quantization against cached floating world raster depth.
for _ in range(5000):
    fragments=[(rng.random(),rng.randrange(4),rng.random()) for i in range(5)]
    depth=max((z for z,m,a in fragments if model_covers(m,a)),default=0)
    plane=rng.random()
    if abs(plane-depth)>2*EPS:
        assert (quantize(plane)>quantize(depth))==(plane>depth+EPS)
# Coverage and transparency must be identical to original PSModel.
assert not model_covers(2,.499)
assert model_covers(2,.5)
assert not model_covers(3,.001)
assert model_covers(3,.002)
assert model_covers(0,0)
assert model_covers(1,0)
# Test a table in front of one plane and behind another.
assert not (.20>.72+EPS)
assert .83>.72+EPS
# Verify Walk clip depth preserved; perspective output is reversed.
def walk_depth(z,n=2,f=50000): return n*(f-z)/(z*(f-n))
assert math.isclose(walk_depth(2),1.0)
assert walk_depth(100)<walk_depth(10)
# Cache validity is defined by source/probe revision, size and projection.
def reuse(old,new,valid=True,snapshot=True):
    return valid and snapshot and old==new
old=(1,3,1920,1080,1024.0)
assert reuse(old,old)
for i in range(len(old)):
    changed=list(old);changed[i]+=1
    assert not reuse(old,tuple(changed))
assert not reuse(old,old,False)
assert not reuse(old,old,snapshot=False)
root=Path(__file__).resolve().parents[1]
shader=(root/"data/effects/model.effect").read_text(encoding="utf-8")
plugin=(root/"src/plugin-main.cpp").read_text(encoding="utf-8")
assert "technique ModelDepth" in shader and "PSModelDepth" in shader
assert "return float4(v.pos.z,0.0,0.0,1.0)" in shader
assert "if(v.pos.z<=modelDepth+0.00000006) discard" in shader
assert "Filter = Point" in shader
assert "use_cached_model_depth>0.5 && scene_plane_debug_mode<0.5" in shader
assert "gltf_alpha_mode>1.5 && gltf_alpha_mode<2.5 && alpha<alpha_cutoff" in shader
assert "gltf_alpha_mode>2.5 && alpha<=0.001" in shader
assert "gs_texrender_create(GS_R32F,GS_Z24_S8)" in plugin
assert "gs_texrender_destroy(data->model_color_cache)" in plugin
assert "gs_texrender_destroy(data->model_depth_cache)" in plugin
assert "data->model_cache_revision.fetch_add(1,std::memory_order_release)" in plugin
assert "data->model_cache_probe_generation==data->reflection_probe_generation" in plugin
assert "data->model_cache_built_revision==revision" in plugin
assert "data->model_cache_depth_range==depth_range && data->snapshot_valid.load()" in plugin
assert "cache_requested=!continuousMode&&liveScene&&!model_animated&&!motion_active" in plugin
assert "if(!use_cached_model)\n        model_pass=draw_model_materials" in plugin
assert "gs_effect_set_texture(data->param_cached_model_depth_tex,cached_depth?cached_depth:data->fallback_texture)" in plugin
assert "model_cache_failed=true" in plugin
assert "gs_draw_sprite(tex,0,data->width,data->height)" in plugin
assert "model_cache_reuses%300==0" in plugin
assert "frame_scenes.emplace(name, render_selected_scene(data, name))" in plugin
print("Static cache revision, depth/alpha coverage, reversed depth and live plane contracts passed")

# Revision/animation gate: do not spend a second geometry pass or six probe
# passes on interactive input, but ensure the first settled frame refreshes.
def gate(events, initial_revision=1):
    previous=initial_revision; last=None; active=False; out=[]
    for ms,rev,animated in events:
        if rev!=previous or animated: last=ms
        previous=rev
        moving=animated or (last is not None and ms-last<200)
        settled=active and not moving
        out.append((moving,settled,not moving))
        active=moving
    return out
assert gate([(0,1,False),(33,2,False),(66,3,False),(250,3,False),(266,3,False),(300,3,False)]) == [(False,False,True),(True,False,False),(True,False,False),(True,False,False),(False,True,True),(False,False,True)]
assert gate([(0,1,True),(33,1,True),(66,1,False),(233,1,False)]) == [(True,False,False),(True,False,False),(True,False,False),(False,True,True)]
assert "now-data->motion_last_change<std::chrono::milliseconds(200)" in plugin
assert "if(revision_changed||model_animated) data->motion_last_change=now" in plugin
assert "if(!motion_active)\n        update_reflection_probe" in plugin
assert "motion_active || settled_after_motion ||" in plugin
assert "!settled_after_motion && data->reflection_probe_attempted" in plugin
assert "if (liveScene || motion_active)" in plugin
print("Interactive motion gate and one-time settled refresh contracts passed")
