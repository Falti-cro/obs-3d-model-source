# Manual OBS scene fixture for the 3D scene plane

1. In OBS 28.1.2, create a scene named `Webcam Cutout`. Add a camera, apply a Chroma Key filter, and confirm the background shows through to transparency in the OBS preview. Do not add the `3D Model` source to this scene.
2. Create a separate scene named `3D Studio`. Add the existing 3D Model source with a desk OBJ whose front edge is closer to the camera than the intended webcam plane. Keep the desk and camera scene separate.
3. In the 3D Model source properties, select `Webcam Cutout`, enable **Scene Plane 1** in **Live OBS Scene Planes**, and set the plane width/height and XYZ depth so the desk is in front of it. Adjust plane yaw for the desired modest perspective.
4. Verify the desk geometry hides the lower part of the cutout person, and transparent pixels show the 3D Studio background. Moving the plane in front of the desk should reverse the overlap. Transparent pixels must not leave a colored rectangle.
5. Use **Store Current as View 1/2/3** for three different camera orbit/pan/zoom angles. Bind the three view recall hotkeys in OBS Settings > Hotkeys and verify each transition moves the desk and cutout together.
6. With the plane disabled, compare the output against the same source settings from before enabling it. The model-only image should remain unchanged.

7. Increase **Number of scene planes** to 4. Confirm the three new groups appear without reopening Properties. Configure independent presenter, Boogieboard portrait flipchart, 16:9 screen, and city background scenes. Adjust the new pitch and roll fields independently. All four must move together during each view recall, with correct desk occlusion.
8. Select the same scene on two planes, then disable or remove one. Its other plane must remain live. Reducing the count to one and restoring it to four must retain prior settings. Set the count to zero and verify no planes are drawn. Confirm a scene containing the 3D Model source is rejected. Reopen OBS, verify settings persist, and repeat the migration test with a saved v0.3.7 scene collection.
9. Test partly transparent overlap, normal and debug modes independently, and removal or renaming of a selected source without a crash or stale image.

This is a manual fixture recipe. It is not a captured OBS project or a runtime test result.


### Uniform plane scale
On two planes with different aspect ratios, set Plane Scale (%) to 10, 100, 175 and 800. Each must resize independently about its existing center, preserve its aspect ratio, retain the original Width and Height values, and still have correct desk occlusion on existing camera recalls. Reopen OBS and verify persistence; old settings without a scale must render at 100%. Return to 100% and compare prior placement. A source at 800% can legitimately fill the preview.
