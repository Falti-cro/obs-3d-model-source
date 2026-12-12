# 3D Model

A native Windows x64 OBS Studio source for rendering Wavefront OBJ models.

## Features

- Loads OBJ geometry and referenced MTL materials.
- Supports diffuse, normal, metallic and roughness texture maps.
- Loads an optional environment map.
- Provides independent X/Y/Z controls for model position, rotation and scale.
- Supports mouse-driven model rotation and camera interaction directly in the OBS Properties preview, with a 3D gizmo and synchronized controls.
- Provides camera zoom, height, tilt, field of view and pan controls.
- Supports autorotation on each axis, with adjustable RPM.
- Uses a white directional light with adjustable direction and intensity.
- Includes perspective guide lines for the X, Y and Z axes.
- Supports Continuous Rendering (live 3D) and Static Snapshot (low GPU usage). In Static Snapshot mode, the preview updates while the Properties window is open; when it closes, OBS keeps the last rendered image and 3D rendering pauses until the window is opened again or a setting changes.
- Saves the current model snapshot as a PNG file.
- Renders with transparency into OBS.

## Requirements

- OBS Studio 28.1.2 (Windows x64)
- Windows 10/11 x64

## Installation

Download either package from the latest [GitHub Actions build](https://github.com/Falti-cro/obs-3d-model-source/actions):

- **OBS-3D-Model-Source-vX.Y.Z.zip** — portable OBS plugin package.
- **3D-Model-Setup-vX.Y.Z.exe** — Windows installer.

Release versions come from Git tags named `vX.Y.Z`. Non-release builds receive an automatically generated `0.0.0-dev.N` version.

Close OBS Studio before installing, run the installer, and restart OBS.

## Build

The project uses CMake and the OBS Studio 28.1.2 plugin API. GitHub Actions builds the Windows x64 plugin and packages it with Inno Setup.

## License

GPL-2.0-or-later.
