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
2. Keep Stage 1 entirely in the standard UBE torso index space; do not feed the GT built NIF into the UBE body splice.
3. In Stage 2, map the surviving UBE `BaseShape` onto the GT target with unique spatial vertex matches and exact mapped-triangle subset validation. Reject ambiguous or non-matching meshes.
4. Use `GT_Softbody (UBE-Necoco).osp` as the target body/output profile and its built NIF/TRI as the Stage-2 replacement.
5. Keep body morphs and all auxiliary target shapes in sync.
6. Keep Softbody-specific XML, skeleton nodes, breast/butt physics, and collision data intact; never fold Softbody physics bones into `NPC Spine2` merely because the old UBE rigid-armor path did so.
7. Route the resulting mesh under a separate cache namespace and only publish it when all shape, bone, partition, and morph validations pass.

The conversion reference's exact shape topology and per-shape bone membership must be measured with the `softbody-audit` CLI. The command accepts `--built0` and `--built1` so actual BodySlide outputs can be compared against the OSP's `_0` and `_1` defaults, including the hidden `SkinnyMorph` default. The two-stage converter is implemented; the real built-output and in-game checks listed below remain the acceptance tests.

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


## Second-stage conversion implementation

The converter now treats a GT Softbody body as a dedicated second-stage target after the existing 3BA-to-UBE conversion. It can also run this second stage on meshes already stored in the `!UBE\\` namespace, which is needed for UBE-native armor addons.

The second stage:
- Replaces `BaseShape` only when the incoming mesh still contains it, using the matching BodySlide-built `femalebody_tangent_0/1.nif`.
- Replaces the four GT Softbody auxiliary collision/skin Shapes and helper Shapes only when the body is present. Auxiliary SkinInstance classes and partitions are preserved from the GT Softbody build; the main `BaseShape` alone adopts the incoming body partition-slot IDs.
- Transfers Softbody main-body bone weights onto body-weighted garment vertices, retaining non-body garment bones and using the GT Softbody bind transforms for target body bones. It deliberately does not run the old rigid-breast fold-to-Spine2 operation in Softbody mode.
- Transfers reference-surface Morphs onto clothing and retained hand/foot Shapes, with the hidden `Soft To DefaultUBE` coordinate-mapping Morph excluded from garment TRI output. Reference-only garment Morphs such as `Boobs Squeeze` remain eligible.
- Preserves the existing TRI and merges by Shape/Morph name. GT Softbody body TRI sections replace the corresponding body sections; same-named garment Morphs are replaced while unrelated Stage-1 Morphs are kept.
- Copies the `HDT Skinned Mesh Physics Object` reference from the built GT Softbody body, including the bodyless-outfit case, and imports the GT Softbody skeleton hierarchy when the body Shape was zapped.

Skin-space handling is strict: skinned Shapes with no stored Global-to-Skin matrix must have that matrix calculated from their Skin-to-Bone transforms and node hierarchy. Failure to calculate it is a conversion error; it is never silently treated as identity. This applies to shared `GlobalVerts`/morph-space calculations and to Softbody garment weight transfer.

## NPC and figure morph targeting

When the GT Softbody profile and both built body weight variants plus body TRI are present, FigureTable is constructed with:
- GT Softbody `Softbody` target geometry and target Morphs,
- the 3BA source body and source Morphs,
- the reference `Soft To DefaultUBE` mapping Morph to locate the reference surface in standard UBE space.

This prevents standard UBE vertex/Morph deltas from being written directly to GT Softbody body vertices. The ordinary UBE FigureTable remains the fallback when the Softbody build is not configured. Custom mapped UBE races are eligible for the Softbody FigureTable when their race pointer is in the configured source-to-UBE mapping.

## Validation still required

