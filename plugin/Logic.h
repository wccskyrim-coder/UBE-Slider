#pragma once
// Game-independent rules of the plugin; unit-tested in ubeconv-tests.

#include "ubeconv.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace UBEComp::Logic {

    // "NordRace" -> "00UBE_NordRace", "NordRaceVampire" -> "00UBE_NordRaceVampire"; nullopt if unsupported.
    std::optional<std::string> UbeRaceEditorId(std::string_view vanillaEdid);

    // Spec F: the UBE race EditorIDs to try for a race, best first; empty: no UBE race. `ini` is its [Races]
    // entry (empty: none, "none": excluded), `morphEdid` the EditorID of its MorphRace (empty: none), used only for a
    // race the player can have (`playerRace`: playable, or the vampire variant of a playable race).
    std::vector<std::string> UbeRaceCandidates(std::string_view edid, std::string_view morphEdid, std::string_view ini,
                                               bool playerRace);

    // GT Softbody is not assumed compatible with beast-race body plans. The game-facing Records helper also walks
    // the full MorphRace chain for custom-race descendants.
    bool IsSoftbodyExcludedRaceId(std::string_view editorId);
    // All EditorIDs in a race's MorphRace ancestry, including the race itself.
    bool IsSoftbodyExcludedRaceChain(std::span<const std::string_view> ancestry);

    // Lowercase, backslashes, no leading "meshes\".
    std::string NormalizeMeshPath(std::string_view path);
    // PGPatcher copies a mesh it patches differently per record to "_pgpatcher_dups\<n>\<path>": the path without
    // that prefix (normalized). A hand-made UBE mesh and the BodySlide project go by it; the conversion stays per copy.
    std::string StripPgDups(std::string_view normalized);

    enum class Redirect { None, HandMade, Generated };
    // Stage 2 (hand-made "!ube\" + StripPgDups) before stage 3 ("!ubegen\"); never re-redirects such paths.
    Redirect PickRedirect(std::string_view normalized, const std::function<bool(const std::string&)>& exists);

    // Spec A, P1: body armor also covers slot 53 so the UBE torso (32+53) hides under it.
    std::uint32_t EffectiveSlots(std::uint32_t mask, bool slot53Rule);

    struct ManifestEntry {
        std::string output;
        std::string source;
        std::uint64_t size = 0;
        std::uint64_t mtime = 0;
        std::uint32_t converterVersion = 0;
        bool ok = false;
        // The game mesh the material came from (ConvertOptions::materialSource); 0 without one.
        std::uint64_t materialSize = 0;
        std::uint64_t materialMtime = 0;
    };
    std::vector<ManifestEntry> ParseManifest(std::string_view text);
    std::string FormatManifest(const std::vector<ManifestEntry>& entries);
    // `current`: the entry a conversion now would write (ok ignored).
    bool NeedsConversion(const ManifestEntry* existing, const ManifestEntry& current);
    // Bump whenever the conversion maths or an output format in core/ changes: every "ok" output is rebuilt.
    inline constexpr std::uint32_t kConverterVersion = 21;
    // Up to date when any of the known entries (game list, prebuild list; null = none) needs no conversion.
    bool UpToDate(std::span<const ManifestEntry* const> known, const ManifestEntry& current);
    // The mesh the game requests for a manifest output: "!UBEGen\x\y_0.nif" -> "x\y_1.nif", "!UBEGen\x\s.nif" ->
    // "x\s.nif". nullopt for anything else.
    std::optional<std::string> RequestedMesh(std::string_view output);
    // The armors prebuild checks: RequestedMesh of the game's list, then of its own (an armor up to date through
    // prebuild is never recorded by the game), each once, in that order.
    std::vector<std::string> PrebuildTasks(const std::vector<ManifestEntry>& game, const std::vector<ManifestEntry>& own);

    // BodySlide output "meshes\armor\x" + "cuirass" and game mesh "armor\x\cuirass_1.nif" map to the same key.
    std::string ProjectKey(std::string_view outputPath, std::string_view outputFile);
    std::string ProjectKeyForMesh(std::string_view normalizedMesh);

    // AutoConvert targets, relative to Data\meshes: both weight variants for a "_0"/"_1" mesh, else the
    // mesh itself, all under "!UBEGen\". `tri` is also the BODYTRI value (engine notes §8). nullopt for
    // anything that could leave "!UBEGen\" (absolute, "..") or is not a .nif.
    struct GenOutputs {
        std::vector<std::string> meshes;
        std::string tri;
    };
    std::optional<GenOutputs> GeneratedOutputs(std::string_view normalizedMesh);

    // The file one conversion writes for a GeneratedOutputs name: "x\cuirass_1.nif" -> "x\cuirass.<16 hex>_1.nif",
    // "x\halo.nif" -> "x\halo.<16 hex>.nif". A new name per conversion: the engine keeps models (SKEE tri files) by
    // path, a rewrite under the old name mixed a held weight variant with the new one into spikes. The weight suffix
    // stays last, the engine swaps it for the other variant.
    std::string StampedName(std::string_view name, std::uint64_t stamp);
    // `file` is the GeneratedOutputs file name `name` itself or one of its StampedName files (case-insensitive).
    bool IsGeneratedOf(std::string_view name, std::string_view file);
    // Of the file names in one folder, the newest StampedName of `name`, else `name` itself (older converters).
    std::optional<std::string> PickGenerated(std::string_view name, const std::vector<std::string>& files);

    // The user's built UBE body equals the zeroed base shape within tolerance (game units).
    bool IsZeroedBuild(const std::vector<ubeconv::Vector3>& built, const std::vector<ubeconv::Vector3>& base, float tolerance);

    // B2 decision (docs/measurements/baseline.md): head items stay unconverted in v1.
    bool IsHeadItem(std::uint32_t armorSlotMask);

    struct ShapeInfo {
        std::string name;
        std::size_t vertexCount = 0;
    };
    // Engine notes §9: a shape named "3BA*", the full 3BA body vertex count, or a 3BA-only slider.
    bool Has3BAEvidence(const std::vector<ShapeInfo>& shapes, const std::vector<std::string>& projectSliders);

    // A slider set that builds a mesh.
    struct ProjectCandidate {
        bool exists = false;    // its ShapeData nif is there
        bool evidence = false;  // Has3BAEvidence
        std::vector<std::string> shapes;
    };
    // Several sets often build one mesh: a mod's CBBE and 3BA projects, or a replacer's 3BA project and 3BA Vanilla's of
    // the armor it replaces (STATUS.md item 28). Among those that exist: the one with the most shape names of the built
    // game mesh (`built`, empty if it is not loose), then 3BA ones, then the first. nullopt if none exists.
    std::optional<std::size_t> PickProject(const std::vector<ProjectCandidate>& candidates, const std::vector<std::string>& built);

    // Engine notes §1, DAV coexistence: the 0x17 bytes at InitWornForm+0x2F0 after DAV's patch are
    // `mov rdx,r13; mov rcx,rbp; mov rax,imm64; call rax; nop x5`. Returns DAV's call target (the imm64).
    std::optional<std::uintptr_t> MatchDavPatch(std::span<const std::uint8_t, 0x17> code);
    // The engine's original 0x17 bytes at `siteBase` (= InitWornForm+0x2F0), ending in `call callee`;
    // nullopt if the callee is out of rel32 range.
    std::optional<std::array<std::uint8_t, 0x17>> OriginalInitWornBytes(std::uintptr_t siteBase, std::uintptr_t callee);

    // TintSwap face-data site 1 (engine notes §4; AE 24730+0x5A as on 1.7.104), starting 0x13 bytes before
    // the call: `mov r14,[rbx+158h]; test r14,r14; jz; mov rcx,rbx; call GetSex; movsxd rcx,eax;
    // mov r14,[r14+rcx*8+4A8h]`, i.e. r14 = npc->race->faceRelatedData[sex] with the NPC in rcx.
    bool MatchFaceDataSite(std::span<const std::uint8_t, 0x23> code);

    // A tint asset's mask type (TINP, TintLayer::SkinTone); TintMask::Type uses the same numbers.
    enum class TintType : std::uint8_t {
        kNone = 0,
        kLips,
        kCheeks,
        kEyeliner,
        kUpperEyeSocket,
        kLowerEyeSocket,
        kSkinTone,
        kPaint,
        kLaughLines,
        kLowerCheeks,
        kNose,
        kChin,
        kNeck,
        kForehead,
        kDirt,
    };
    // A race tint asset: its TintLayer index (TINI) and mask type.
    struct TintAssetRef {
        std::uint16_t index = 0;
        TintType type = TintType::kNone;
    };
    // A player tint mask; `slot`: position in the old race's tint list of the asset whose texture it
    // points at (nullopt: not an asset of that race). `type` is the mask's own type.
    struct TintMaskRef {
        std::optional<std::size_t> slot;
        TintType type = TintType::kNone;
        float alpha = 0.0f;
    };
    // The slot of a mask: the position of `texture` (the mask's TESTexture pointer) among `assetTextures` (the
    // addresses of a race's TintAsset::file, in list order); nullopt if it points at no asset of that race.
    std::optional<std::size_t> TintSlot(const void* texture, std::span<const void* const> assetTextures);
    // Why a mask with a valid slot keeps its pointer.
    enum class TintKeep : std::uint8_t {
        kNone,           // moved, or not from the old race
        kNoCounterpart,  // no unique target (type for ordinary layers, index for Paint, Dirt and none)
        kOtherType,      // Paint, Dirt or none: the target asset at that index has another mask type
        kVisibleDesign,  // Paint or none-type layer with alpha > 0: the same index holds another design
    };
    struct TintMove {
        std::optional<std::size_t> to;  // target asset position; nullopt keeps the pointer
        bool clear = false;             // set alpha to 0
        TintKeep kept = TintKeep::kNone;
    };
    // Task 7 rules 3/4. An ordinary layer (every mask type but Paint, Dirt and none, one per race) moves to the
    // target's only asset of its type; with several, to the one with its TintLayer index, else nowhere. The races
    // number these layers differently (Breton 16-27, UBE 24-36). Paint, Dirt and none-type layers match by index:
    // an index missing or repeated in the target has no counterpart, and one of another mask type is none either.
    // A visible Paint or none-type layer (tattoos have no type) never moves: index is not content, the UBE race
    // holds other designs there. With `clearNonSkin` every layer with a valid slot but the skin tone is emptied,
    // moved or not. Masks without a valid slot stay untouched.
    std::vector<TintMove> PlanTintMoves(std::span<const TintMaskRef> masks, std::span<const TintAssetRef> from,
                                        std::span<const TintAssetRef> to, bool clearNonSkin);

    // RaceSexMenu reads the race's tint assets in parallel to the player's tint list. The menu swap to the
    // UBE face data is safe only if every player tint list (`listSizes`) has an entry per UBE tint asset;
    // a list the engine built for the vanilla race (33-36 entries against 108) ends in a null read.
    bool MenuSwapFits(std::span<const std::size_t> listSizes, std::size_t ubeAssets);

    // Makeup per UBE state (user decision 2026-11-07, replaces spec tint rule 3 "the other layers start empty"):
    // the toggle remembers the visible layers of the state it leaves and puts back those of the state it enters.
    struct TintMaskView {
        bool present = false;  // false: null mask
        TintType type = TintType::kNone;
        std::uint32_t color = 0;  // RGBA as the engine stores it
        float alpha = 0.0f;
        std::string path;  // the texture path the mask shows
    };
    struct MakeupLayer {
        std::uint32_t list = 0;
        std::uint32_t index = 0;  // position in that tint list
        TintType type = TintType::kNone;
        std::uint32_t color = 0;
        float alpha = 0.0f;
        std::string path;
        bool operator==(const MakeupLayer&) const = default;
    };
    // The visible layers (alpha > 0, a path) of tint list `list`, without the skin tone.
    std::vector<MakeupLayer> SnapshotMakeup(std::uint32_t list, std::span<const TintMaskView> masks);
    // The positions in `stash` that tint list `list` (`masks`) can take back: same list, the index in range, a mask
    // there and of the same type.
    std::vector<std::size_t> RestorableMakeup(std::span<const MakeupLayer> stash, std::uint32_t list,
                                              std::span<const TintMaskView> masks);
    // Co-save form of a stash; Decode returns nullopt for truncated or malformed data.
    std::vector<std::uint8_t> EncodeMakeup(std::span<const MakeupLayer> stash);
    std::optional<std::vector<MakeupLayer>> DecodeMakeup(std::span<const std::uint8_t> data);

    // Engine notes §4, RaceMenu aliasing: SetNthTintMaskTexturePath writes through a mask into the race's TintAsset.
    // The positions whose `live` path names another file than the one `recorded` at data load (case-insensitive,
    // '\' and '/' equal). With unequal lengths only the common prefix is compared.
    std::vector<std::size_t> RewrittenAssets(std::span<const std::string_view> recorded, std::span<const std::string_view> live);

    // T4 (STATUS.md item 38): the player's tint masks point at player-owned copies of the race tint assets, so
    // RaceMenu's SetNthTintMaskTexturePath writes land there instead of in data every actor of the race shares.
    // Bookkeeping over opaque pointers: one private texture per (tint list, mask index), made once and never freed
    // (the engine and RaceMenu may hold the pointer), each with its origin, the race asset it was copied from.
    class PrivateTextures {
    public:
        // The private texture of (list, index); nullptr if none was made yet.
        const void* Slot(std::size_t list, std::size_t index) const;
        // Records `texture` as the private texture of (list, index), copied from `origin`. False (nothing recorded)
        // if (list, index) has one already, `texture` is null or already known.
        bool Add(std::size_t list, std::size_t index, const void* texture, const void* origin);
        bool IsPrivate(const void* texture) const;
        // The origin of a private texture; any other pointer (race asset, foreign, null) unchanged.
        const void* Resolve(const void* texture) const;
        // False if `texture` is not private.
        bool SetOrigin(const void* texture, const void* origin);
        std::size_t Size() const { return entries_.size(); }

    private:
        struct Entry {
            std::size_t list = 0;
            std::size_t index = 0;
            const void* texture = nullptr;
            const void* origin = nullptr;
        };
        std::vector<Entry> entries_;
    };

    struct PrivatizeCounts {
        std::size_t adopted = 0;  // were on a race asset, now on their private texture
        std::size_t kept = 0;     // already private: path and origin unchanged
        std::size_t created = 0;  // private textures made in this pass
        std::size_t failed = 0;   // `make` returned null: the mask stays on the race asset
    };
    // One pass over a tint list; `textures` holds each mask's texture pointer and is updated in place. A mask on one
    // of `raceAssets` (MoveMasks just moved it there, or the engine or RaceMenu put it there) gets the private texture
    // of (list, index): `make(asset)` creates it the first time, `copyPath(slot, asset)` gives it the asset's current
    // path (that may be RaceMenu's makeup), and the asset becomes its origin. A mask already on a private texture keeps
    // it with path and origin, so RaceMenu's makeup survives a second pass. Null and foreign pointers stay.
    PrivatizeCounts Privatize(PrivateTextures& pool, std::size_t list, std::span<const void*> textures,
                              std::span<const void* const> raceAssets,
                              const std::function<const void*(const void* origin)>& make,
                              const std::function<void(const void* slot, const void* origin)>& copyPath);
    // Before a save: every mask on a private texture points at its origin. Returns per position the private texture
    // it had (nullptr: none), for PrivateAfterSave.
    std::vector<const void*> OriginsForSave(const PrivateTextures& pool, std::span<const void*> textures);
    // After the save: each position still on the origin of the private texture it had (`saved`) gets that texture
    // back, path untouched. Returns how many.
    std::size_t PrivateAfterSave(const PrivateTextures& pool, std::span<const void*> textures, std::span<const void* const> saved);
    // The save window over all tint lists (`lists`: per list each mask's texture pointer, updated in place). Open from
    // kSaveGame until its after-save task, or a privatize pass before it, closes it.
    class SaveWindow {
    public:
        enum class Begun : std::uint8_t {
            kOpened,          // private masks now on their origins; the caller queues the after-save task
            kNothingPrivate,  // no mask is private: no window, no task
            kAlreadyOpen,     // a second save before the task ran: `lists` untouched, the queued task closes it
        };
        struct BeginResult {
            Begun state = Begun::kNothingPrivate;
            std::size_t onOrigin = 0;
        };
        BeginResult Begin(const PrivateTextures& pool, std::span<std::vector<const void*>> lists);
        // Closes an open window (PrivateAfterSave per list, makeup paths untouched); returns how many masks are back.
        // A closed window leaves `lists` alone and returns 0.
        std::size_t Close(const PrivateTextures& pool, std::span<std::vector<const void*>> lists);
        // A load: the new game's masks are not the saved ones.
        void Drop() { saved_.clear(); }
        bool IsOpen() const { return !saved_.empty(); }

    private:
        std::vector<std::vector<const void*>> saved_;
    };
    // After a privatize pass the race assets get their data-load paths back: exactly the RewrittenAssets positions,
    // each with its `recorded` path.
    struct AssetRestore {
        std::size_t pos = 0;
        std::string_view path;
        bool operator==(const AssetRestore&) const = default;
    };
    std::vector<AssetRestore> AssetsToRestore(std::span<const std::string_view> recorded, std::span<const std::string_view> live);

    // A player head part: its BGSHeadPart type and whether the new race may use it.
    struct HeadPartRef {
        std::uint32_t type = 0;
        bool valid = true;
    };
    // Race switch in UBE mode (vampire, cure, back from a beast form): only parts the new race cannot use
    // change. Returns the positions in `defaultTypes` (the new race's default parts) to apply: per invalid
    // part the first default of its type. An invalid part without a default of its type stays.
    std::vector<std::size_t> HeadPartsToReplace(std::span<const HeadPartRef> current, std::span<const std::uint32_t> defaultTypes);

    // Whether a worn head part stays on a race switch in UBE mode. The head mesh (type 1) must list the UBE race. Other
    // parts may also list the player's race or the UBE race's vanilla counterpart: a custom race (DaedraSeducerRace ->
    // 00UBE_NordRace) is offered the parts of its mapped race (NordRace). Eyes (type 2) on those two lists must also be
    // UBE-compatible. No list: valid for every race.
    struct WornPartValidity {
        std::uint32_t type = 0;
        bool hasList = true;
        bool listsUbe = false;
        bool listsRace = false;
        bool listsCounterpart = false;
        bool ubeCompatible = false;
        bool hasModel = true;  // false: draws nothing (MarksFemaleHumanoid00NoGash), stays on every race
    };
    bool ValidAfterRaceSwitch(const WornPartValidity& part);

    // `types`: the BGSHeadPart types the vanilla head wears. Without a scar (type 5) RaceMenu puts the first scar of its
    // list on the head (run 15: 000CoDB_MarksFemaleHumanoid01LeftGash); the model-less "no scar" part keeps the slot.
    bool NeedsScarPlaceholder(std::span<const std::uint32_t> types);

    // A part on the UBE head that belongs to the vanilla head (run 16: an older save's UBE head wore the vanilla scar
    // 000CoDB_... and DaedraSeducer_Mouth). Non-UBE scars (type 5) do not fit the UBE head; a non-UBE misc part (type 0)
    // is only kept as an extra of a worn part (a foreign hair's hairline), since RaceMenu offers no misc parts.
    // A model-less part (the "no scar" placeholder) shows nothing and is never a leftover (run 17).
    struct UbeHeadPart {
        std::uint32_t type = 0;
        bool ubeMade = false;
        bool extraOfWornPart = false;
        bool hasModel = true;
    };
    bool LeftoverOnUbeHead(const UbeHeadPart& part);

    // 2026-11-28: a CharGen preset with the vanilla mouth (DS Daedra form) replaces the UBE mouth (ChangeHeadPart swaps
    // the part of the same type), then the vanilla mouth comes off as a leftover: no teeth, and the next preset save
    // keeps that. `wornUbeModels`: models of the UBE-made parts worn; the race's UBE mouth goes back if none matches
    // (case-insensitive; the vampire mouth shares the model).
    bool NeedsUbeMouth(std::span<const std::string_view> wornUbeModels, std::string_view mouthModel);

    // The head parts one head (vanilla or UBE) wore when the player last left it, kept across UBE on/off and saved in
    // the co-save (run 15: the toggle put the race defaults on, losing lashes, eye wetness and hair). FormIDs.
    struct HeadPartMemory {
        std::uint32_t race = 0;
        std::vector<std::uint32_t> parts;
        bool operator==(const HeadPartMemory&) const = default;
    };
    std::vector<std::uint8_t> EncodeHeadParts(const HeadPartMemory& memory);
    std::optional<HeadPartMemory> DecodeHeadParts(std::span<const std::uint8_t> data);

    // A remembered part that still exists: its type and whether UBE made it.
    struct RememberedPart {
        std::uint32_t type = 0;
        bool ubeMade = false;
    };
    // Whether the remembered parts can go back on: same race as then, a head mesh (type 1) of the wanted kind (UBE-made
    // for the UBE head, not for the vanilla head), and no UBE-made part on the vanilla head.
    bool UsableHeadMemory(bool sameRace, bool ube, std::span<const RememberedPart> parts);

    // STATUS.md item 39: the set of compatible-part candidates a head part belongs to (the IoU rule decides afterwards).
    // Foreign (Spec C): playable at data load, not UBE-made, not from the base game, valid for a mapped race; RaceMenu
    // lists and race changes consult this set. Base game: defined in Skyrim.esm, Update.esm or a DLC, valid for a mapped
    // race, playable or not (a CharGen preset may hold either), but never a default eye of a vanilla race: most generic
    // NPCs wear those, so they are never written. Only the player's worn parts consult the base-game set.
    enum class PartSet : std::uint8_t { kNone, kForeign, kBaseGame };
    struct PartOrigin {
        bool ubeMade = false;
        bool baseGame = false;
        bool playable = false;
        bool validForMappedRace = false;
        bool vanillaRaceDefault = false;
    };
    PartSet CandidateSet(const PartOrigin& part);

    // STATUS.md item 39, replacing the runtime copies of item 32: while the player wears a compatible eye or brow record
    // with the UBE head, the record itself carries the UBE target's model and TRI paths. The worn part then has a plugin
    // FormID, so a CharGen preset stores the chosen part. Its own paths come back once she no longer wears it, UBE goes
    // off or a save loads. NPCs without FaceGen wearing the same record see it on the UBE mesh meanwhile.
    struct PartState {
        bool worn = false;        // the player wears it
        bool compatible = false;  // classified UBE-compatible (foreign, or base-game eyes for the player)
        bool target = false;      // its kind has a UBE target now (UBE head, female, not in beast form)
        bool written = false;     // it carries UBE paths now
        bool current = false;     // written with the current target's paths
    };
    enum class PartPaths : std::uint8_t { kWrite, kRestore };
    struct PartChange {
        std::size_t pos = 0;
        PartPaths paths = PartPaths::kWrite;
        bool operator==(const PartChange&) const = default;
    };
    // Worn, compatible and with a target: the target's paths are written unless it has them already. Written but not
    // all three: its own paths are restored. Everything else stays.
    std::vector<PartChange> PlayerPartChanges(std::span<const PartState> parts);

    // An extra part of an eye or brow record that carries UBE paths (Eyes). Lashes such as NEB_FemaleLashes_Tinted are
    // shaped for the vanilla head and sat next to the UBE lashes (2026-11-12).
    struct ExtraView {
        bool present = false;
        bool ubeMade = false;
    };
    // The positions of the extra parts taken off while the record carries UBE paths: every present one not made for UBE.
    std::vector<std::size_t> SuspendedExtras(std::span<const ExtraView> extras);

    // ArmorSelect's model-copy cache: ARMAs sharing a mesh can have different alternate textures, so the
    // copy belongs to the source model and the new path together.
    std::string ModelCacheKey(std::uintptr_t sourceModel, std::string_view path);

    // RaceMenu lists playable head parts only. UBE off: UBE-made parts are hidden. UBE on: UBE-made parts show; of the
    // foreign ones, faces stay hidden, eyes show only if `ubeCompatible` (Spec C) and brows always if. The other foreign types show if
    // `headFit` (Spec E fits them to the UBE head), else only hair (UBE makes vanilla hair valid for its races on purpose).
    // `ubeMade`: originally valid for a UBE race and for none of the mapped vanilla races.
    bool HideInRaceMenu(bool ubeMode, std::uint32_t headPartType, bool ubeMade, bool ubeCompatible, bool headFit);

    // The entry of `to` at the index `item` has in `from` (face texture sets: vanilla race <-> UBE race);
    // `fallback` if `item` is not in `from` or `to` has no entry there.
    template <class T>
    T* Counterpart(std::span<T* const> from, std::span<T* const> to, const T* item, T* fallback) {
        for (std::size_t i = 0; i < from.size(); ++i) {
            if (from[i] == item) return i < to.size() && to[i] ? to[i] : fallback;
        }
        return fallback;
    }

    // STATUS.md item 39: a face texture set counts as UBE if it is in the UBE race's list, is its default, or is defined
    // in UBE_AllRace.esp (`ubeMade`: another UBE race's set, e.g. from a CharGen preset).
    template <class T>
    bool IsUbeFaceTexture(const T* current, bool ubeMade, std::span<T* const> ube, const T* ubeDefault) {
        return current && (ubeMade || current == ubeDefault || std::ranges::find(ube, current) != ube.end());
    }
    // The face texture set the UBE head needs instead of `current`; nullptr: keep `current`. A UBE set stays. Any other
    // (the vanilla race's, another race's such as a Daedra Seducers preset's, or none) takes its counterpart in `ube` by
    // its index in `vanilla` (Counterpart), else `ubeDefault`; without a UBE default such a set stays.
    template <class T>
    T* UbeFaceTexture(const T* current, bool ubeMade, std::span<T* const> vanilla, std::span<T* const> ube, T* ubeDefault) {
        if (IsUbeFaceTexture(current, ubeMade, ube, ubeDefault)) return nullptr;
        // Never `current` itself: a UBE list entry or the UBE default would have counted as UBE above.
        return Counterpart(vanilla, ube, current, ubeDefault);
    }
    // The face texture set the vanilla head needs instead of `current`; nullopt: keep `current`. A UBE set takes its
    // counterpart in `vanilla` by its index in `ube`, else `vanillaDefault` (nullptr: clear, the engine's default).
    // Never `current` itself (a set in both lists, a vanilla default that is also the UBE default): polled each second,
    // that would rebuild the head each second.
    template <class T>
    std::optional<T*> VanillaFaceTexture(const T* current, bool ubeMade, std::span<T* const> ube,
                                         std::span<T* const> vanilla, const T* ubeDefault, T* vanillaDefault) {
        if (!IsUbeFaceTexture(current, ubeMade, ube, ubeDefault)) return std::nullopt;
        T* next = Counterpart(ube, vanilla, current, vanillaDefault);
        if (next == current) return std::nullopt;
        return next;
    }

    // RCS gives each UBE race an armor race (00UBE_NordRace -> NordRace) and checks addons against that race, so an
    // addon naming UBE races only (UBE's SOS addon) renders nothing. The races to add to such an addon: the vanilla
    // counterpart of each UBE race in `named` (the addon's race and additional races), once, unless the addon names it
    // already or `siblings` does (another addon of an armor holding this one: the vanilla variant for vanilla actors).
    template <class T>
    std::vector<T*> VanillaRacesFor(std::span<T* const> named, const std::function<T*(const T*)>& vanillaFor,
                                    std::span<T* const> siblings) {
        std::vector<T*> out;
        for (const T* race : named) {
            T* vanilla = race ? vanillaFor(race) : nullptr;
            if (!vanilla || std::ranges::find(named, vanilla) != named.end() ||
                std::ranges::find(siblings, vanilla) != siblings.end() || std::ranges::find(out, vanilla) != out.end())
                continue;
            out.push_back(vanilla);
        }
        return out;
    }
}
