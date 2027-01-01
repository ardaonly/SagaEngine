# Graphics and quality

Saga draws every game with the same renderer in the editor, in Play and in an
exported game, so the scene you light in the editor is the scene your players
see. How much a frame costs is a quality setting that the player can change;
it is not part of the scene.

## The default look

Every scene starts from the same outdoor environment: a gradient sky, light
height fog from 15 m out, soft ambient light from the sky and the ground, ACES
tone mapping, automatic exposure and a little bloom. When a 3D scene has no
sun of its own, the editor lights it with a preview sun so a new scene is
never black (**View > Preview Sun**). The game never adds that sun.

2D scenes are drawn without tone mapping or fog, so sprites keep the exact
colors of their pictures.

To change the sky, fog, light and colors of a 3D scene, while the game runs or
for one place in it, add the [Graphics package](../scripting/graphics.md).

## What the renderer does

- Physically based materials: base color, metallic, roughness, normal maps
  and a clear coat for car paint or varnished wood.
- A sun with cascaded shadows that follow the camera, plus up to 128 point
  and spot lights in view, which can cast shadows too.
- Indirect light from an irradiance volume, sky reflections and a
  reflection probe.
- Screen effects: anti-aliasing (SMAA or temporal), ambient occlusion
  (XeGTAO), bloom, depth of field, motion blur, screen-space reflections,
  contact shadows, volumetric fog, color grading and lens effects.
- Particles and decals.

Rendering goes through Diligent Engine, which talks to the graphics card
through Vulkan, or Direct3D 12 on Windows.

## Quality levels

| Level | Shadows | Anti-aliasing | Screen effects | Meant for |
| --- | --- | --- | --- | --- |
| **Low** | Off | Off | Off, scene drawn at 75 % | Software drivers and very old graphics |
| **Medium** | 2 cascades, 1024 | SMAA | Most effects at half size | Integrated graphics |
| **High** | 3 cascades, 2048 | Temporal | All effects | The default |
| **Ultra** | 4 cascades, 2048, softer edges | Temporal | All effects at full size | Fast discrete graphics |

The first time a game runs on a computer, it picks the level recommended for
the graphics card (Ultra on a discrete card, Medium on an integrated one, Low
on a software driver) and saves it. Later runs use what was saved.

## Settings for players

The saved settings are per game, in the player's own folder:

| System | Folder |
| --- | --- |
| Windows | `%LOCALAPPDATA%\SagaEngine\Graphics` |
| Linux | `$XDG_CONFIG_HOME/SagaEngine/Graphics`, or `~/.config/SagaEngine/Graphics` |

They hold the level, the render scale (50 to 100 percent of the window),
vertical sync and full screen. A player can change them from the command line
once, for example from a shortcut, and the game remembers them:

```sh
"My game.exe" --quality medium --render-scale 85 --vsync off --fullscreen on
```

A settings menu in the game changes the same settings with the
[Graphics package](../scripting/graphics.md#a-settings-menu).

`--quality auto` picks the recommended level again. The game's log names the
settings in use and why, such as
`[graphics] Medium (recommended for this graphics card), render scale 100%, vsync on, windowed`.
Remapped controls are saved next to them, in `Input`.

## Comparing performance

SagaSandbox's `render_benchmark` scenario times one fixed scene, with
thousands of objects and 64 local lights, at each quality level, so a change
to the renderer can be compared on the same machine. Keys <kbd>1</kbd> to
<kbd>4</kbd> switch the level in SagaSandbox. See
[Command-line tools](../ship/command-line.md#sagasandbox).