The code now has unit coverage for morph-surface concatenation, TRI overlay behavior, and a synthetic 3BA-to-GT-Softbody FigureTable solve. NIF file-writing and runtime behavior still require validation against real BodySlide outputs:
- Build the updated Windows branch and run all unit tests.
- Run `softbody-audit` against the supplied BodySlide folder and built `_0/_1` NIFs.
- Convert representative armor sets with and without `BaseShape`, including one UBE-native addon; inspect the resulting SkinInstance, bone list, bind transforms, partition maps, BODYTRI, and XML reference.
- Verify in game that breast/belly/pelvis dynamic bones remain active under both player and mapped female NPCs, including when a full-body outfit removes `BaseShape`.


## Skin palette and partition validation hardening

The garment skin-weight transfer now normalizes each vertex before building the output bone palette:
- Duplicate influences for the same bone are merged.
- Negative and non-finite weights are rejected.
- Influences below the NIF skin-data write threshold are removed.
- The four strongest influences are retained and normalized to a sum of 1.
- Rigid breast plates fold GT Softbody breast/support/gravity influences to Spine2 only when Stage 1 identifies the shape as rigid; ordinary soft garments retain those dynamic influences.

The output palette is rebuilt by resolving every bone name to a real `NiNode` block. Target body bones use the GT Softbody body's Global-to-Bone bind transform; garment-only bones keep their source Global-to-Bone transform converted into the garment's Skin coordinate system. The original garment Global-to-Skin transform is retained.

For Skyrim `BSTriShape`, both weight representations are written:
- The per-vertex `BSTriShape` weight stream.
- The per-bone `NiSkinData::BoneData::vertexWeights` tables.

This is required because nifly's `UpdateSkinPartitions` rebuilds the Skyrim skin partition from `NiSkinData`, while the game mesh also carries the per-vertex stream. The converter now checks that the two representations agree before saving.

After rebuilding, the converter validates:
- Bone names and node block IDs round-trip in the same palette order.
- Global-to-Skin and every Skin-to-Bone matrix remain unchanged from the expected transforms.
- Per-vertex weights are finite, non-negative, normalized, unique by bone, and at most four influences.
- NiSkinData weight tables match the expected per-vertex values.
- Every partition has consistent vertex, bone, weight, and mapping counts; local bone indices map into the Shape palette, partition bone counts stay within Skyrim SE's 80-bone partition limit, and triangle-to-partition assignments are valid.

Unit tests cover duplicate-weight merging, tiny-weight pruning, four-influence truncation and normalization, invalid-number rejection, and invalid bone/weight data. These checks do not replace an in-game FSMP test, but they prevent structurally inconsistent skin data from being written.

## Running the built-asset audit

Build the CLI from the repository root with the same branch that is being tested. The Windows
RelWithDebInfo build produces:

```text
build\RelWithDebInfo\ubeconv-cli.exe
```

Run the audit against the BodySlide roots that contain the selected GT Softbody UBE-Necoco
project, the standard UBE body project, and the 3BA-to-UBE reference project. A root is the
directory directly containing `SliderSets`, `ShapeData`, and (where applicable) `RefTemplates`;
it is not the parent `CalienteTools` directory.

PowerShell example (replace the paths with the actual mod staging directories):

```powershell
$cli = ".\build\RelWithDebInfo\ubeconv-cli.exe"
$gtBodySlide = "D:\Mods\GT Softbody UBE-Necoco\CalienteTools\BodySlide"
$ubeBodySlide = "D:\Mods\UBE 2.0\CalienteTools\BodySlide"
$conversionRefs = "D:\Mods\UBE Slider references\CalienteTools\BodySlide"
$builtBody = "D:\Skyrim\Data\meshes\!UBE\Body"
$builtBodyTri = "D:\Skyrim\Data\meshes\!UBE\Body\femalebody_tangent.tri"

$auditArgs = @(
    "softbody-audit",
    "--root", $gtBodySlide,
    "--root", $ubeBodySlide,
    "--root", $conversionRefs,
    "--built0", "${builtBody}\femalebody_tangent_0.nif",
    "--built1", "${builtBody}\femalebody_tangent_1.nif",
    "--builtTri", $builtBodyTri
)
& $cli @auditArgs
```

