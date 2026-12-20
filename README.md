<div align="center">

# UBE Slider

![Skyrim](https://img.shields.io/badge/Skyrim-SE%20%2F%20AE%20up%20to%201.7.104-0b2942?style=flat-square)
![SKSE64](https://img.shields.io/badge/requires-SKSE64-1f4e79?style=flat-square)
![CommonLibSSE-NG](https://img.shields.io/badge/built%20with-CommonLibSSE--NG-2d82c8?style=flat-square)
![Version](https://img.shields.io/badge/version-0.2.0%20early%20release-e3b341?style=flat-square)
![Licence](https://img.shields.io/badge/licence-GPL--3.0-3fb950?style=flat-square)

**UBE 2.0 body and head for the vanilla races, without a custom race** — a native
**SKSE C++ plugin** built on [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG)
that lets the UBE 2.0 body work with vanilla races, custom races built on them, and 3BA armour that was never made for it.

[Features](#features) ·
[Requirements](#requirements) ·
[Installation](#installation) ·
[Configuration](#usage--configuration) ·
[Building](#building) ·
[Credits](#credits)

</div>

> [!WARNING]
> **Early release.** UBE Slider is new and may still contain bugs. Keep a save from before you install it,
> and please report problems with your `UBESlider.log` (see [Installation](#installation)).

---

## Features

### One RaceMenu slider switches the player between Vanilla/3BA and UBE

In RaceMenu, set the **"UBE Body"** slider in the Body category to `1` (UBE) or `0` (vanilla). Your character stays in her real race — quests, racial powers, vampire progression and dialogue checks see a normal Nord, Breton or Elf — while the skin, head, tints and body switch to UBE 2.0.

The setting is saved with the game. UBE's standalone races are hidden from the RaceMenu race list so you cannot pick one by mistake (UBE's *"UBE_Preset"* category is UBE's own preset loader, not this toggle).

<sub>**Updating from 0.1.0:** version 0.2.0 renamed every file from `UBEComp` to `UBESlider` (`UBESlider.dll`, `.esp`, `.ini`, `.log`, scripts). Remove 0.1.0 completely and start a new game; saves made with 0.1.0 lose the UBE setting. The figure morph key and the `UBEComp_FigureChanged` mod event keep their old names so companion mods keep working.</sub>

### Automatic background 3BA → UBE armour conversion

Armour follows the toggle automatically: if an outfit already has a hand-made UBE conversion installed, it is picked first; otherwise, unconverted **3BA armour is converted to UBE in the background on first equip** and cached in `meshes\!UBEGen`.

- **Pre-allocated session slots** (`meshes\!UBEGen\_slots\sNNN_*`) allow newly converted outfits to appear in the same game session even when the engine's VFS only indexes files present at startup; on subsequent launches the stamped `!UBEGen` files take over.
- **Weight transfer & rigid-armour breast dampening** — converted clothing inherits UBE body bone weights across the torso and pelvis while keeping its own skirt/cloth bones, and rigid cuirasses suppress breast physics so the chest does not clip through plate armour.

### Automatic 3BA / CBBE → UBE figure transfer

When UBE mode is on, the player's **3BA or CBBE body shape** (from OBody, RaceMenu, BodySlide presets or scripts) is automatically converted to UBE morphs in the background within about a second — no manual slider adjustment needed.

With `[Figure] bNpcs=1` (on by default), female NPCs of a fixed UBE race (`00UBE_NordRace`, etc.) whose preset is 3BA/CBBE also get their figure converted to UBE morphs and dressed in UBE armour addons. After every figure update, the plugin sends the `UBEComp_FigureChanged` SKSE mod event so companion plugins such as `BodyFitPhysics` can re-evaluate colliders.

<details>
<summary><b>Figure transfer prerequisites and limits</b></summary>

<br>

The transfer assumes RaceMenu's default additive body morph mode (`iBodyMorphMode=0` in `skee64.ini`).

**Prerequisites:**
- **[CBBE 3BA](https://www.nexusmods.com/skyrimspecialedition/mods/30174)** installed, with BodySlide project `CBBE 3BBB Body Amazing`.
- **UBE 2.0 body** built in BodySlide with **Zeroed Sliders** and **Build Morphs** (`UBESlider` logs a warning if the body was built from a baked preset).
- **BodySlide conversion references** for *"3BA to UBE 2.0"* installed (the same references used for armour auto-conversion).

**Limit:** A body shape baked directly into the 3BA `.nif` (built with a BodySlide preset instead of Zeroed Sliders) exists only as vertex positions, not as runtime SKEE morphs, and cannot be transferred.

</details>

### Eyes, brows and head parts from vanilla/3BA mods

Mods authored for the vanilla head normally clip into or vanish on the UBE head. `UBE Slider` handles them automatically in UBE mode:

| Head Part Type | How UBE Slider handles it |
|---|---|
| **Eyes (`[Eyes]`)** | Eye mods whose UV layout overlaps the vanilla eyes (`fUVIoU >= 0.6`) are listed in RaceMenu. While the player wears one, its record carries the **UBE eye mesh & TRIs** and keeps the mod's textures. Base-game eyes the player wears (e.g. from a CharGen preset) get the same treatment, except the vanilla races' default eyes |
| **Brows (`[Brows]`)** | Brow mods whose texture layout fits the UBE default brows (`fUVIoU >= 0.6`, e.g. vanilla/HPH layouts): while the player wears one, its record carries the **UBE brow mesh & TRIs** so it moves with the UBE face during expressions |
| **Hair, scars & other parts (`[HeadFit]`)** | Hair, hairlines, non-swapped brows, scars and extra parts (such as lashes) are fitted onto the UBE head within ~0.5 s; parts close to the skull follow it fully while fading out from `fFadeStart` (`2`) to `fFadeEnd` (`6`) so long hair keeps its natural fall |

**Save- and preset-safe.** The player keeps wearing the mod's own eye and brow records, so saves and RaceMenu CharGen presets store their real form IDs; nothing is swapped on save. A record gets its own mesh back as soon as the player stops wearing it or leaves UBE mode. Side effect: NPCs that share the worn record show the UBE mesh meanwhile (NPCs without a FaceGen file), or may get stiff brows or eyes in expressions (NPCs with one).

### Custom races

Any playable custom race whose `MorphRace` is a vanilla race (most human and elf race mods use Nord) gets that race's UBE race automatically, and its vampire variant (`<race>Vampire`) gets the corresponding UBE vampire race. Non-playable races or custom overrides can be mapped in `UBESlider.ini` under `[Races]`.

---

## Requirements

| | |
|---|---|
| **Game** | Skyrim SE / AE (target **1.6.1170**, also **1.7.104** via Address Library) |
| **Required** | [SKSE64](https://skse.silverlock.org/) and [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444) |
| **Required** | **[UBE 2.0](https://www.nexusmods.com/skyrimspecialedition/mods/92989)** (`UBE_AllRace.esp`) and its **BodySlide conversion references** (*3BA to UBE 2.0*, Miscellaneous files on the UBE page) |
| **Required** | **[CBBE 3BA](https://www.nexusmods.com/skyrimspecialedition/mods/30174)** and **[BodySlide and Outfit Studio](https://www.nexusmods.com/skyrimspecialedition/mods/201)** |
| **Required** | [RaceMenu](https://www.nexusmods.com/skyrimspecialedition/mods/19080) — UBE's installer ships its own `skee64.dll` only for SE 1.5.97; on AE keep RaceMenu's |

> **BodySlide setup:** Build the UBE body in BodySlide with **Zeroed Sliders** and **Build Morphs** ticked.

---

## Installation

1. Install the archive with your mod manager (MO2, Vortex) and enable `UBESlider.esp`.
2. Build the UBE body in BodySlide as described above.
3. In game, open RaceMenu and set the **"UBE Body"** slider (Body category) to `1`.

**Uninstall:** set the slider to `0`, save, then remove the mod. Generated meshes in `meshes\!UBEGen` can be deleted afterwards.

**Bug reports:** please attach `Documents\My Games\Skyrim Special Edition\SKSE\UBESlider.log` (GOG: `Skyrim Special Edition GOG`). Armour that could not be converted is listed in `UBESlider_Unconverted.txt` next to it.

---

## Usage & Configuration

Settings live in `Data\SKSE\Plugins\UBESlider.ini` (delete any line to restore its default):

| Section | Key | Default | Description |
|---|---|---|---|
| `[General]` | `bSlot53Rule` | `0` | `1`: body armour (slot 32) also hides slot 53 (needed only if the UBE torso clips) |
| `[AutoConvert]` | `bEnabled` | `1` | Convert 3BA armour to UBE in the background on first equip (`meshes\!UBEGen`) |
| `[AutoConvert]` | `bConvertUnknown` | `1` | Also convert parts without explicit 3BA proof (assumed 3BA, noted in the log) |
| `[Figure]` | `bEnabled` | `1` | Convert the player's 3BA/CBBE body shape (OBody, RaceMenu) to UBE morphs |
| `[Figure]` | `bNpcs` | `1` | Also convert 3BA/CBBE figures for female NPCs of a fixed UBE race (`00UBE_*`) |
| `[Figure]` | `fRegularization` / `fMin` / `fMax` | `0.01` / `-2.0` / `2.0` | Smoothing weight and slider value bounds for the least-squares figure fit |
| `[Eyes]` | `bEnabled` / `fUVIoU` | `1` / `0.6` | Enable vanilla-UV eye mods in UBE mode and set minimum UV overlap (`0`..`1`) |
| `[Brows]` | `bEnabled` / `fUVIoU` | `1` / `0.6` | Swap compatible brow mods onto the UBE brow mesh & TRIs in UBE mode |
| `[HeadFit]` | `bEnabled` / `fFadeStart` / `fFadeEnd` | `1` / `2` / `6` | Fit foreign hair and head parts to the UBE head with distance fade-out |
| `[HeadFit]` | `iHairSmooth` | `30` | Hair is fitted over an evened head without the ear shapes and pushed out of the skin as one smooth surface, so it lies smooth around the ears (the ear may show through). `0` = fit to the real head shape point by point |
| `[Debug]` | `bDiag` | `0` | `1`: extra `DIAG` lines in `UBESlider.log` (grows fast) |
| `[Races]` | `<RaceEditorID>` | *(auto)* | Map a custom race to a UBE race (`MyCustomRace = 00UBE_DarkElfRace`) or exclude it (`= none`) |

**Converting before the game (prebuild):** `ubeconv-cli prebuild` converts, outside the game, every armour the game or an earlier prebuild converted (`UBEComp.manifest`, `UBEComp.prebuild.manifest`) plus any you list, into a mod folder of its own. In game those armours are then up to date and skipped, so they need no slot and no rebuild. Add it as an MO2 executable (Program: `tools\ubeconv-cli.exe` in the UBE Slider mod folder) with these arguments and run it from MO2 after BodySlide:

```
prebuild --mo2 "<instance>" --profile "<profile>" --data "<Game Root>\Data" --out "<instance>\mods\UBE Slider - Prebuilt Armour"
```

- `--list <file>`: also convert these meshes (one game path per line, e.g. `armor\foo\cuirass_1.nif`; `#` starts a comment).
- `--only <text>`: also convert every 3BA BodySlide project whose output path contains the text.
- `--force`: convert again even when up to date.
- The `--out` folder must be an enabled mod in the profile, else the game does not see the results (the command warns).
- Writes only below `--out`: the stamped meshes, `meshes\!UBEGen\UBEComp.prebuild.manifest` and `prebuild.csv` (one row per armour). Exit code `0` (also when single armours fail, see the CSV), `2` when Skyrim is running (nothing written) or an option is missing.

**Converted-mesh cache:** Generated meshes live in `meshes\!UBEGen` (MO2 Overwrite or the game's `Data` folder). Delete that folder at any time to force a fresh conversion; a hand-made UBE conversion always wins over a generated one.

<details>
<summary><b>Known limits</b></summary>

<br>

- The RaceMenu UBE toggle and HeadFit are player-only; female NPCs of a fixed UBE race (`00UBE_*`) receive UBE armour selection and figure transfer (`[Figure] bNpcs=1`), while vanilla-race NPCs remain untouched.
- CBBE family only (no UNP conversion).
- HeadFit fits FaceGen (dynamic) head parts only. Physics hair (SMP/skinned hair meshes) is not fitted and keeps its vanilla-head shape.
- No CBBE skin textures on the UBE body; custom races in UBE mode wear UBE skin and face textures with their own skin-tone tints.
- RaceMenu sculpt data is kept when toggling. The toggle resets head parts, vanilla face morphs and warpaints; gameplay race changes (vampire, cure, beast forms) keep them and swap only head parts the new race cannot use.
- On SE 1.5.97 face tints and the RaceMenu head part and tint lists stay vanilla (the face data hook is AE only).
- Source meshes for auto-conversion must be loose files (not packed inside BSAs).
- Dynamic Armor Variants works on SE/AE 1.6.x/1.7.x where its patch is recognised; with Devious Devices NG the toggle is disabled and UBE is switched off on load.

</details>

---

## Building

Toolchain: **Visual Studio 2022 Build Tools** (MSVC + CMake + Ninja) and **vcpkg** (`VCPKG_ROOT`, default `%USERPROFILE%\vcpkg`, triplet `x64-windows-static-md`).

```bat
git clone https://github.com/dstNr/UBE-Slider.git
cd UBE-Slider
git submodule update --init --recursive
build.bat
```

The recursive update is required (`CommonLibSSE-NG` has a nested `openvr` submodule). `build.bat` configures, builds and runs the unit test suite (`BUILD_OK`).

Logs are written to `Documents\My Games\Skyrim Special Edition\SKSE\UBESlider.log` (see [Installation](#installation)), even under MO2 setups that redirect `Skyrim.INI`.

<details>
<summary><b>Papyrus compilation, packaging and the offline CLI (<code>ubeconv-cli.exe</code>)</b></summary>

<br>

The Papyrus scripts require `RaceMenuBase.psc`, extracted from `RaceMenu.bsa` with `tools/extract_bsa.py`. Set these in an untracked `build.local.bat` (or the environment):

- `PAPYRUS_COMPILER` — path to `PapyrusCompiler.exe`
- `PAPYRUS_IMPORTS` — semicolon-separated import folders: this repo's `papyrus`, extracted RaceMenu sources, SKSE script sources and base game script sources
- `UBECOMP_DEPLOY` — optional MO2 mod folder to copy the build into

Without `PAPYRUS_COMPILER` only the ESP is built. `package.ps1` builds `dist\UBE-Slider-<version>.7z` after `tools/privacy-check-dist.sh` prints `CLEAN`.

Offline diagnostic and conversion CLI (`build\ubeconv-cli.exe`; the release archive ships it as `tools\ubeconv-cli.exe`). `softbody-probe` lists installed GT Softbody BodySlide sets and can dump the bone lists of a reference body NIF:

```bat
ubeconv-cli inspect <nif|tri>
ubeconv-cli softbody-probe --root <BodySlide dir> [--root ...] [--nif <reference body.nif>]
ubeconv-cli expressions <vanilla head.nif> <vanilla.tri> <ube head.nif> <ube.tri> <out dir> <brows.nif> <brows.tri> [<part.nif> <part.tri> ...]
ubeconv-cli bones <nif> [max height]
ubeconv-cli morphclip <nif> <tri> [value | <preset.xml> [weight]]
ubeconv-cli morphs --mo2 <instance> --profile <name> --data <game Data> --preset <3BA preset.xml> [--weight W] [--refit] --out <UBE preset.xml>
ubeconv-cli clip --root <BodySlide dir> [--root ...] <3BA nif> [<converted nif>]
```

</details>

---

## Repository layout

| Path | Contents |
|---|---|
| `core/` | Game-free conversion & fitting library (`ubeconv`): BodySlide OSD/OSP/NIF reader, 3BA → UBE mesh converter, weight transfer, UV matcher, least-squares figure solver, head-part fitter |
| `plugin/` | SKSE plugin (`UBESlider.dll`): RaceMenu slider & body swap, background armour auto-converter, eye/brow runtime head-part swap, head-part fitter, figure transfer, custom-race mapper |
| `cli/` | Offline CLI (`ubeconv-cli.exe`) for dry runs, preset conversion, expression TRI transfer and mesh inspection |
| `papyrus/` | RaceMenu callback script sources |
| `data/` | Shipped `SKSE\Plugins\UBESlider.ini` and `facegenmorphs\UBESlider.esp\races.ini` |
| `docs/` | Development notes, partly in German: engine research, working status, in-game test checklist, design specs and the Nexus page text |

---

## Credits

- **johnybungalow1** and **lowresOutis** for [UBE 2.0](https://www.nexusmods.com/skyrimspecialedition/mods/92989)
- **Acro** for [CBBE 3BA](https://www.nexusmods.com/skyrimspecialedition/mods/30174)
- **ousnius** for [BodySlide and Outfit Studio](https://www.nexusmods.com/skyrimspecialedition/mods/201) and nifly
- **Expired** for [RaceMenu](https://www.nexusmods.com/skyrimspecialedition/mods/19080), **meh321** for [Address Library](https://www.nexusmods.com/skyrimspecialedition/mods/32444), the SKSE team and the CommonLibSSE-NG team

---

## Licence

GPL-3.0 — see [LICENSE](LICENSE).

- **[nifly](https://github.com/ousnius/nifly)** — GPL-3.0
- **[CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG)** (tag `v7.5.4`) — GPL-3.0-or-later with Modding Exception and GPL-3.0 Linking Exception (parts derived from `licenses/LICENSE-MIT.txt`)
- **nanoflann** (BSD), **tinyxml2** (zlib), **SimpleIni** (MIT)
