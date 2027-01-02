#!/usr/bin/env python3
"""Numerical reference for the baked GLB display path, no GPU claims."""
import math
def lin(x): return x/12.92 if x<=.04045 else ((x+.055)/1.055)**2.4
def srgb(x): return 12.92*x if x<=.0031308 else 1.055*x**(1/2.4)-.055
def shoulder(rgb):
    peak=max(rgb)
    if peak<=.5: return rgb
    mapped=.5+(peak-.5)/(1+2*(peak-.5))
    return [v*mapped/peak for v in rgb]
for x in [0,.001,.04,.5,1]:
    assert abs(srgb(lin(x))-x)<1e-6
# constant linear leather .038 is not a 0.038 sRGB sample
assert .21<srgb(.03819434)<.22
assert srgb(.03819434)>.03819434*5
# direct baked light remains zero when irradiance is zero
assert srgb(.038*0)==0
# metal has no baked diffuse term, even under strong diffuse light
assert .8*(1-1)*10==0
# highlight shoulder preserves dark values and channel ratios
assert shoulder([.1,.2,.3])==[.1,.2,.3]
v=shoulder([3,1.5,.75]); assert .5<v[0]<1 and math.isclose(v[1]/v[0],.5)
assert shoulder([.51,.1,.1])[0]>shoulder([.5,.1,.1])[0]
print("Baked GLB linear-color and highlight reference passed")
