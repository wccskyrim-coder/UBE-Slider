# GT Softbody UBE-Necoco asset audit (uploaded CalienteTools.7z)

This document is grounded in the user's uploaded `CalienteTools.7z`, extracted locally for inspection. It supersedes earlier assumptions made from unrelated or older BodySlide assets.

## Selected target profile

The supplied asset is specifically the **GT Softbody UBE-Necoco** variant.

### Reference template

`CalienteTools/BodySlide/RefTemplates/SoftbodyUBE.xml`

The XML points to:

- Source file: `SliderSets\\Softbody Convert Reference (UBE-Necoco).osp`
- Set: `Softbody Convert Reference (UBE-Necoco)`
- `loadAll=true`
- Display name: `GT - Softbody Reference UBE Necoco`

### Body output profile

`SliderSets/GT_Softbody (UBE-Necoco).osp`

- Set: `GT_Softbody (UBE-Necoco)`
- Reference shape: `Softbody`
- ShapeData folder: `GT_Softbody (UBE-Necoco)`
- Source NIF: `GT_Softbody (UBE-Necoco).nif`
- Output path: `Meshes\\!UBE\\Body`
- Output stem: `femalebody_tangent`
- 8 shapes: `Box001`, `Box002`, `Softbody`, `VirtualGround`, `body_VaginaOut`, `body_brs`, `body_butt`, `body_rigid`
- 237 sliders and 621 OSD data entries; all referenced OSD files resolve inside the uploaded archive. The hidden `SkinnyMorph` slider has the BodySlide default `small=100`, `big=0` (effective `_0` default 1.0, `_1` default 0.0), which must be included when checking the built body. Distributed as:
  - `Softbody`: 237
  - `body_rigid`: 134
  - `body_brs`: 116
  - `body_butt`: 78
  - `body_VaginaOut`: 56

The same OSP contains multiple target meshes, not merely one torso. Future conversion code must retain the auxiliary shapes and their morphs; it must not assume the old UBE three-part torso/hands/feet layout.

### Conversion reference profile

`SliderSets/Softbody Convert Reference (UBE-Necoco).osp`

- Set: `Softbody Convert Reference (UBE-Necoco)`
- Source NIF: `Softbody Convert Reference (UBE-Necoco).nif`
- DataFolder: `Softbody Convert Reference (UBE-Necoco)`
- Output path: `Meshes\\!UBE\\Body`
- Output stem: `Softbody Convert Reference`
- 11 shapes:
  - `Box001`, `Box002`
  - `Convert Reference - Feet`
  - `Convert Reference - Hands`
  - `Convert Reference - Head`
  - `Softbody`
  - `VirtualGround`
  - `body_VaginaOut`, `body_brs`, `body_butt`, `body_rigid`
- 271 sliders and 694 OSD data entries; all referenced OSD files resolve inside the uploaded archive.
- The `Softbody` and `body_*` shapes use the ShapeData folder `GT_Softbody (UBE-Necoco)`; the three `Convert Reference - Head/Hands/Feet` shapes use the conversion-reference folder's local OSD.

This shape/data-folder split is important: the conversion reference combines the named `Convert Reference - Head/Hands/Feet` meshes with target Softbody body shapes and target morph data. The implementation must load each shape through its OSP `DataFolder` rules rather than assuming all OSD files live beside the reference NIF. Their exact geometric role must be measured from the NIF and OSD before assigning them a source/target meaning in code.

## Skeleton and physics evidence

The supplied target NIF reports the XML extra-data path:

`meshes\\actors\\character\\character assets\\softbodyFix.xml`

Its NIF string table includes the normal Skyrim skeleton plus Softbody-specific nodes, including (non-exhaustive): `CME Pelvis [Pelv]`, `Genitals`, `VaginaDeep*`, `NPC R/L PreButt`, `R_SoftButt*`, `L_SoftButt*`, `NPC LT/RT/LB/RB Anus*`, `Breast`, `Soft_L*`, `Soft_R*`, `SmpBrsGravity00`, `SmpBrsGravity01`, `HDT Belly`, and `NPC Belly`.

The reference NIF also contains an extensive Softbody/CME/collision-related node set and the three named conversion-reference meshes. This is evidence that a generic 3BA/UBE bone list or the old breast-weight-folding rule cannot be applied blindly. The NIF string table exposes the referenced `softbodyFix.xml` path, but the XML file itself is not present in the uploaded `CalienteTools.7z` archive. Per-shape skin bone lists and transforms still need to be queried with nifly before the converter changes bone weights; the runtime XML and full GT Softbody mod files must also remain installed in the game.

## Assets deliberately not selected as the base-body profile

