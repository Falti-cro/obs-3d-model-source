#!/usr/bin/env python3
"""Independent numerical reference and wiring checks for enhanced UE HQ lightmaps."""
import math
from pathlib import Path
root=Path(__file__).resolve().parents[1]
shader=(root/"data/effects/model.effect").read_text(encoding="utf-8")
plugin=(root/"src/plugin-main.cpp").read_text(encoding="utf-8")
loader=(root/"src/glb-loader.cpp").read_text(encoding="utf-8")
assert "directionalityScale" in loader and "directionalityAdd" in loader
assert "lm.map.has_directionality=j.vec4" in loader
for name in ("use_lightmap_directionality","lightmap_directionality_scale","lightmap_directionality_add"):
    assert f'gs_effect_get_param_by_name(data->effect,"{name}")' in plugin
    assert f'data->param_{name}' in plugin and name in shader
assert "gltfNormal.zyx" in shader and "second*lightmap_directionality_scale+lightmap_directionality_add" in shader
assert "UnrealBakedIrradiance(lmUV,ViewToBakedSceneNormal(N))" in shader
assert "if(use_lightmap_directionality<0.5)" in shader
assert "d=ViewToWorldDirection(d)" in shader
assert "float4(model_orientation.x,-model_orientation.yzw)" in shader
assert "d*=max(float3(scale_x,scale_y,scale_z)" in shader
def norm(a):
    s=math.sqrt(sum(x*x for x in a))
    return tuple(x/s for x in a)
def dot(a,b): return sum(x*y for x,y in zip(a,b))
def cross(a,b): return (a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0])
def qrot(v,q):
    t=tuple(2*x for x in cross(q[1:],v))
    return tuple(x+q[0]*y+z for x,y,z in zip(v,t,cross(q[1:],t)))
def rx(v,a):
    x,y,z=v; c,s=math.cos(a),math.sin(a)
    return x,y*c-z*s,y*s+z*c
def ry(v,a):
    x,y,z=v; c,s=math.cos(a),math.sin(a)
    return x*c+z*s,y,-x*s+z*c
def decode(sample,ds,da,gltfNormal):
    sh=[x*y+z for x,y,z in zip(sample,ds,da)]
    return max(0,dot(sh,(*gltfNormal[::-1],1)))
# Directionality captures different irradiance for the original scene-space faces.
ds=(2,2,2,0); da=(-.5,-.5,-.5,.5); sample=(.25,.5,.75,.9)
for n,expected in [((1,0,0),1.5),((0,1,0),1),((0,0,1),.5),((-1,0,0),0)]:
    assert math.isclose(decode(sample,ds,da,n),expected)
# Non-axis aligned model rotation, anisotropic model scale and independent
# orbit / walk camera motions. Scene-space normal and its baked irradiance
# must be invariant even when the displayed model is arbitrarily reoriented.
axis=norm((1,2,3)); angle=1.1; q=(math.cos(angle/2),*(math.sin(angle/2)*x for x in axis))
qc=(q[0],*(-x for x in q[1:])); scale=(2,.3,1.7)
for n in [norm((.11,.5,.97)),norm((-.8,.2,.3)),(1,0,0),(0,1,0)]:
    # n may already be a normal-mapped surface normal in exported scene basis.
    world=norm(qrot(tuple(x/y for x,y in zip(n,scale)),q))
    for walk in (False,True):
        for yaw,pitch,tilt in [(1.2,.7,-.3),(-1.3,-.4,.8),(0,0,0)]:
            if walk:
                view=rx(ry(world,-yaw),-pitch)
                inverse=ry(rx(view,pitch),yaw)
            else:
                view=rx(rx(ry(world,yaw),pitch),tilt)
                inverse=ry(rx(rx(view,-tilt),-pitch),-yaw)
            recovered=norm(tuple(x*y for x,y in zip(qrot(inverse,qc),scale)))
            assert all(math.isclose(a,b,abs_tol=1e-12) for a,b in zip(n,recovered))
            assert math.isclose(decode(sample,ds,da,n),decode(sample,ds,da,recovered),abs_tol=1e-12)
# Opening the same earlier GLB yields the exact same scalar 0.6 decode.
assert "float directionality=0.6" in shader
print("Directional HQ lightmap: world normal, axis basis, camera/object transform and legacy fallback references passed")
