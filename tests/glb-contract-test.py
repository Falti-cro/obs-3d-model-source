#!/usr/bin/env python3
"""Source contracts for the additive GLB path and local keyboard controls."""
from pathlib import Path
root=Path(__file__).resolve().parents[1]
plugin=(root/"src/plugin-main.cpp").read_text(encoding="utf-8")
shader=(root/"data/effects/model.effect").read_text(encoding="utf-8")
loader=(root/"src/glb-loader.cpp").read_text(encoding="utf-8")
assert "glb::load(data->path,data->mesh,data->error) : obj::load" in plugin
assert '"3D models (*.obj *.glb)' in plugin
assert "QByteArray::fromRawData" in plugin and "QImageReader reader(&buffer)" in plugin
assert "item.material.metallic_roughness_image,2,item.material.metallic" in plugin
assert "item.material.metallic_roughness_image,1,item.material.roughness" in plugin
assert "material.material.double_sided ? GS_NEITHER : GS_BACK" in plugin
assert "gs_effect_set_float(data->param_gltf_alpha_mode" in plugin
assert "if (out_alpha < alpha_cutoff) discard" in shader
assert "float out_alpha = base_color.a * opacity" in shader
assert "cgltf_load_buffers(&opt,data.get(),nullptr)" in loader
assert "cgltf_validate(data.get())" in loader
assert "cgltf_node_transform_world" in loader
assert "if(!expanded_) return" in plugin
keys=plugin[plugin.index("class CameraInteractionEventFilter"):plugin.index("class PropertiesVisibilityTracker")]
for key in ("W","A","S","D"):
    assert f"Qt::Key_{key}" in keys
assert "obsQtDisplay_->hasFocus()" in keys
assert "Qt::ShiftModifier" in keys
assert "QEvent::FocusOut" in keys and "finishKeys()" in keys
# Since v0.4.3 keyboard input belongs solely to Walk: actual camera
# translation, never the legacy Orbit pan/zoom settings.
tick=keys.split("void moveCameraKeys() {",1)[1].split("bool isInsideLightGizmo",1)[0]
assert 'walk_camera::move(read_walk_settings(settings),-horizontal' in tick
assert 'write_walk_settings(settings,pose)' in tick
assert 'camera_pan_x' not in tick and 'camera_zoom' not in tick
print("GLB and local keyboard controls source contracts passed")