- `GT_SoftbodyMax (UBE-Necoco) SexAnimation.osp` outputs to `meshes\\!UBE\\SexLab\\femalenudesuit`. This is a SexLab / animation nude-suit output, not the normal player body output.
- `GT_Softbody Breast Physics Spell(UBE Necoco).osp` outputs an SMP XML addon object under `Meshes\\!UBE\\actors\\character\\character assets\\Xml Addon SMP Object Female Breast`. It is an associated physics asset, not the main body.
- `GT_Softbody_*Collision (UBE-Necoco)` projects are collision variants and must not be treated as the base body.
- The CBBE, Erin-CBBE, BHUNP, and CBBE Softbody projects are not the chosen target. The uploaded archive contains the specifically matching UBE-Necoco reference and target projects.

## Pipeline implication

The package provides separate `Softbody Convert Reference` sets for BHUNP, CBBE, and UBE-Necoco. The selected `SoftbodyUBE.xml` explicitly points to the UBE-Necoco set, so the implementation must not feed an unnormalized 3BA mesh into it as though it were a 3BA reference. For a 3BA outfit, the planned pipeline is therefore:

1. Preserve UBE-Slider's already-required 3BA -> UBE normalization as an input stage.
2. Add a separate UBE -> GT Softbody UBE-Necoco stage using `SoftbodyUBE.xml` and `Softbody Convert Reference (UBE-Necoco).osp`.
3. Use `GT_Softbody (UBE-Necoco).osp` as the target body/output profile.
4. Keep body morphs and all auxiliary target shapes in sync.
5. Keep Softbody-specific XML, skeleton nodes, breast/butt physics, and collision data intact; never fold Softbody physics bones into `NPC Spine2` merely because the old UBE rigid-armor path did so.
6. Route the resulting mesh under a separate cache namespace and only publish it when all shape, bone, partition, and morph validations pass.

The conversion reference's exact shape topology and per-shape bone membership must be measured by the new `softbody-audit` CLI against the supplied files before implementing the geometry/weight transformation. The command also accepts `--built0` and `--built1` so actual BodySlide outputs can be compared against the OSP's `_0` and `_1` defaults, including the hidden `SkinnyMorph` default. The current code change adds that read-only audit; it does not claim to have implemented the final converter.

## Uploaded archive identifiers (SHA-256 prefixes)

| File | Size (bytes) | SHA-256 prefix |
|---|---:|---|
| `RefTemplates/SoftbodyUBE.xml` | 223 | `a69c5c74a61f4571` |
| `SliderSets/GT_Softbody (UBE-Necoco).osp` | 113,966 | `5607d34482b7d01e` |
| `ShapeData/GT_Softbody (UBE-Necoco)/GT_Softbody (UBE-Necoco).nif` | 3,981,837 | `152faa69c1e6897a` |
| `ShapeData/GT_Softbody (UBE-Necoco)/GT_Softbody (UBE-Necoco).osd` | 16,748,781 | `9d3bab9d3094ae07` |
| `SliderSets/Softbody Convert Reference (UBE-Necoco).osp` | 124,216 | `95af9c7d05386f3b` |
| `ShapeData/Softbody Convert Reference (UBE-Necoco)/Softbody Convert Reference (UBE-Necoco).nif` | 7,373,777 | `ca3e9c7112ae0dba` |
| `ShapeData/Softbody Convert Reference (UBE-Necoco)/Softbody Convert Reference (UBE-Necoco).osd` | 6,760,252 | `47cd98640a006a58` |


## Implementation foundation (GT Softbody profile loader)

The feature branch now has a dedicated SoftbodyAssets loader rather than routing the GT Softbody asset through the old 3BA-to-UBE Assets structure.

The loader follows RefTemplates/SoftbodyUBE.xml and its exact UBE-Necoco reference set. It loads five target skin shapes (Softbody plus four body_* auxiliaries), their matching reference-side shapes, and the three additional reference surfaces (Convert Reference - Head/Hands/Feet). OSP per-shape DataFolder rules remain delegated to LoadSliderBody, so the reference OSP's mixed target/reference data folders are respected.

It builds two separate concatenated point clouds:
- targetSurface: target body plus its four auxiliary skin shapes.
- referenceSurface: the five corresponding reference shapes plus Head/Hands/Feet.

These merged clouds intentionally contain only points, normals, and morph deltas. They are not skinning rigs; bone lists, weights, and per-bone matrices are deliberately not merged across Shapes. The loader verifies the main Softbody reference/target topology and same-index base positions, and rejects target slider names that are not represented by the reference surfaces. Reference-only sliders are preserved as a separate list, rather than incorrectly requiring them to exist in the target OSP; this is where the reference-side Boobs Squeeze morph belongs.

This is a profile/data-loading foundation only. It does not yet change game meshes or publish converted outfits.
