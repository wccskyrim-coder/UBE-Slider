# GT Softbody integration notes

> **Status: groundwork only.** This branch adds a default beast-race exclusion classifier and its unit tests. It does not yet switch the naked body or convert meshes. The GT Softbody references and BodySlide project files must be inspected before implementing the actual converter; no guessed OSP/NIF paths or bone names are hard-coded.

## Intended scope

- Convert the naked body and worn body gear to GT Softbody automatically.
- Support the player, female NPCs, and custom races that are verified to use a compatible humanoid body/skeleton.
- Keep the two weight variants, TRI/morph output, skinning data, and armor partitions consistent.
- Keep UBE conversion isolated from Softbody conversion.

## Race safety policy

Khajiit and Argonian are excluded from GT Softbody by default.

1. Direct Khajiit/Argonian race EditorIDs are excluded, including vampire variants and custom EditorIDs containing either race name.
2. A custom race is also excluded when any ancestor in its `MorphRace` chain is Khajiit or Argonian.
3. The runtime helper `Records::SoftbodyExcluded` walks the complete `MorphRace` chain and detects cycles.
4. This policy is independent of UBE's `[Races]` map. Excluding a race from Softbody must not remove its existing UBE mapping or change UBE behaviour.

A custom beast race should only be allowed by a future explicit compatibility override after its target skeleton, mesh topology, and weight output have been checked. Do not provide a blanket allow-all-beast-races switch.

## What the published Softbody tools tell us

