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
# Unreal baked lightmaps have a second vertex stream, distinct per-node
# batches and shared atlas GPU ownership. Both camera paths interpolate it.
assert 'EPIC_lightmap_textures' in loader and 'node_lightmap(*node)' in loader
assert 'lightmap_batches.emplace(key' in loader
assert 'vb->num_tex = 2' in plugin and 'vec2_set(&lightmap_uv[i]' in plugin
assert 'cached_atlas(item.lightmap.image)' in plugin
assert 'release_render_materials(data)' in plugin and 'glb_owned_textures.clear()' in plugin
assert 'float2 lightmap_uv : TEXCOORD1;' in shader
assert 'o.lightmap_projective=float3(v.lightmap_uv,1.0)' in shader
assert 'o.lightmap_projective=float3(v.lightmap_uv * perspective,perspective)' in shader
assert 'v.lightmap_projective.xy/v.lightmap_projective.z' in shader
assert 'uv+float2(0.0,0.5)' in shader and '0.01858136' in shader
assert 'if(use_lightmap>0.5)' in shader
assert 'return float4(ambient + direct + environment + emission, out_alpha)' in shader
for uniform in ['lightmap_tex','use_lightmap','lightmap_intensity','lightmap_scale','lightmap_add']:
    assert f'param_{uniform}' in plugin and f'"{uniform}"' in plugin
assert 'use_unreal_lightmaps.exchange' in plugin and 'unreal_lightmap_intensity.exchange' in plugin
# Baked GLB uses linear factors, separate sRGB sampling, AO, corrected tangent
# frame and energy-conserving metal handling. Legacy non-baked return remains.
assert 'base_linear = max(diffuse_color.rgb,0.0)*SRGBToLinear(base_sample.rgb)' in shader
assert 'base_linear*(1.0-metal)*irradiance*ao*normalDetail' in shader
assert 'localEnergy*0.35' in shader and 'BakedShoulder(hdr)' in shader
assert 'FilteredProbe(R,filteredRough)' in shader
assert 'BakedViewVector(v)' in shader and 'ViewToWorldDirection(reflect(-eye,specN))' in shader
assert 'm.occlusion_image=mapped(g->occlusion_texture)' in loader
assert 'cached_material(key+"/occlusion"' in plugin
assert 'gs_effect_set_texture(data->param_occlusion_tex' in plugin
assert 'float determinant=duv1.x*duv2.y-duv1.y*duv2.x' in shader
print("GLB, Unreal lightmaps and local keyboard controls source contracts passed")
