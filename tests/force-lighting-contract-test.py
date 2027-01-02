#!/usr/bin/env python3
"""Source contract checks for force-lighting runtime updates and material passes."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
plugin = (root / "src/plugin-main.cpp").read_text(encoding="utf-8")
shader = (root / "data/effects/model.effect").read_text(encoding="utf-8")

assert "std::atomic<bool> force_lighting{true}" in plugin
update_start = plugin.index("void source_update(void *opaque")
update_end = plugin.index("uint32_t source_width", update_start)
update = plugin[update_start:update_end]
assert 'const bool next_force_lighting = obs_data_get_bool(settings, "force_lighting")' in update
assert 'data->force_lighting.exchange(next_force_lighting)' in update
assert 'data->snapshot_valid.store(false)' in update[update.index('data->force_lighting.exchange(next_force_lighting)'):]

assert "data->force_lighting.load(std::memory_order_relaxed)" in plugin
loop = plugin.index("for (const auto &material : data->render_materials)", plugin.index("bool draw_model_materials"))
assert "draw_model_materials(data,radians,frame_force_lighting,frame_lightmaps,frame_lightmap_intensity)" in plugin[plugin.index("void source_render"):]
tech = plugin.index('gs_effect_loop(data->effect, "Custom1")', loop)
assert plugin.index("bind_shared_model_uniforms(data, radians, frame_force_lighting)", loop) < tech
assert "gs_effect_set_float(data->param_force_lighting" in plugin[plugin.index("void bind_shared_model_uniforms"):loop]

ps = shader[shader.index("float4 PSModel"):shader.index("// Lightweight FXAA")]
unlit = ps.index("if (illumination_model < 0.5 && force_lighting < 0.5)")
first_pbr = ps.index("float metal = saturate(metallic)")
assert unlit < first_pbr
assert "return float4(base_color.rgb + emission, out_alpha)" in ps
assert "float out_alpha = base_color.a * opacity;" in ps
assert "if (illumination_model < 0.5 && force_lighting < 0.5)" not in ps[first_pbr:]

assert "illumination_model >= 2.0 || force_lighting > 0.5" in ps
print("force-lighting contract checks passed")
