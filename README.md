# 3D Model for OBS Studio

A native Windows x64 OBS source for bringing interactive 3D models and live OBS scenes together in a single virtual set. Load a model, place your camera, and use OBS to switch between camera shots without running a separate 3D application.

## Features

- **OBJ/MTL and GLB:** import Wavefront OBJ geometry with MTL materials or self-contained binary glTF 2.0 (.glb) static models with embedded PNG/JPEG textures and node transforms. Use GLB for convenient single-file scene delivery and baked materials.
- **Live OBS Scene Planes:** insert up to 32 independently configurable live OBS scenes into the 3D model (see below).
- **Orbit and Walk camera modes:** inspect a model from outside or move freely inside a virtual studio with a true first-person camera. Switch modes directly in the Properties preview.
- **Camera Flights:** store and recall three camera/model shots with assignable OBS hotkeys. Same-mode flights use smooth interpolation; changing projection modes is a cut. Camera positions, zoom, FOV and other saved settings are synchronized with the Properties controls.
- Model position, local rotation and scale on X/Y/Z; adjustable camera height, tilt, pan, zoom and field of view; per-axis autorotation.
- Diffuse, normal, metallic and roughness texture maps, optional environment map, adjustable directional lighting and a collapsible Light instrument.
- Perspective-correct texture mapping, depth occlusion, transparent OBS output, perspective guides (Orbit only), and PNG snapshots.
- **Continuous Rendering** for moving models and live scene planes; **Static Snapshot** for lower GPU use when the view is stationary. Active live planes keep rendering so their content stays live.
- Collapsible Properties sections for easier navigation.

## Live OBS Scene Planes

A Scene Plane is a flat, live surface inside the 3D world that displays the output of another OBS scene. Unlike a conventional 2D overlay, it participates in the 3D camera perspective and depth ordering. Place a keyed webcam behind a virtual desk, add a flipchart, insert a widescreen display, or change the view outside a studio window without modifying the model file.

### Quick start

1. Create a separate OBS scene containing the content you want to display. For a presenter, add a webcam and apply a Chroma Key filter to make the background transparent. For a screen, add a browser, image, presentation or video source.
2. In your main OBS scene, add a **3D Model** source and load a supported OBJ or GLB file.
3. Open its Properties and expand **Live OBS Scene Planes**. Set **Number of scene planes** to the desired count (0–32).
4. Expand **Scene Plane 1**, enable it and choose the separate OBS scene. Set its X/Y/Z position, width, height, yaw, pitch and roll to place it in your virtual set.
5. The default width and height are 0.8 and 0.45 (16:9). Use **Plane Scale (%)** (10–800%, default 100%) to resize without changing the aspect ratio. Adjust width and height independently when a different aspect ratio is needed. The default yaw is 180°; rotate as needed.
6. Repeat for additional planes. Set **Camera Flights** Shot 1–3, then assign recall hotkeys in OBS Settings > Hotkeys to move the camera around the set.

For example, four separate planes can display a transparent presenter behind a desk, a vertical whiteboard, a 16:9 presentation screen, and a city background. All follow the same 3D camera. Objects in front of a plane can hide it, while transparent pixels reveal the scene behind it.

A source can use the same OBS scene on several planes; the selected scene is captured once per frame. Disabled planes do not need a capture. Avoid placing the 3D Model source inside a scene that is fed back into itself.

Existing single-plane settings are retained as Plane 1. Scene Planes are additional flat surfaces, not projected material decals.

## GLB support

Version 0.4.10 supports uncompressed, self-contained GLB 2.0 files with static meshes, node transforms, embedded base-color/normal/packed metallic-roughness/emissive textures, unlit materials, opaque and masked alpha, and double-sided materials. Basic blended transparency is approximate.

For models with lighting baked into unlit texture materials, disable **Force Lighting** to preserve their baked appearance.

### Unreal baked lighting (v0.4.11 test build)

The renderer reads Unreal's `EPIC_lightmap_textures` extension directly: per-node atlas assignments, independent lightmap UV coordinates, coordinate scale/bias and the stacked HQ coefficient texture. **Lighting & Environment → Use Unreal Baked Lightmaps** is enabled by default; **Baked Light Intensity** adjusts the baked illumination. The baked diffuse pass replaces the artificial main/ambient illumination for surfaces with valid lightmaps (no double lighting); reflection controls remain available. Disable the checkbox for the original lighting model. Surfaces without a valid map continue to use normal lighting.

