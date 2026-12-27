# Manual force-lighting fixture

Create a tiny OBJ with two adjacent quads using different materials in one file. Put this MTL beside it and reference it with `mtllib`:

```mtl
newmtl baked_unlit
Kd 0.80 0.22 0.08
Ke 0.02 0.01 0.00
illum 0

newmtl lit_reference
Ka 0.08 0.08 0.08
Kd 0.08 0.32 0.72
Ks 0.70 0.70 0.70
Ns 48
illum 2
```

Assign `baked_unlit` to the left quad and `lit_reference` to the right quad. Add this OBJ as a 3D Model source in OBS and set Rendering Mode to **Static Snapshot**.

1. With **Override MTL Illumination (Force Lighting)** off, the left quad should show its diffuse color/texture plus emission without changing when Ambient Intensity is moved. The right quad should respond to the lighting controls.
2. Turn Force Lighting on. The `illum 0` quad should now respond to lighting. Move Ambient Intensity and verify both the expected transition and the `illum 2` reference.
3. Close Properties and reopen it to verify the static snapshot refreshes with the final toggle and ambient value.

This is a manual OBS fixture recipe, not a runtime test result.