If all selected projects and references are already present below one BodySlide directory,
pass that directory once with `--root`. With split mod staging, pass every relevant BodySlide
root; `Resolve` searches them in the order supplied. Put the root containing the intended
GT Softbody UBE-Necoco files first when resolving the Softbody project paths.


## One-command Windows audit

From the repository root, run the helper after building the current branch:

```powershell
.\Run-GTSoftbodyAssetAudit.ps1 -BuiltBodyDirectory "D:\Skyrim\Data\meshes\!UBE\Body"
```

Replace the example body directory with the actual directory containing the three
`femalebody_tangent_0.nif`, `femalebody_tangent_1.nif`, and
`femalebody_tangent.tri` files. The helper defaults to the three BodySlide roots
listed in the user's asset audit and can be overridden with
`-GtBodySlideRoot`, `-ConversionReferenceRoot`, and `-UbeBodySlideRoot`.
It uses `build\RelWithDebInfo\ubeconv-cli.exe` by default; override this with
`-BuildDirectory` when the CLI is in another build directory.

The helper checks that every input exists before starting, passes all three built
outputs to `softbody-audit`, preserves the CLI exit code, and writes a uniquely
named log under `%TEMP%\UBE-Slider\SoftbodyAudit`. It only reads BodySlide
assets and built NIF/TRI files; it does not write to the game Data directory or
modify MO2 files. Do not continue to outfit conversion unless the CLI reports
exit code 0.

### Required pass conditions

- The reference template resolves to `Softbody Convert Reference (UBE-Necoco).osp` and the
  matching set name.
- Every standard UBE torso vertex maps uniquely to a GT Softbody `Softbody` vertex within
  1.0 units, and mapped UBE triangles are an exact vertex-subset of the GT triangle topology.
  Full vertex counts and full topology do not have to be identical.
- Stage 1 cuts the standard UBE body in its own index space. Stage 2 derives a separate
  GT-target-index to output-index map from the surviving UBE `BaseShape`, using canonical
  GT Softbody ShapeData coordinates rather than weight-specific `_0`/`_1` built coordinates.
  The Stage-1 UBE cut map must never be reused as a GT body map.
- At conversion time, built `Softbody` and all four auxiliary target Shapes must retain the
  canonical OSP/OSD vertex counts and triangle topology before the canonical map is applied.
- For both built weight variants, `Softbody` and all four auxiliary target Shapes
  (`body_brs`, `body_butt`, `body_VaginaOut`, `body_rigid`) have the expected vertex
  positions, topology, bones, and per-vertex weights.
- When `--builtTri` is supplied, the generated BodySlide TRI contains position-morph
  entries for exactly one `Softbody` Shape and all four required auxiliary Shapes
  (`body_brs`, `body_butt`, `body_VaginaOut`, `body_rigid`), with no conflicting
  pre-renamed `BaseShape`. Position and UV morph sections are parsed separately;
  both are preserved through TRI merge/remap operations, and recognized body/auxiliary
  indices, names, multipliers and deltas are validated before conversion.
- The audit ends with `[Audit complete]` and returns exit code 0.

Exit code 3 means at least one supplied built Shape did not match the OSP/OSD-derived target
expectations. Exit code 4 means the standard UBE torso and GT Softbody main Shape cannot safely
share the index-based body cut. Exit code 5 means the supplied body TRI failed shape/morph
validation. Other non-zero exits indicate an invocation or asset-loading error. Do not proceed
to representative outfit conversion until the relevant audit checks pass.

This command validates the built NIF geometry and skinning against the BodySlide source data.
With `--builtTri`, it also validates body and auxiliary morph index ranges and morph values.
It does not validate SMP XML runtime loading or in-game physics; those remain separate checks.
