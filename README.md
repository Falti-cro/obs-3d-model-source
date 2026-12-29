# 3D Model

A native Windows x64 OBS Studio source for rendering Wavefront OBJ and binary glTF (GLB) static models.

## Features

- Loads OBJ geometry and referenced MTL materials, or self-contained GLB 2.0 static models with embedded PNG/JPEG textures and node transforms.
- Properties: collapsible sections with Saved Views first, Store/Recall side by side, individually expandable scene planes, and Rendering & Guides last. Expansion state is remembered during this OBS session, separate from source settings.
- Navigation Mode: original Orbit controls, or separate Walk (first person) camera with true camera translation and clip-space perspective/depth. In Walk, click the preview, hold WASD for fine positioning (0.20 model units/s) or Shift for 1.0 unit/s, left-drag to look, right/middle-drag to strafe/raise or lower at one fifth of the old speed (Shift restores full speed), and wheel to dolly. The independent Walk (20–110°) and Orbit (20–100°) Field of View sliders appear immediately below Navigation Mode under the relevant Orbit Camera or Walk Camera heading in the Camera section; Reset View follows the complete group. FOV Reference Distance is a precise numeric field. Walk Zoom (0.10–5.0×, default 1.0) physically moves the camera at a fixed lens angle, using Orbit's old/new zoom-distance ratio. Walk Field of View changes perspective, adjusting actual camera distance and lens angle together to keep the chosen reference plane's apparent size stable. FOV Reference Distance specifies the subject distance in normalized model units (default 0.5) and updates during Zoom/FOV. Zoom, FOV, position and reference distance are saved with the camera view. The camera controls are updated in place without reloading the Properties dialog. In Walk, WASD is sampled independently of the native preview's mouse capture, even when keys are pressed after mouse-down. Movement stops on release or foreground loss. WASD is exclusive to Walk; Orbit uses its original mouse controls and sliders. The top-left Orbit / Walk selector in the Properties preview switches modes with one click, keeps both camera poses and FOV values, and stays synchronized with Navigation Mode. It is an editor-only overlay, never part of the rendered source. No collision/physics; Walk can enter any room. Separate XYZ/yaw/pitch/FOV controls and smooth same-mode saved camera flights; switching projection modes is a cut. Perspective guides remain Orbit-only.
- Supports diffuse, normal, metallic and roughness texture maps, with perspective-correct interpolation on OBJ geometry and live scene planes.
- Loads an optional environment map.
- Provides independent X/Y/Z controls for model position, rotation and scale.
- Supports mouse-driven model rotation and camera interaction directly in the OBS Properties preview, with a collapsible 70%-sized Light instrument and synchronized controls.
- Provides camera zoom, height, tilt, field of view and pan controls.
- Stores three per-instance camera/model views and recalls them with assignable OBS hotkeys using smooth quaternion-based travel.
- Supports a dynamic list of live OBS scene planes (0–32 per source). Each has independent scene selection, XYZ placement, width/height, uniform Plane Scale (10–800%, default 100%) and yaw/pitch/roll, with shared camera perspective and depth occlusion. Reusing the same scene on multiple planes captures it only once per frame. New planes default to yaw 180°; explicitly saved yaw values remain unchanged. Existing single-plane settings are retained as Plane 1.
- Supports autorotation on each axis, with adjustable RPM.
- Uses a white directional light with adjustable direction and intensity.
- Includes perspective guide lines for the X, Y and Z axes.
- Supports Continuous Rendering (live 3D) and Static Snapshot (low GPU usage). In Static Snapshot mode, the preview updates while the Properties window is open; when it closes, OBS keeps the last rendered image and 3D rendering pauses until the window is opened again or a setting changes. An active live scene plane keeps the renderer updating so its contents remain live.
- Saves the current model snapshot as a PNG file.
- Renders with transparency into OBS.

## Requirements

- OBS Studio 28.1.2 (Windows x64)
- Windows 10/11 x64

## Installation

The studio prototype is a test-only branch. Its build artifacts are available under the branch’s GitHub Actions run; no release or tag is produced. For the existing stable version, download either package from the [latest release](https://github.com/Falti-cro/obs-3d-model-source/releases):

- **OBS-3D-Model-Source-vX.Y.Z.zip** — portable OBS plugin package.
- **3D-Model-Setup-vX.Y.Z.exe** — Windows installer.

This test branch builds version 0.4.9 without modifying the published version. Last Known Good: [v0.3.11](https://github.com/Falti-cro/obs-3d-model-source/commit/223a32bc312a6a58b6fa62b98ac48609ae11dacf), as confirmed by Andy.

## GLB test scope

The statically imported GLB uses the existing renderer and model bounds. Embedded base-color, normal, packed metallic/roughness and emissive maps, unlit materials, opaque/masked alpha, and double-sided materials are supported. Turn off Force Lighting for baked unlit sets. Basic blended alpha uses the existing depth ordering and is approximate. No animation, skeletal deformation, separate occlusion maps, vertex colors, refraction, GPU instancing, compressed Draco/Meshopt/KTX2, or external image buffers. Secondary maps using a different UV set or transform are skipped with a log warning; wrapping is approximate. Export as an uncompressed self-contained GLB with PNG/JPEG. Parser: [cgltf v1.15](https://github.com/jkuhlmann/cgltf/tree/v1.15), MIT license included in header.

Close OBS Studio before installing, run the installer, and restart OBS.

## Build

The project uses CMake and the OBS Studio 28.1.2 plugin API. GitHub Actions builds the Windows x64 plugin and packages it with Inno Setup.

For a local Windows x64 build, use Visual Studio 2022 and the same OBS 28.1.2 source/dependency tree expected by `CMakeLists.txt`. From the repository root in PowerShell:

```powershell
git clone --branch 28.1.2 --recurse-submodules https://github.com/obsproject/obs-studio.git obs-sdk
Set-Location obs-sdk
./CI/build-windows.ps1 -BuildArch x64 -BuildConfiguration Release
cmake --install build64 --config Release
Set-Location ..
cmake -S . -B build-plugin -A x64 -DOBS_SDK_ROOT="$PWD/obs-sdk" -DPLUGIN_BUILD_VERSION="0.4.9"
cmake --build build-plugin --config Release
cmake --install build-plugin --config Release --prefix "$PWD/stage"
```

The manual scene-plane fixture is in `tests/OBS-SCENE-FIXTURE.md`. The prototype requires a real OBS runtime test; standalone math and static contract tests are not visual verification.

## License

GPL-2.0-or-later.
