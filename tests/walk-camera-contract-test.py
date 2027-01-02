#!/usr/bin/env python3
from pathlib import Path
root=Path(__file__).resolve().parents[1]
shader=(root/"data/effects/model.effect").read_text(encoding="utf-8")
plugin=(root/"src/plugin-main.cpp").read_text(encoding="utf-8")
assert "float4 WalkClip(float3 p)" in shader
assert "nearPlane*(farPlane-p.z)/(farPlane-nearPlane),p.z" in shader
assert "float nearPlane=2.0;" in shader and "float farPlane=50000.0;" in shader
assert "o.pos=WalkClip(vp)" in shader and "o.pos=WalkClip(WalkView(p))" in shader
assert shader.count("o.uv_projective=float3(v.uv.x,1.0-v.uv.y,1.0)")==2
assert shader.count("o.pos = mul(float4(p, 1.0), ViewProj);")==2
assert "obs_data_set_default_int(settings,\"navigation_mode\",0)" in plugin
assert "if(!walkMode){endAltOrbit();finishKeys();}" in plugin
assert "if (walkMode && (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease))" in plugin
assert "walk_camera::move(read_walk_settings(settings),-horizontal" in plugin
assert "if(walkMode)" in plugin
assert "if(!movement_timer_->isActive()&&!alt_pointer_.active)finish_slider_edit(sourceName)" in plugin
assert "p.navigation_mode=data->navigation_mode" in plugin
assert "put(\"walk_yaw\",p.walk.yaw)" in plugin
assert "bind_walk_uniforms(data,radians)" in plugin
assert "if(data->navigation_mode==0) draw_perspective_guides" in plugin
assert "if(walkMode && !movement_timer_->isActive())startMovementTimer();" in plugin
assert "GetAsyncKeyState(vk)&0x8000" in plugin
assert "const HWND foreground=GetForegroundWindow()" in plugin and "GetAncestor(foreground,GA_ROOT)==root" in plugin
assert "walk_input::eligible(foregroundProperties()" in plugin
assert "if(!walkInputEligible())" in plugin
assert "(!walkMode || active_button_==Qt::NoButton)" in plugin
assert "const bool w=physicalDown('W'),a=physicalDown('A'),s=physicalDown('S'),d=physicalDown('D')" in plugin
assert "walk_input::keepPolling(active_button_!=Qt::NoButton" in plugin
key_tick=plugin.split("    void moveCameraKeys() {",1)[1].split("    bool isInsideLightGizmo",1)[0]
assert "source_->navigation_mode!=1" in key_tick
assert 'obs_data_get_int(settings,"navigation_mode")!=1' in key_tick
assert 'walk_input::speed(obs_data_get_double(settings,"walk_speed"),physicalDown(VK_SHIFT))' in key_tick
assert "walk_input::step_seconds" in key_tick
assert "const bool q=physicalDown('Q'),e=physicalDown('E')" in key_tick
assert "vertical*seconds*speed/norm" in key_tick
assert "walk_camera::orbit_focus(p," in plugin
assert "QCursor::pos()" in plugin
assert "physicalDown(VK_LMENU)||physicalDown(VK_RMENU)" in plugin
assert "alt_timer->setInterval(16)" in plugin
assert "walk_input::alt_eligible" in plugin
assert "alt_pointer_.sample(true,local.x(),local.y())" in plugin
assert "pollAltOrbit();" in plugin
assert "alt_orbit_distance_=automatic_walk_focus(source_,p)" in plugin
assert "setMouseTracking(true)" in plugin
assert "movement_timer_->setInterval(16)" in plugin
assert 'obs_data_set_default_double(settings,"walk_speed",walk_input::default_speed)' in plugin
assert 'Qt::Key_Q||key==Qt::Key_E' in plugin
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
assert properties.index('"saved_views", "Camera Flights"') < properties.index('"camera_section", "Camera"') < properties.index('"file_section", "Model & File"')
assert properties.index('"lighting_section", "Lighting & Environment"') < properties.index('"rendering_section","Rendering & Guides"')
assert "obs_property_set_long_description(rendering_mode" in properties
assert "obs_properties_add_text(\n        props, \"rendering_mode_info\"" not in properties
assert "properties_ui::decorate(content,state_)" in plugin
assert "walk_camera::pan_drag(p,widgetDelta.x(),widgetDelta.y()," in plugin
assert 'obs_properties_add_float_slider(walking,"walk_fov","Field of View (Walk, °)",20.0,110.0,0.1)' in properties
assert 'obs_properties_add_float_slider(orbit,"camera_fov","Field of View (Orbit, °)",20.0,100.0,0.1)' in properties
assert properties.index('auto *walking=') < properties.index('auto *walk_zoom=') < properties.index('auto *walk_fov=') < properties.index('"walk_camera_controls","Walk Camera"') < properties.index('"reset_camera_view"')
assert properties.count('obs_properties_add_float_slider(walking,"walk_fov"')==1
assert 'obs_property_set_visible(walk_props,walking_selected)' in properties
assert 'obs_property_set_visible(orbit_props,!walking_selected)' in properties
assert 'if(walking)obs_property_set_visible(walking,walk)' in plugin
assert 'if(orbit)obs_property_set_visible(orbit,!walk)' in plugin
assert 'gs_effect_set_float(data->param_walk_fov,static_cast<float>(data->walk.fov))' in plugin
assert 'tan(walk_fov*' in shader
assert 'obs_properties_add_float_slider(walking,"walk_zoom","Zoom (Walk)",0.10,5.0,0.01)' in properties
assert 'obs_properties_add_float(walking,"walk_dolly_focus"' not in properties
assert '"Shot 1", "Shot 2", "Shot 3"' in properties
update=plugin.split("void source_update(void *opaque, obs_data_t *settings)",1)[1].split("uint32_t source_width",1)[0]
assert 'obs_source_update_properties(' not in update
assert 'data->camera_ui_revision->fetch_add(1,std::memory_order_release)' in update
assert 'refreshDollyControls()' in plugin and 'refreshCameraSliders();' in plugin
assert 'properties_ui::syncNumericControl(spin,doubleSlider,value)' in plugin
assert 'QApplication::mouseButtons()!=Qt::NoButton' in plugin
# Every numeric control that a recall modifies is refreshed in-place.
for key in ("camera_orbit_x","camera_orbit_y","camera_zoom","camera_fov","camera_pan_x","camera_pan_y","camera_height","camera_tilt",
            "walk_x","walk_y","walk_z","walk_yaw","walk_pitch","walk_zoom","walk_fov","position_x","position_y","position_z","rotation_x","rotation_y","rotation_z"):
    refresh=plugin.split("void refreshCameraSliders()",1)[1].split("void finishInteraction",1)[0]
    assert key in refresh,key
