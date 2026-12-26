# kotor3ds — Knights of the Old Republic Hybrid Port for New Nintendo 3DS

`kotor3ds` is a clean-room hybrid engine port of BioWare's **Odyssey Engine** (*Star Wars: Knights of the Old Republic*) targeting the **New Nintendo 3DS** (`ARM11 MPCore @ 804 MHz`, `256 MB FCRAM`, `DMP PICA200 GPU`).

It combines [`reone`](https://github.com/seedhartha/reone)-compatible Odyssey resource parsers (`KEY`/`BIF`, `RIM`, `ERF`, `TPC`, binary `MDL`/`MDX`, `LYT`) in a zero-dependency C++17 core (`odyssey_core`) with:
1. **`kotor3ds_cook`** (Host PC CLI): extracts retail/Steam/GOG KotOR archives, decodes `DXT1`/`DXT5`/uncompressed `.tpc` textures, downscales them to New 3DS VRAM budgets, swizzles them into **8×8 Morton (Z-order) PICA200 tiles (`K3DT`)**, and bakes binary `.mdl`/`.mdx` models & `.lyt` room layouts into cache-aligned PICA200 vertex/index buffers (`K3DM`).
2. **`kotor3ds.3dsx`** (New 3DS Homebrew Runtime): enables the N3DS 804 MHz CPU + L2 cache mode, renders 3D Odyssey models and multi-room module layouts on the **stereoscopic 3D top screen** via a custom `.v.pica` shader and 2-stage diffuse × lightmap `C3D_TexEnv` fragment combiner, and provides an interactive **bottom touchscreen** module/model switcher and telemetry HUD.

> **Legal Notice**: Zero BioWare/LucasArts assets or binary code are included. Supply your own retail, Steam, or GOG installation of *Star Wars: Knights of the Old Republic*.

---

## Quick Build (Host Tools + Unit Tests + `.3dsx`)

If you have either `devkitPro` (`devkitARM` + `libctru` + `citro3d` + `citro2d`) installed locally **or** Docker available:

```bash
chmod +x scripts/build_all.sh
./scripts/build_all.sh
```

This produces:
- `build-host/kotor3ds_cook` — Host PC asset inspector, extractor, and PICA200 cooker
- `romfs/demo/` — Clean-room procedural Republic Cruiser corridor (`K3DM` + `K3DT` + `LYT`) embedded in RomFS so `kotor3ds.3dsx` works immediately in Azahar/Citra or on hardware
- `build-3ds/kotor3ds.3dsx` — New 3DS homebrew executable

---

## Cooking Your Own KotOR Game Assets

Point `kotor3ds_cook` at your KotOR installation folder (the directory containing `chitin.key`, `data/`, `modules/`, and `texturepacks/`):

```bash
# 1. Inspect archives / list models or modules in your KotOR directory
./build-host/kotor3ds_cook inspect "/path/to/swkotor"

# 2. Cook the Endar Spire opening module (end_m01aa) for New 3DS
./build-host/kotor3ds_cook cook-module "/path/to/swkotor" end_m01aa ./sdcard_out/3ds/kotor3ds/cooked/end_m01aa \
    --max-tex 256 --max-lm 128

# 3. Or cook a standalone character/droid/item model (e.g. c_drdastro or n_sithsoldier)
./build-host/kotor3ds_cook cook-model "/path/to/swkotor" c_drdastro ./sdcard_out/3ds/kotor3ds/cooked/models
```

Copy the resulting `3ds/kotor3ds/` folder onto your New 3DS microSD root (`sdmc:/3ds/kotor3ds/`) alongside `kotor3ds.3dsx` (or map `sdmc` in Azahar/Citra).

---

## New 3DS Controls (Milestone 1 Viewer)

| Input | Action |
| :--- | :--- |
| **Circle Pad** | Move camera forward / backward / strafe left & right |
| **C-Stick** (or **Y/A/X/B**) | Look yaw / pitch |
| **L / R** (or **ZL / ZR**) | Move camera down / up (hold **R** for 3× sprint speed) |
| **D-Pad Left / Right** | Cycle loaded modules / models (`romfs:/demo` and `sdmc:/3ds/kotor3ds/cooked/*`) |
| **D-Pad Up** | Toggle lightmap modulation (`Diffuse × Lightmap` vs `Diffuse only`) |
| **D-Pad Down** | Reset camera to room/model spawn viewpoint |
| **3D Slider** | Hardware stereoscopic 3D depth on top screen (`800×240` wide/3D) |
| **Bottom Touchscreen** | Tap model/room list entries, toggle wireframe/culling/lightmaps, inspect VRAM & draw call stats |
| **START** | Exit cleanly to Homebrew Launcher |