- [GT Softbody - More perfect physical collision of the body](https://www.nexusmods.com/skyrimspecialedition/mods/152103) is the target system. Its public page is adult-gated in this browsing session, so the exact current files and options could not be independently enumerated here.
- [Bodyslide Automatic Convert For GT-Softbody](https://www.nexusmods.com/skyrimspecialedition/mods/190813) describes a CBBE/BHUNP/UBE-to-Softbody BodySlide automation preset. Its page lists GT Softbody, BodySlide/Outfit Studio 5.8.2+, and Bone Limit Extender as requirements and explicitly says to enable the conversion-reference option when installing Softbody. The published workflow is an Outfit Studio automation, not a drop-in specification for UBE-Slider's native NIF converter.
- The conversion-preset posts include a report that a `Softbody conversion (necoco).osp` reference could not be found. This is an individual user's report, not proof that the official installation is always missing a file. It does mean the exact reference files and names must be inventoried from a working installation before hard-coding them.
- The published instructions warn that automatic outfit conversion cannot handle every complex outfit and may need manual Outfit Studio repair. The native converter must therefore fail safely on incompatible or malformed outfits instead of silently generating broken meshes.


## Uploaded Convert REF archive audit

The supplied `Convert REF.7z` was unpacked and its OSP/XML/OSD references inspected:

| Source | OSP | Sliders | OSD references |
|---|---|---:|---|
| CBBE | `Softbody Convert Reference (CBBE)` | 158 | 693 entries in its bundled OSD |
| UBE-Necoco | `Softbody Convert Reference (UBE-Necoco)` | 271 | 74 bundled entries plus 620 references to an external OSD |
| BHUNP | `Softbody Convert Reference (BHUNP)` | 184 | 867 entries in its bundled OSD |

All three OSPs set `GenWeights=true`, `PreventMorphFile=false`, and `KeepZappedShapes=false`.

### UBE-Necoco-specific findings

The UBE OSP declares `Convert Reference - Feet`, `Convert Reference - Hands`, and `Convert Reference - Head`, as well as the target `Softbody` and auxiliary shapes `body_VaginaOut`, `body_brs`, `body_butt`, and `body_rigid`. Unlike the CBBE and BHUNP references, it does not declare a single shape named `Conversion Reference`; treat it as a separate profile with explicit source/target shape mapping.

**The separately uploaded OSD has now been validated against the OSP:** `GT_Softbody (UBE-Necoco).osd` is a valid version-1 OSD with 621 unique entries. All 620 distinct entries referenced by the OSP exist in it; there are no missing references, parse errors, non-finite offsets, truncated records, or trailing bytes. One extra entry, `SoftbodyHide Thigh for Stocking`, is not referenced by the OSP. Together with the bundled `Softbody Convert Reference (UBE-Necoco).osd` (74 entries), all 694 OSP data references resolve (620 external + 74 bundled). The external file supplies 236 data references for the `Softbody` target shape (the OSP has 238 total references to that shape, including two bundled entries) plus the auxiliary body-shape morphs.

The external OSD contains 1,195,110 sparse vertex offsets. The highest referenced vertex index in any entry is 29,848. The separate target NIF's actual per-shape vertex counts and skinning data still need to be checked by the converter before these references can be used to generate output.

The existing `LoadSliderBody` implementation already honours OSP per-shape `DataFolder` overrides and reads the OSD file named by each slider's `Data` element. It can resolve this project layout once the referenced external OSD is present; the current UBE-specific `LoadAssets` pipeline still needs a separate Softbody profile and shape mapping.

A developer preflight command, `ubeconv-cli softbody-check --root "<BodySlide dir>" [--root ...]`, has been added. It loads the eight conversion-relevant shapes through `LoadSliderBody`, reports their vertex/slider/offset/bone counts, and fails if any sparse OSD vertex index lies outside its NIF shape. This command is source-added but has not yet been built or executed against a Windows BodySlide installation.

The UBE reference NIF also contains Softbody-specific skeleton name strings. That is a reason to validate actual shape skin instances and the installed skeleton, not proof by itself that each string is a weighted bone. Current `TransferWeights` only writes weights to bones already present in the clothing shape; safe Softbody bone expansion (or explicit fail-safe rejection) remains required.

The archive was audited but its binary reference assets have **not** been copied into this public fork. Keep these third-party game-mod assets outside the repository unless their redistribution terms are confirmed.

## Current source constraints

The existing converter is UBE-specific:

- `core/Convert.cpp` hard-codes the 3BA-to-UBE reference and the UBE torso, hands, and feet slider sets.
- `Assets::ube`, the merged target mesh, and the figure transfer table are UBE-specific.
- `plugin/AutoConvert.cpp` writes into `meshes/!UBEGen` and uses UBE manifests and preallocated slots.
- `plugin/ArmorSelect.cpp` redirects armor meshes through the UBE-generated cache.
- `plugin/Figure.cpp` builds the UBE target figure table and uses UBE-specific morph keys.
- The existing race map intentionally supports a limited UBE race family; it is not a Softbody compatibility test.

Softbody must be implemented as a separate target profile, with its own target assets, output directory, cache/manifest version, slot namespace, and runtime state. Do not reuse `!UBEGen` names or UBE manifests; a cached UBE mesh must never be selected as a Softbody output.

## Reference assets required before implementation

Inspect the user's installed GT Softbody / BodySlide files and verify:

- The exact GT Softbody target project/reference `.osp` and its referenced `.osd` slider data.
- Any 3BA-to-GT-Softbody conversion project/reference (including whether the `necoco` OSP is a separate optional file).
- Target base shape names, vertex counts, triangle topology, and both weight variants.
- Target body NIFs and TRI files, and whether the BodySlide output expects zeroed or preset-baked body meshes.
- Exact skeleton and bone names, including skin-to-bone transforms and any required Softbody helper bones.
- Required body parts, shape partitions, first-person meshes, and armor slot behaviour.

The Softbody-specific bone list must be handled deliberately. The current `TransferWeights` only transfers weights to bones already present in the clothing NIF; that is not sufficient if Softbody requires additional helper bones. Bone expansion must correctly update the skin instance, bone list, skin transforms, per-bone bounds, vertex weights, and dismember partitions. If a safe and valid expansion cannot be proven for a mesh, preserve the original mesh and report it as unconverted.

## Runtime gates required before enabling Softbody

All Softbody entry points must share one eligibility policy:

- Player naked-body toggle and skin/body selection.
- Female NPC naked-body selection and figure transfer.
- Custom-race mapping and `MorphRace` inheritance.
- Armor addon selection, generated-mesh redirects, and first-equip conversion queue.
- Offline prebuild task discovery and output manifests.

The race-exclusion check must happen before scheduling conversion and again before applying a generated mesh. If a race is excluded, keep its original body and armor paths and do not leave Softbody morph keys or generated-gear references attached. Switching away from a compatible race must also clear any Softbody-only state. Any failed conversion must fail closed and retain the source outfit.

## Implementation sequence

1. Inventory the installed GT Softbody and BodySlide reference assets; record exact names, topology, and skeleton requirements.
2. Add a generic conversion target profile while preserving UBE's current defaults and tests.
3. Add a separate Softbody converter, cache namespace, manifest, slots, and offline prebuild target.
4. Add runtime selection for the player, female NPCs, and verified custom races, with the beast-race exclusion checked before any conversion or redirect.
5. Add tests for reference validation, race eligibility, cache isolation, bone expansion, and fail-safe fallback.
6. Build and run the unit suite, then test in game with a human race, a custom human-derived race, Khajiit, and Argonian.

## Branch progress

- [x] Feature branch created from the same commit as upstream `main`.
- [x] Case-insensitive Khajiit/Argonian EditorID classifier added and unit-tested.
- [x] Runtime `MorphRace` ancestry exclusion helper added, with cycle protection.
- [x] Multi-level custom-race ancestry rule covered by unit tests.
- [x] CBBE, UBE-Necoco and BHUNP reference projects inventoried.
- [x] Separate UBE-Necoco target OSD supplied; all 694 OSP references resolve.
- [ ] Generic target-profile converter implemented.
- [ ] Naked-body, armor, figure, and prebuild integration implemented.
- [ ] Windows build, unit tests, and in-game validation completed.
