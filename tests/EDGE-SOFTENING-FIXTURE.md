# Manual Edge Softening fixture

Use a studio scene with a hard diagonal wall/floor boundary and thin high-contrast details such as ceiling trim, a desk edge, foliage, and dotted floor joints. Set **Edge Softening (pixels)** to `0`, then `0.7`, then `2`, then `5`. Verify that `0` matches legacy output, intermediate values gently soften silhouettes and trim without creating a second contour, and `5` gives the intentionally softer look.

Check both Continuous Rendering and Static Snapshot: change the slider while Properties is open, then close/reopen Properties and confirm the cached Draw path uses the selected value. The live scene plane remains rendered into its existing target; the filter is only in the final Draw effect and allocates no new target.

**Save Snapshot as PNG** reads `data->target` directly, before the final Draw effect. This change intentionally leaves that raw PNG path unchanged; the PNG therefore does not include Edge Softening.