persist=plugin.split("void persist_current_view(ModelSource *data)",1)[1].split("void autorotate_hotkey",1)[0]
assert 'data->camera_ui_revision->fetch_add(1,std::memory_order_release)' in persist
assert 'data->settings_orientation=data->orientation' in persist
assert 'data->settings_rotation[i]=static_cast<float>(target.rotation_controls[i])' in persist
assert 'obs_source_update_properties(' not in persist
assert 'put("rx_control",p.rotation_controls[0])' in plugin
assert 'p.has_rotation_controls=obs_data_has_user_value' in plugin
assert 'obs_data_set_default_double(settings,"walk_zoom",1.0)' in plugin
assert 'walk_dolly_zoom' not in plugin
assert 'walk_camera::same_viewpoint(data->walk,requested_walk)' in plugin
assert '!reset_walk&&!path_changed&&!restoring_snapshot&&!was_transitioning' in plugin
assert 'write_walk_settings(settings,result.pose)' in plugin
assert 'obs_data_set_double(settings,"walk_dolly_focus",p.focus)' in plugin
assert 'walk_camera::distance_zoom(data->walk,requested_walk.zoom,focus)' in plugin
assert 'data->walk_focus_valid?data->walk.focus:automatic_walk_focus(data,data->walk)' in plugin
assert 'walk_focus::pick(r,data->mesh,data->walk_focus_bounds,planes)' in plugin
assert 'data->walk_focus_bounds=walk_focus::build_bounds(data->mesh)' in plugin
assert 'data->walk_focus_valid=false' in plugin
assert 'walk_camera::dolly_zoom(zoomed.pose,requested_walk.fov,zoomed.focus)' in plugin
assert 'float focal=1.0/max(tan(walk_fov*' in shader and 'uniform float walk_zoom' not in shader
assert 'param_walk_zoom' not in plugin
assert 'put("walk_zoom",p.walk.zoom)' in plugin
assert 'p.walk.zoom=number("walk_zoom")' in plugin
assert 'put("walk_dolly_focus",p.walk.focus)' in plugin
assert 'p.walk.focus=number("walk_dolly_focus")' in plugin
assert plugin.index("const auto result=walk_camera::dolly_zoom") < plugin.index("obs_data_t *new_snapshot = create_settings_snapshot(settings)",plugin.index("const auto result=walk_camera::dolly_zoom"))
print("Walk and properties source contracts passed")
