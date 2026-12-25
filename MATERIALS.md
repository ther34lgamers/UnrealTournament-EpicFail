# Materials

"Materials" here means relief (normal maps) and reflections, drawn by the renderers on level textures and, where the port supports it, on the skins of characters, weapons and pickups. Every normal map is computed from the original's textures, so it can't ship with a release: you make them on your own computer, for your own use. **Don't commit them and don't share them**; they're derived from other people's art.

## How it works

`tools/gen_materials.py` reads the textures and sorts each one into a kind of material (fabric, metal, stone, plastic, painted, graphic and so on) from its colours and structure; the lists of textures and their kinds are in `src/materials/`. It then writes a normal map per texture, compressed as DXT5 (which both the 227 and 469 renderers read), plus the reflection values, and packs them into script packages the engine loads. `tools/material_maps.py` holds the recipes per kind, `tools/bcn.py` does the compression.

It needs python3 with NumPy, SciPy and Pillow:

```
sudo apt install python3-numpy python3-scipy python3-pil
```

## What you get

The generator builds a folder named `HDTextures`, which the game loads ahead of the original's textures: copies of the texture packages in which every texture names its normal map, plus the maps themselves (`NabNrm_<package>.u`). It works from one of two sources:

* **The original's textures** (no `--hd`): every level texture the maps use. That gives `HDTextures-stock`, about 0.85 GB with 1,470 normal maps.
* **An HD texture set**, such as the free community "UT99 HD Remastered" set (not in this repository): the normal maps come from the set's larger pictures, and the set is packed with them in three sizes, `HDTextures-4096`, `-2048` and `-1024` (the two smaller ones drop the largest mip levels). Give the HD skins' packages too and they go into `Skins/`.

## Making them

From a clone of this repository, after `scripts/build-release.sh` or `scripts/fetch-deps.sh` has fetched the 469e patch:

```
scripts/make-materials.sh --game-dir "<your UT folder>"
scripts/make-materials.sh --game-dir "<your UT folder>" --hd "<the HD set's Textures folder>" --skins "<the HD skins' Textures folder>"
```

`--game-dir` is the folder with `System`, `Maps`, `Textures` and `Sounds` (default `UT_DIR`, else `~/Games/UnrealTournament`); it's only read. The script first builds a 469e runtime in `build/ut/run469e` from your packages and maps, then writes the result to `build/ut/hd` (`OUT` names another folder). A read-back check lands in `check-materials.log`: every package read to its last byte, every `BumpMap` paired with its map. The original's textures take a few minutes, the HD set about 12 minutes on 16 cores. `--no-generate` reuses the last normal maps, `--jobs N` limits the processes.

## Installing them

* **Windows and Linux:** `scripts/hd-install.sh "<UT folder>" <ini file> stock|4096|2048|1024|none [--link] [--no-skins]` copies (or with `--link`, links) a pack to `<UT folder>/HDTextures` and lists it first in the ini's `Paths`; `none` takes it out again, `--print` only prints the ini lines. Copying a pack into the game folder as `HDTextures` by hand works too: the launchers pick it up.
* **macOS:** put the pack in your game folder as `HDTextures`. The app links it in and lists it first in `Paths` at the next start.
* **Android:** put it in the app's data folder as `HDTextures` (`/sdcard/UnrealTournament/HDTextures`). The app links its textures, skins and normal maps in at the start.

The packs hold the original's pictures, and the HD set's: yours to use, not to publish.
