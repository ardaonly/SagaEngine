# Saga Assets

Ready-made characters, props, models and backdrops that the Saga editor
offers in the Kit. Picking one copies only the chosen files, and a note of
where they came from, into the game project.

- `catalog.json` lists every item (schema `saga-assets`, version 1). Each
  item has 2D costumes (PNG), 3D models (GLB with a preview image) or both.
  The first costume and the first model are the defaults. A clip's `steps`
  give a costume index and a frame time in milliseconds.
- `Saga/` holds Saga-original art, licensed under CC-BY-4.0. Credit:
  "Saga Assets by Arda Koyuncu, licensed under CC BY 4.0".
- `Kenney/` and `KayKit/` hold selected files from Kenney's New Platformer
  Pack 1.1 and Kay Lousberg's KayKit Prototype Bits 1.0, under CC0-1.0.
  Their license text is in `LICENSE.txt` and their source in `SOURCE.md`.

Every file's SHA-256 is recorded in `catalog.json`.
