#!/usr/bin/env python3
from pathlib import Path
root=Path(__file__).resolve().parents[1]
shader=(root/"data/effects/model.effect").read_text()
plugin=(root/"src/plugin-main.cpp").read_text()
assert "float4 WalkClip(float3 p)" in shader
assert "nearPlane*(farPlane-p.z)/(farPlane-nearPlane),p.z" in shader
assert "float nearPlane=2.0;" in shader and "float farPlane=50000.0;" in shader
assert "o.pos=WalkClip(vp)" in shader and "o.pos=WalkClip(WalkView(p))" in shader
assert shader.count("o.uv_projective=float3(v.uv.x,1.0-v.uv.y,1.0)")==2
assert shader.count("o.pos = mul(float4(p, 1.0), ViewProj);")==2
assert "obs_data_set_default_int(settings,\"navigation_mode\",0)" in plugin
assert "if(!walkMode)finishKeys()" in plugin
assert "if (walkMode && (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease))" in plugin
assert "walk_camera::move(read_walk_settings(settings),-horizontal" in plugin
assert "if(walkMode)" in plugin
assert "if(!movement_timer_->isActive())finish_slider_edit(sourceName)" in plugin
assert "p.navigation_mode=data->navigation_mode" in plugin
assert "put(\"walk_yaw\",p.walk.yaw)" in plugin
assert "bind_walk_uniforms(data,radians)" in plugin
assert "if(data->navigation_mode==0) draw_perspective_guides" in plugin
assert "if(walkMode && !movement_timer_->isActive())startMovementTimer();" in plugin
assert "GetAsyncKeyState(vk)&0x8000" in plugin
assert "GetForegroundWindow()==reinterpret_cast<HWND>(dialog->winId())" in plugin
assert "walk_input::eligible(foregroundProperties()" in plugin
assert "if(!walkInputEligible())" in plugin
assert "(!walkMode || active_button_==Qt::NoButton)" in plugin
assert "const bool w=physicalDown('W'),a=physicalDown('A'),s=physicalDown('S'),d=physicalDown('D')" in plugin
assert "walk_input::keepPolling(active_button_!=Qt::NoButton" in plugin
key_tick=plugin.split("    void moveCameraKeys() {",1)[1].split("    bool isInsideLightGizmo",1)[0]
assert "source_->navigation_mode!=1" in key_tick
assert 'obs_data_get_int(settings,"navigation_mode")!=1' in key_tick
assert "const double speed=physicalDown(VK_SHIFT)?1.0:0.20;" in key_tick
assert "camera_zoom" not in key_tick and "camera_pan_x" not in key_tick
assert "movement_keys_" not in plugin
selector=plugin.split("class NavigationModeOverlay final",1)[1].split("// Handles camera gestures",1)[0]
assert 'setWindowFlags(Qt::Tool|Qt::FramelessWindowHint|Qt::WindowDoesNotAcceptFocus)' in selector
assert 'setAttribute(Qt::WA_ShowWithoutActivating)' in selector
assert 'QPoint offset(8,8)' in selector
assert 'obs_weak_source_get_source(weak_)' in selector
assert 'obs_weak_source_release(weak_)' in selector
assert 'obs_data_set_int(settings,"navigation_mode",mode)' in selector
assert selector.count("obs_data_set_")==1
assert "obs_source_update_properties(source)" in selector
assert "nativeModeDiffers(mode)" in selector
assert "new NavigationModeOverlay(source->source,display,dialog)" in plugin
assert "isInsideNavigationSwitch(mouse->globalPosition())" in plugin
assert 'walking_selected=obs_data_get_int(settings,"navigation_mode")==1' in plugin
properties=plugin.split("obs_properties_t *source_properties(void *opaque)",1)[1]
assert properties.index('"saved_views", "Saved Views"') < properties.index('"camera_section", "Camera"') < properties.index('"file_section", "Model & File"')
assert properties.index('"lighting_section", "Lighting & Environment"') < properties.index('"rendering_section","Rendering & Guides"')
assert "obs_property_set_long_description(rendering_mode" in properties
assert "obs_properties_add_text(\n        props, \"rendering_mode_info\"" not in properties
assert "properties_ui::decorate(content,state_)" in plugin
print("Walk and properties source contracts passed")
