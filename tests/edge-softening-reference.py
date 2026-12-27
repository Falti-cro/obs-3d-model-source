#!/usr/bin/env python3
"""CPU bilinear reference and source contracts for premultiplied Gaussian blur."""
from pathlib import Path
import math
ROOT = Path(__file__).resolve().parents[1]
PLUGIN = (ROOT / "src/plugin-main.cpp").read_text(encoding="utf-8")
SHADER = (ROOT / "data/effects/model.effect").read_text(encoding="utf-8")

def sample(image, x, y):
    x = max(0, min(len(image[0])-1, x))
    y = max(0, min(len(image)-1, y))
    xi, yi = math.floor(x), math.floor(y)
    xj, yj = min(len(image[0])-1, xi+1), min(len(image)-1, yi+1)
    dx,dy = x-xi,y-yi
    return tuple((1-dy)*((1-dx)*image[yi][xi][c]+dx*image[yi][xj][c]) +
                 dy*((1-dx)*image[yj][xi][c]+dx*image[yj][xj][c]) for c in range(4))

def blur(image, x, y, radius, optimized=True):
    if radius <= 1 and optimized:
        offset, weights = [-0.6*radius,0,0.6*radius],[5,6,5]
    else:
        offset, weights = [radius*i/2 for i in [-2,-1,0,1,2]],[1,4,6,4,1]
    result = [0.]*4
    for dy, wy in zip(offset,weights):
        for dx, wx in zip(offset,weights):
            for c, v in enumerate(sample(image,x+dx,y+dy)):
                result[c] += v*wx*wy/256.
    return result

def close(a,b):
    return max(abs(x-y) for x,y in zip(a,b))<1e-10

orange = (0.8, 0.2, 0.05, 1.0)
transparent = (0.0,0.0,0.0,0.0)
black = (0.0,0.0,0.0,1.0)
edge = [[transparent if x<12 else orange for x in range(25)] for _ in range(25)]
opaque = [[black if x<12 else orange for x in range(25)] for _ in range(25)]
diagonal = [[transparent if x+y<24 else orange for x in range(25)] for y in range(25)]
flat = [[orange]*25 for _ in range(25)]
for r in (0.1,0.7,1.,1.01,2.,3.,5.):
    for image in (edge,opaque,diagonal,flat):
        if r<=1:
            for x in range(9,15):
                for y in range(9,15):
                    assert close(blur(image,x,y,r),blur(image,x,y,r,False))
    assert close(blur(flat,12,12,r),orange)
    alphas=[blur(edge,x,12,r)[3] for x in range(25)]
    assert all(a<=b+1e-10 for a,b in zip(alphas,alphas[1:])), "edge is not monotonic"
    for x in range(25):
        out = blur(edge,x,12,r)
        # Premultiplied orange retains its hue through the transparent edge.
        assert close(out,[c*out[3] for c in orange])
        assert close(blur(opaque,x,12,r)[3:], [1.])
assert 0 < blur(edge,11,12,0.7)[3] < 1
assert blur(edge,9,12,5)[3] > blur(edge,9,12,2)[3]
# Both paths explicitly rebind uniform and use matching premultiplied blend.
assert PLUGIN.count('gs_effect_set_float(data->param_edge_softening, frame_softening);') == 2
assert PLUGIN.count('if (frame_softening > 0.0f) {') == 2
for i in [i for i in range(len(PLUGIN)) if PLUGIN.startswith('gs_effect_loop(data->effect, "Draw")',i)]:
    snippet=PLUGIN[i-800:i]
    assert 'gs_effect_set_float(data->param_edge_softening, frame_softening);' in snippet
    assert 'GS_BLEND_ONE, GS_BLEND_INVSRCALPHA' in snippet
assert 'obs_data_set_default_double(settings, "edge_softening_pixels", 0.0)' in PLUGIN
assert '"Edge Softening (pixels)", 0.0, 5.0, 0.1' in PLUGIN
assert "if (edge_softening_pixels <= 0.0)" in SHADER
assert "return LegacyFXAA(v);" in SHADER
assert "SofteningRowSmall" in SHADER and "SofteningRow" in SHADER
print("edge-softening bilinear-reference and source contract checks passed")