In Unreal Engine 4.26, enable static lighting, ensure lightmap UVs and static/stationary lights, run **Build Lighting Only**, and export a self-contained GLB with **Export Lightmaps** enabled and **PNG** textures (alpha is part of the encoded light data). The exporter extension warning is expected. Check the OBS log for the number of loaded lightmap batches and unique atlases. Reference: [Epic GLTFWebViewer](https://github.com/EpicGames/GLTFWebViewer) (MIT; notice in the effect). This is an approximate HQ diffuse decode, not Unreal's full directional basis, dynamic lighting, reflection captures, Lumen, exposure, or post-processing. Scene visual parity is not guaranteed.

Export self-contained, uncompressed GLB with PNG/JPEG images. Animation, skeletal deformation, separate occlusion maps, vertex colors, refraction, GPU instancing, Draco/Meshopt/KTX2 compression and external image buffers are not supported. Secondary texture maps using a different UV set or transform are skipped with a log warning; wrapping is approximate. Parser: [cgltf v1.15](https://github.com/jkuhlmann/cgltf/tree/v1.15), MIT license included in header.

## Camera controls

In **Orbit**, use the original mouse controls and sliders. In **Walk**, click the preview, hold WASD for movement (default 0.025 model units/s, adjustable with Walk Speed), Q/E to lower/raise the camera, or Shift to accelerate up to 8x. Left-drag looks around, right/middle-drag strafes or raises/lowers, and the wheel dollies. Hold Alt and move the mouse (or Alt + left-drag) to temporarily orbit the centered subject without switching the Walk projection or jumping to a stored Orbit pose. Release Alt to continue Walk from the new viewpoint. WASD and mouse input can be used simultaneously except during Alt orbit. Walk has no collision detection.

Walk Zoom moves the camera at a fixed lens angle, while Field of View changes perspective and camera distance together around an automatically estimated reference point. Separate Orbit and Walk FOV values are retained. The preview's navigation switch and editing overlays are not part of the rendered output.

## Requirements

- Windows 10/11 x64
- OBS Studio 28.1.2 Windows x64 plugin API (build target). Compatibility with every later OBS version is not guaranteed.

## Installation

Download the packages from [GitHub Releases](https://github.com/Falti-cro/obs-3d-model-source/releases).

- **OBS-3D-Model-Source-v0.4.10.zip** — portable plugin package; extract the supplied `obs-plugins` and `data` directories into your OBS installation.
- **3D-Model-Setup-v0.4.10.zip** — extract and run the Windows installer.
- **SHA256SUMS.txt** — checksums for the two packages.

Close OBS before installation and restart it afterward. Add **3D Model** from the Sources menu.

## Build and verification

The project uses CMake and the OBS Studio 28.1.2 plugin API. GitHub Actions builds Windows x64 with Visual Studio and packages the installer with Inno Setup.

For a local Windows x64 build, use Visual Studio 2022 and the same OBS 28.1.2 source/dependency tree expected by `CMakeLists.txt`:

```powershell
git clone --branch 28.1.2 --recurse-submodules https://github.com/obsproject/obs-studio.git obs-sdk
Set-Location obs-sdk
./CI/build-windows.ps1 -BuildArch x64 -BuildConfiguration Release
cmake --install build64 --config Release
Set-Location ..
cmake -S . -B build-plugin -A x64 -DOBS_SDK_ROOT="$PWD/obs-sdk" -DPLUGIN_BUILD_VERSION="0.4.10"
cmake --build build-plugin --config Release
cmake --install build-plugin --config Release --prefix "$PWD/stage"
```

v0.4.10 passed the Windows build and automated tests in [the original build run](https://github.com/Falti-cro/obs-3d-model-source/actions/runs/52419389971). The manual OBS scene-plane fixture is in [tests/OBS-SCENE-FIXTURE.md](tests/OBS-SCENE-FIXTURE.md). Automated tests do not replace hands-on OBS testing. [v0.3.11 last known good prototype](https://github.com/Falti-cro/obs-3d-model-source/commit/223a32bc312a6a58b6fa62b98ac48609ae11dacf) remains accessible.

## License

GPL-2.0-or-later.
