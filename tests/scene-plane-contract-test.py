#!/usr/bin/env python3
"""Static regression checks for the OBS scene plane source path."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
plugin = (root / "src/plugin-main.cpp").read_text(encoding="utf-8")
effect = (root / "data/effects/model.effect").read_text(encoding="utf-8")

assert 'obs_data_set_default_int(settings, "scene_plane_count", 1)' in plugin
assert 'scene_planes::key(i, name)' in plugin
assert 'std::vector<scene_planes::Plane> planes' in plugin
assert 'obs_properties_add_int_slider(group, key("scale_percent").c_str(), "Plane Scale (%)", 10, 800, 1)' in plugin
assert 'obs_data_set_default_int(settings, key("scale_percent").c_str(), 100)' in plugin
assert 'scene_planes::scaled_dimensions(read("width"), read("height")' in plugin
assert 'p.width = dimensions[0]' in plugin and 'p.height = dimensions[1]' in plugin
assert 'depth_bounds.plane_width = plane.width' in plugin
assert 'depth_bounds.plane_height = plane.height' in plugin
assert 'for (const auto &plane : planes)' in plugin
assert 'rebuild_scene_plane_groups' in plugin
assert 'frame_scenes.emplace(name, render_selected_scene(data, name))' in plugin
assert 'prune_scene_captures(data, wanted)' in plugin
assert 'max_depth = std::max(max_depth, scene_depth::half_range(depth_bounds))' in plugin
assert 'if ((!live_scene_texture && plane.debug_mode != 2) || !data->scene_plane_vertices) continue' in plugin
assert "scene_contains_model(scene, model_name)" in plugin
assert "gs_texrender_reset(target)" in plugin
assert "gs_clear(GS_CLEAR_COLOR | GS_CLEAR_DEPTH, &clear, 0.0f, 0)" in plugin
assert "obs_source_video_render(scene_source)" in plugin
assert "gs_stage_texture(data->readback, texture)" not in plugin[plugin.index("gs_texture_t *render_selected_scene"):plugin.index("void source_render")]

scene_shader = effect[effect.index("SceneOutput VSScenePlane"):effect.index("float DistributionGGX")]
assert "p = RotateByQuaternion(p, model_orientation)" in scene_shader
assert "p *= float3(scale_x, scale_y, scale_z)" in scene_shader
assert "p.z += position_z" in scene_shader
assert "position_x + camera_pan_x" in scene_shader and "position_y + camera_pan_y" in scene_shader
assert "SourceRenderGuard render_guard(data)" in plugin
assert "pending_view_slot.exchange(-1)" in plugin
assert "liveScene || model_animated" in plugin
assert "cache_requested=!continuousMode&&liveScene&&!model_animated" in plugin
assert "focalLength / viewDepth" in scene_shader
assert "mul(float4(p, 1.0), ViewProj)" in scene_shader
assert "if (color.a <= 0.001)" in scene_shader and "discard;" in scene_shader
assert 'technique ScenePlane' in effect
assert 'scene_plane_debug_mode > 1.5' in effect
assert 'if (scene_plane_debug_mode != 0) gs_enable_depth_test(false)' in plugin
assert 'obs_source_inc_showing(ref)' in plugin
assert 'obs_source_dec_showing(previous)' in plugin
assert 'info.hide = source_hide' in plugin

plane_pass = plugin[plugin.index("if ((!live_scene_texture && plane.debug_mode != 2)"):plugin.index('while (gs_effect_loop(data->effect, "ScenePlane"))')]
for param in ("width", "height", "scale_x", "scale_y", "scale_z", "position_x", "position_y", "position_z",
              "camera_orbit_x", "camera_orbit_y", "camera_zoom", "camera_height", "camera_tilt", "camera_fov",
              "camera_pan_x", "camera_pan_y", "model_orientation", "scene_plane_debug_mode",
              "scene_plane_x", "scene_plane_y", "scene_plane_z", "scene_plane_width", "scene_plane_height", "scene_plane_yaw", "scene_plane_pitch", "scene_plane_roll"):
    assert f"data->param_{param}" in plane_pass, f"ScenePlane did not rebind {param} after technique end"
assert 'obs_data_set_default_double(settings, key("yaw").c_str(), 180.0)' in plugin
assert 'p.yaw = read("yaw")' in plugin
overlay = plugin[plugin.index("class LightDirectionOverlay"):plugin.index("class CameraInteractionEventFilter")]
assert "setExpanded(false)" in overlay
assert "setFixedSize(128,28)" in overlay
assert "static constexpr int expandedSize_=204" in overlay
assert "static constexpr double instrumentScale_=0.70" in overlay
assert overlay.count("const double focal=126.0*instrumentScale_") == 2
assert "if(!expanded_) return" in overlay
assert "setExpanded(!expanded_)" in overlay
assert 'toggle_->setText(QStringLiteral("Light instrument"))' in overlay
assert 'toggle_->setText(QStringLiteral("Hide"))' in overlay
assert "toggle_->setGeometry(width()-51,height()-28,47,24)" in overlay
print("scene-plane contract checks passed (static source checks; OBS graphics runtime not exercised)")
