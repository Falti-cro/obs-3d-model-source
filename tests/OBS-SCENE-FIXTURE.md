# Manual OBS scene fixture for the 3D scene plane

1. In OBS 28.1.2, create a scene named `Webcam Cutout`. Add a camera, apply a Chroma Key filter, and confirm the background shows through to transparency in the OBS preview. Do not add the `3D Model` source to this scene.
2. Create a separate scene named `3D Studio`. Add the existing 3D Model source with a desk OBJ whose front edge is closer to the camera than the intended webcam plane. Keep the desk and camera scene separate.
3. In the 3D Model source properties, select `Webcam Cutout`, enable **Live Scene Plane**, and set the plane width/height and XYZ depth so the desk is in front of it. Adjust plane yaw for the desired modest perspective.
4. Verify the desk geometry hides the lower part of the cutout person, and transparent pixels show the 3D Studio background. Moving the plane in front of the desk should reverse the overlap. Transparent pixels must not leave a colored rectangle.
5. Use **Store Current as View 1/2/3** for three different camera orbit/pan/zoom angles. Bind the three view recall hotkeys in OBS Settings > Hotkeys and verify each transition moves the desk and cutout together.
6. With the plane disabled, compare the output against the same source settings from before enabling it. The model-only image should remain unchanged.

This is a manual fixture recipe. It is not a captured OBS project or a runtime test result.
