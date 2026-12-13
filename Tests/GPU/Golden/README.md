<!-- SPDX-License-Identifier: MPL-2.0 -->
# Reference pictures for rendering tests

`GoldenImageGpuTests` renders fixed scenes and compares them with the PNGs
here, at half resolution and with a small tolerance, so any visible change in
shading, lighting, sky or depth is caught.

The references come from the Deep checks workflow's "Rendering" job, which
renders with Mesa's software Vulkan driver (lavapipe) under Xvfb, so they do
not depend on anyone's graphics card.

**Adding or updating a picture.** When a reference is missing, the test is
skipped and writes the picture it rendered; when a picture changed, the test
fails and writes the new picture plus a `.diff.png` (white = changed pixels).
Both end up in the run's `golden-images` artifact. Look at the picture; if it
is right, copy it here under the same name and commit it.

Never open and re-save these files in an image editor: the test reads only
the uncompressed PNGs it writes itself.
