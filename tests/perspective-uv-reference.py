#!/usr/bin/env python3
"""Perspective interpolation regression for the manual XY projection in OBS."""
from pathlib import Path
from math import sin, cos, radians

shader = (Path(__file__).resolve().parents[1] / "data/effects/model.effect").read_text(encoding="utf-8")
for vertex, pixel, end in [
    ("ModelOutput VSModel", "float4 PSModel", "// Lightweight FXAA"),
    ("SceneOutput VSScenePlane", "float4 PSScenePlane", "float DistributionGGX"),
]:
    vs_end=shader.index("SceneOutput VSScenePlane") if vertex.startswith("ModelOutput") else shader.index("float4 PSScenePlane")
    vs = shader[shader.index(vertex):vs_end]
    ps = shader[shader.index(pixel):shader.index(end, shader.index(pixel))]
    assert "mul(float4(p, 1.0), ViewProj)" in vs
    assert "float perspective = focalLength / viewDepth;" in vs
    assert "float3(v.uv.x * perspective, (1.0 - v.uv.y) * perspective, perspective)" in vs
    assert "v.uv_projective.xy / v.uv_projective.z" in ps
    assert "Sample(materialSampler, v.uv)" not in ps
    assert "Sample(textureSampler, v.uv)" not in ps
    assert "ddx(v.uv)" not in ps
assert shader.count("float3 uv_projective : TEXCOORD0;") == 2

def barycentric(point, tri):
    x,y = point
    (ax,ay),(bx,by),(cx,cy) = tri
    den = (by-cy)*(ax-cx)+(cx-bx)*(ay-cy)
    a = ((by-cy)*(x-cx)+(cx-bx)*(y-cy))/den
    b = ((cy-ay)*(x-cx)+(ax-cx)*(y-cy))/den
    return (a,b,1-a-b)

def transform(u,v,yaw,pitch):
    x,y,z = 2*u-1, 2*v-1, 0
    x,z = x*cos(yaw)+z*sin(yaw), -x*sin(yaw)+z*cos(yaw)
    y,z = y*cos(pitch)-z*sin(pitch), y*sin(pitch)+z*cos(pitch)
    return x,y,z

def project(p):
    x,y,z = p
    q=2.0/(2.0+z)
    return (x*q,y*q),q

corners = [(0.,0.),(1.,0.),(1.,1.),(0.,1.)]
splits = [((0,1,2),(0,2,3)), ((0,1,3),(1,2,3))]
max_affine_error = 0.
count = 0
for yaw,pitch in [(0,0),(50,0),(-50,0),(50,25),(-50,-25)]:
    yaw,pitch = radians(yaw),radians(pitch)
    verts = [transform(*uv,yaw,pitch) for uv in corners]
    projected = [project(p) for p in verts]
    for triangles in splits:
        for i in range(1,20):
            for j in range(1,20):
                expected = (i/20,j/20)
                screen,_ = project(transform(*expected,yaw,pitch))
                for tri in triangles:
                    w = barycentric(screen, [projected[k][0] for k in tri])
                    if min(w) < -1e-10:
                        continue
                    q = [projected[k][1] for k in tri]
                    denom = sum(a*b for a,b in zip(w,q))
                    fixed = [sum(w[n]*q[n]*corners[k][c] for n,k in enumerate(tri))/denom for c in range(2)]
                    old = [sum(w[n]*corners[k][c] for n,k in enumerate(tri)) for c in range(2)]
                    assert max(abs(a-b) for a,b in zip(fixed, expected)) < 1e-9
                    if yaw == pitch == 0:
                        assert max(abs(a-b) for a,b in zip(old, fixed)) < 1e-9
                    max_affine_error = max(max_affine_error, *(abs(a-b) for a,b in zip(old, expected)))
                    count += 1
assert count >= 5*2*19*19
assert max_affine_error > 0.05
print(f"Perspective UV: {count} samples passed; old worst UV error {max_affine_error:.3f}. Both diagonals, front and oblique views.")
