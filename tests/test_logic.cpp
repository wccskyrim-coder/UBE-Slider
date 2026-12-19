#include "check.h"

#include "Logic.h"

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <string>

using namespace UBEComp::Logic;

TEST(UbeRaceEditorId_MapsSupportedAndVampire) {
    CHECK(UbeRaceEditorId("NordRace") == std::optional<std::string>("00UBE_NordRace"));
    CHECK(UbeRaceEditorId("DarkElfRaceVampire") == std::optional<std::string>("00UBE_DarkElfRaceVampire"));
    CHECK(!UbeRaceEditorId("KhajiitRace"));
    CHECK(!UbeRaceEditorId("WerewolfBeastRace"));
    CHECK(!UbeRaceEditorId("00UBE_NordRace"));
}

TEST(UbeRaceCandidates_IniThenNameThenMorphRace) {
    using V = std::vector<std::string>;
    // Vanilla rule; MorphRace is not consulted.
    CHECK(UbeRaceCandidates("NordRace", "", "", true) == V{"00UBE_NordRace"});
    // Custom race on a vanilla MorphRace.
    CHECK(UbeRaceCandidates("MyCustomRace", "NordRace", "", true) == V{"00UBE_NordRace"});
    // Vampire variant: the UBE vampire race first, the plain one as fallback.
    CHECK(UbeRaceCandidates("MyCustomRaceVampire", "NordRace", "", true) == V({"00UBE_NordRaceVampire", "00UBE_NordRace"}));
    CHECK(UbeRaceCandidates("MyCustomRaceVAMPIRE", "NordRaceVampire", "", true) == V{"00UBE_NordRaceVampire"});
    // No usable MorphRace.
    CHECK(UbeRaceCandidates("MyCustomRace", "DefaultRace", "", true).empty());
    CHECK(UbeRaceCandidates("MyCustomRace", "", "", true).empty());
    // The ini entry comes first; the rules stay as fallback for a target that does not exist.
    CHECK(UbeRaceCandidates("MyCustomRace", "NordRace", "00UBE_DarkElfRace", true) == V({"00UBE_DarkElfRace", "00UBE_NordRace"}));
    CHECK(UbeRaceCandidates("MyCustomRace", "DefaultRace", "00UBE_DarkElfRace", true) == V{"00UBE_DarkElfRace"});
    // NPC-only races (not playable, no vampire of a playable race) only through the ini.
    CHECK(UbeRaceCandidates("MyNpcRace", "NordRace", "", false).empty());
    CHECK(UbeRaceCandidates("MyNpcRace", "NordRace", "00UBE_NordRace", false) == V{"00UBE_NordRace"});
    CHECK(UbeRaceCandidates("NordRace", "", "", false) == V{"00UBE_NordRace"});
    // "none" excludes, also a vanilla race.
    CHECK(UbeRaceCandidates("MyCustomRace", "NordRace", "None", true).empty());
    CHECK(UbeRaceCandidates("NordRace", "", "none", true).empty());
}

TEST(NormalizeMeshPath_LowerBackslashNoPrefix) {
    CHECK(NormalizeMeshPath("Meshes/Armor/Iron/Cuirass_1.nif") == "armor\\iron\\cuirass_1.nif");
    CHECK(NormalizeMeshPath("armor\\iron\\cuirass_1.nif") == "armor\\iron\\cuirass_1.nif");
}

TEST(PickRedirect_HandMadeBeatsGenerated) {
    const std::string p = "armor\\iron\\cuirass_1.nif";
    auto both = [](const std::string&) { return true; };
    auto genOnly = [](const std::string& s) { return s.starts_with("!ubegen\\"); };
    auto none = [](const std::string&) { return false; };
    CHECK(PickRedirect(p, both) == Redirect::HandMade);
    CHECK(PickRedirect(p, genOnly) == Redirect::Generated);
    CHECK(PickRedirect(p, none) == Redirect::None);
    CHECK(PickRedirect("!ube\\armor\\x.nif", both) == Redirect::None);
    CHECK(PickRedirect("!ubegen\\armor\\x.nif", both) == Redirect::None);
}

TEST(EffectiveSlots_AddsSlot53OnlyWithBodySlot) {
    constexpr std::uint32_t k32 = 1u << 2, k53 = 1u << 23, k33 = 1u << 3;
    CHECK(EffectiveSlots(k32, true) == (k32 | k53));
    CHECK(EffectiveSlots(k32, false) == k32);
    CHECK(EffectiveSlots(k33, true) == k33);
}

TEST(Manifest_RoundTripAndStaleness) {
    std::vector<ManifestEntry> m{{"!ubegen\\armor\\a_1.nif", "armor\\a_1.nif", 100, 200, 1, true, 300, 400},
                                 {"!ubegen\\armor\\b_1.nif", "armor\\b_1.nif", 5, 6, 1, false}};
    const auto back = ParseManifest(FormatManifest(m));
    CHECK(back.size() == 2 && back[0].source == "armor\\a_1.nif" && back[0].ok && !back[1].ok);
    CHECK(back[0].materialSize == 300 && back[0].materialMtime == 400 && back[1].materialSize == 0);
    const auto now = [](std::uint64_t size, std::uint64_t mtime, std::uint32_t version, std::uint64_t matSize = 0,
                        std::uint64_t matMtime = 0) { return ManifestEntry{"", "", size, mtime, version, false, matSize, matMtime}; };
    CHECK(!NeedsConversion(&back[0], now(100, 200, 1, 300, 400)));  // unchanged
    CHECK(NeedsConversion(&back[0], now(101, 200, 1, 300, 400)));   // source changed
    CHECK(NeedsConversion(&back[0], now(100, 200, 2, 300, 400)));   // converter upgraded
    CHECK(NeedsConversion(&back[0], now(100, 200, 1, 300, 401)));   // game mesh repatched (PGPatcher)
    CHECK(NeedsConversion(&back[0], now(100, 200, 1)));             // game mesh gone
    CHECK(!NeedsConversion(&back[1], now(5, 6, 1)));      // failed, source unchanged: no retry loop
    CHECK(NeedsConversion(&back[1], now(5, 7, 1)));       // failed, source changed: retry
    CHECK(NeedsConversion(&back[1], now(5, 6, 2)));       // failed, converter upgraded: the new one may succeed
    CHECK(NeedsConversion(nullptr, now(1, 1, 1)));
    CHECK(ParseManifest("a\tb\t-5\t6\t1\tok\n").empty());  // negative numbers are malformed, not wrapped
    // Converter 16 and older: six fields, no game mesh.
    const auto old = ParseManifest("a\tb\t1\t2\t16\tok\n");
    CHECK(old.size() == 1 && old[0].converterVersion == 16 && old[0].materialSize == 0 && old[0].materialMtime == 0);
    CHECK(ParseManifest("a\tb\t1\t2\t16\tok\t3\n").empty());
    CHECK(ParseManifest("a\tb\t1\t2\t16\tok\t3\tx\n").empty());
}

TEST(StripPgDups_OnlyTheNumberedPrefix) {
    CHECK(StripPgDups("_pgpatcher_dups\\1\\armor\\x\\cuirass_1.nif") == "armor\\x\\cuirass_1.nif");
    CHECK(StripPgDups("_pgpatcher_dups\\12\\armor\\x.nif") == "armor\\x.nif");
    CHECK(StripPgDups("armor\\x\\cuirass_1.nif") == "armor\\x\\cuirass_1.nif");
    CHECK(StripPgDups("_pgpatcher_dups\\a\\armor\\x.nif") == "_pgpatcher_dups\\a\\armor\\x.nif");
    CHECK(StripPgDups("_pgpatcher_dups\\\\armor\\x.nif") == "_pgpatcher_dups\\\\armor\\x.nif");
    CHECK(StripPgDups("_pgpatcher_dups\\1") == "_pgpatcher_dups\\1");
    // A hand-made UBE mesh serves the copies; generated ones stay per copy.
    const std::string dup = "_pgpatcher_dups\\1\\armor\\x.nif";
    CHECK(PickRedirect(dup, [](const std::string& s) { return s == "!ube\\armor\\x.nif"; }) == Redirect::HandMade);
    CHECK(PickRedirect(dup, [&](const std::string& s) { return s == "!ubegen\\" + dup; }) == Redirect::Generated);
    CHECK(PickRedirect(dup, [](const std::string& s) { return s == "!ubegen\\armor\\x.nif"; }) == Redirect::None);
}

TEST(ProjectKey_MatchesGameMeshPaths) {
    CHECK(ProjectKey("meshes\\armor\\Sav'Har Life Hunter", "shlh_cuirass") == "armor\\sav'har life hunter\\shlh_cuirass");
    CHECK(ProjectKeyForMesh("armor\\sav'har life hunter\\shlh_cuirass_1.nif") == "armor\\sav'har life hunter\\shlh_cuirass");
    CHECK(ProjectKeyForMesh("armor\\x\\boots_0.nif") == "armor\\x\\boots");
    CHECK(ProjectKeyForMesh("armor\\x\\ring.nif") == "armor\\x\\ring");
    // Slider sets with a trailing separator in OutputPath (seen in real lists) still match the game path.
    CHECK(ProjectKey("meshes\\coco\\pandora\\", "necklace") == "coco\\pandora\\necklace");
    CHECK(ProjectKey("meshes/coco//pandora/", "necklace") == "coco\\pandora\\necklace");
    CHECK(NormalizeMeshPath("Meshes\\Coco\\\\Pandora\\necklace_1.nif") == "coco\\pandora\\necklace_1.nif");
}

TEST(IsZeroedBuild_Tolerance) {
    const std::vector<ubeconv::Vector3> base{{0, 0, 0}, {1, 1, 1}};
    CHECK(IsZeroedBuild({{0, 0, 0.01f}, {1, 1, 1}}, base, 0.05f));
    CHECK(!IsZeroedBuild({{0, 0, 0.5f}, {1, 1, 1}}, base, 0.05f));
    CHECK(!IsZeroedBuild({{0, 0, 0}}, base, 0.05f));  // different vertex count
}

TEST(IsHeadItem_HeadSlotsWithoutBody) {
    constexpr std::uint32_t k30 = 1u << 0, k31 = 1u << 1, k32 = 1u << 2, k35 = 1u << 5, k43 = 1u << 13;
    CHECK(IsHeadItem(k30 | k31));    // helmet
    CHECK(IsHeadItem(k43));          // ears
    CHECK(!IsHeadItem(k31 | k32));   // hooded robe: body item
    CHECK(!IsHeadItem(k35));         // amulet
}

TEST(Has3BAEvidence_ShapeNameVertexCountOrSlider) {
    CHECK(Has3BAEvidence({{"3BA_Vagina", 10}}, {}));
    CHECK(Has3BAEvidence({{"Body", 18436}}, {}));
    CHECK(Has3BAEvidence({{"Cuirass", 900}}, {"Breasts", "ClitSwell_v2"}));
    CHECK(!Has3BAEvidence({{"CBBE", 13554}}, {"Breasts", "MuscleBack_v2"}));
    CHECK(!Has3BAEvidence({}, {}));
}

TEST(PickProject_BuiltShapesThen3BAThenFirst) {
    const ProjectCandidate vanilla3ba{true, true, {"3BA", "Studded", "StuddedFur", "StuddedShoulder"}};
    const ProjectCandidate cbbe{true, false, {"CBBE", "Studded", "StuddedFur", "StuddedShoulder"}};
    const ProjectCandidate replacer{true, true, {"3BA", "Jacket", "Trousers", "Belt"}};
    // A replacer's 3BA project and 3BA Vanilla's build the same leather armor: the game mesh tells which was built.
    CHECK(PickProject({vanilla3ba, cbbe, replacer}, {"3BA", "jacket", "Trousers", "Belt"}) == std::optional<std::size_t>(2));
    CHECK(PickProject({vanilla3ba, cbbe, replacer}, {"3BA", "Studded", "StuddedFur", "StuddedShoulder"}) == std::optional<std::size_t>(0));
    // No loose game mesh: 3BA ones first, else the first.
    CHECK(PickProject({cbbe, replacer, vanilla3ba}, {}) == std::optional<std::size_t>(1));
    CHECK(PickProject({cbbe}, {}) == std::optional<std::size_t>(0));
    // Missing ShapeData never counts.
    CHECK(PickProject({ProjectCandidate{false, true, replacer.shapes}, vanilla3ba}, {"Jacket"}) == std::optional<std::size_t>(1));
    CHECK(!PickProject({ProjectCandidate{false, true, {}}}, {}).has_value());
}

TEST(MatchDavPatch_BothMovEncodingsAndTail) {
    const std::array<std::uint8_t, 0x17> xbyak{0x4C, 0x89, 0xEA, 0x48, 0x89, 0xE9, 0x48, 0xB8, 0x88, 0x77, 0x66, 0x55,
                                               0x44, 0x33, 0x22, 0x11, 0xFF, 0xD0, 0x90, 0x90, 0x90, 0x90, 0x90};
    CHECK(MatchDavPatch(xbyak) == std::optional<std::uintptr_t>(0x1122334455667788));
    auto other = xbyak;
    const std::array<std::uint8_t, 6> movs8B{0x49, 0x8B, 0xD5, 0x48, 0x8B, 0xCD};
    std::copy(movs8B.begin(), movs8B.end(), other.begin());
    CHECK(MatchDavPatch(other) == std::optional<std::uintptr_t>(0x1122334455667788));
    auto badTail = xbyak;
    badTail[0x16] = 0xCC;
    CHECK(!MatchDavPatch(badTail));
    auto badMov = xbyak;
    badMov[2] = 0xEB;
    CHECK(!MatchDavPatch(badMov));
    auto noTarget = xbyak;
    std::fill(noTarget.begin() + 8, noTarget.begin() + 16, std::uint8_t{0});
    CHECK(!MatchDavPatch(noTarget));
}

TEST(OriginalInitWornBytes_ReproducesEngineBytes) {
    // Engine notes §1, 1.7.104: 24736+0x2F0 at rva 0x3C4370, its call at +0x12 targets rva 0x27EAE0 (ID 17792).
    constexpr std::uintptr_t base = 0x140000000;
    const std::array<std::uint8_t, 0x17> expected{0x44, 0x8b, 0x49, 0x38, 0x41, 0x83, 0xe1, 0x01, 0x48, 0x8b, 0x91, 0x58,
                                                  0x01, 0x00, 0x00, 0x48, 0x8b, 0xcd, 0xe8, 0x59, 0xa7, 0xeb, 0xff};
    CHECK(OriginalInitWornBytes(base + 0x3C4370, base + 0x27EAE0) == std::optional(expected));
    CHECK(!OriginalInitWornBytes(base, base + 0x100000000ull));
}

TEST(MatchFaceDataSite_AcceptsEngineBytesOnly) {
    // Engine notes §4, 1.7.104: 24730+0x5A minus 0x13; the jz and call rel32 are wildcards.
    const std::array<std::uint8_t, 0x23> engine{0x4c, 0x8b, 0xb3, 0x58, 0x01, 0x00, 0x00, 0x4d, 0x85, 0xf6, 0x0f, 0x84,
                                                0x34, 0x01, 0x00, 0x00, 0x48, 0x8b, 0xcb, 0xe8, 0x91, 0xc4, 0xfe, 0xff,
                                                0x48, 0x63, 0xc8, 0x4d, 0x8b, 0xb4, 0xce, 0xa8, 0x04, 0x00, 0x00};
    CHECK(MatchFaceDataSite(engine));
    auto otherRel = engine;
    otherRel[0x14] = 0x00;
    CHECK(MatchFaceDataSite(otherRel));
    auto patched = engine;  // RaceSwapper's patch: call; mov r14,rax; nop
    patched[0x18] = 0x49;
    patched[0x19] = 0x89;
    patched[0x1A] = 0xC6;
    CHECK(!MatchFaceDataSite(patched));
    auto otherReg = engine;  // mov rcx,rsi: the callee would not get the NPC
    otherReg[0x12] = 0xCE;
    CHECK(!MatchFaceDataSite(otherReg));
}

TEST(PlanTintMoves_ByIndexSkinToneKeepsAlpha) {
    using enum TintType;
    const std::array<TintAssetRef, 4> from{{{24, kLips}, {26, kSkinTone}, {54, kDirt}, {1214, kPaint}}};
    const std::array<TintAssetRef, 5> to{{{26, kSkinTone}, {24, kLips}, {1214, kPaint}, {1214, kPaint}, {99, kNone}}};
    const std::array<TintMaskRef, 6> masks{
        {{0, kLips, 1.0f}, {1, kSkinTone, 1.0f}, {2, kDirt, 0.5f}, {3, kPaint, 0.0f}, {std::nullopt, kNone, 0.0f}, {9, kNone, 0.0f}}};
    const auto p = PlanTintMoves(masks, from, to, true);
    CHECK(p.size() == masks.size());
    CHECK(p[0].to == std::optional<std::size_t>(1) && p[0].clear);
    CHECK(p[1].to == std::optional<std::size_t>(0) && !p[1].clear);  // skin tone keeps colour and alpha
    CHECK(!p[2].to && p[2].clear);                                    // no counterpart: pointer stays, layer empty
    CHECK(!p[3].to && p[3].clear);                                    // index twice in the target: ambiguous
    CHECK(!p[4].to && !p[4].clear);                                   // not from the old race: untouched
    CHECK(!p[5].to && !p[5].clear);                                   // slot out of range: untouched
    const auto load = PlanTintMoves(masks, from, to, false);
    CHECK(load[0].to == std::optional<std::size_t>(1) && !load[0].clear);
    CHECK(!load[2].to && !load[2].clear);
}

TEST(TintSlot_FindsOnlyAssetsOfTheGivenRace) {
    // Stand-ins for the TintAsset::file addresses of a vanilla and a UBE race.
    const std::array<int, 3> vanillaFiles{};
    const std::array<int, 2> ubeFiles{};
    const std::array<const void*, 3> vanilla{&vanillaFiles[0], &vanillaFiles[1], &vanillaFiles[2]};
    CHECK(TintSlot(&vanillaFiles[2], vanilla) == std::optional<std::size_t>(2));
    CHECK(TintSlot(&vanillaFiles[0], vanilla) == std::optional<std::size_t>(0));
    CHECK(!TintSlot(&ubeFiles[0], vanilla));  // a mask on a UBE asset is never a vanilla slot
    CHECK(!TintSlot(&ubeFiles[1], vanilla));
    CHECK(!TintSlot(nullptr, vanilla));
    CHECK(!TintSlot(&vanillaFiles[0], std::span<const void* const>{}));
}

TEST(PlanTintMoves_SecondPassIsNoOp) {
    // The remap after RaceMenu closes runs on top of the load remap: masks already on UBE assets stay.
    using enum TintType;
    const std::array<TintAssetRef, 4> from{{{24, kLips}, {26, kSkinTone}, {54, kDirt}, {70, kNone}}};
    const std::array<TintAssetRef, 3> to{{{26, kSkinTone}, {24, kLips}, {70, kNone}}};
    const std::array<int, 4> fromFiles{};
    const std::array<int, 3> toFiles{};
    const std::array<const void*, 4> fromTextures{&fromFiles[0], &fromFiles[1], &fromFiles[2], &fromFiles[3]};
    const std::array<const void*, 3> toTextures{&toFiles[0], &toFiles[1], &toFiles[2]};
    const int foreignFile = 0;
    // Each mask's texture pointer, as MoveMasks reads and writes it.
    std::array<const void*, 5> pointers{fromTextures[0], fromTextures[1], fromTextures[2], fromTextures[3], &foreignFile};
    const std::array<float, 5> alphas{1.0f, 1.0f, 0.0f, 0.0f, 0.0f};
    const std::array<TintType, 5> types{kLips, kSkinTone, kDirt, kNone, kNone};
    const auto refs = [&] {
        std::array<TintMaskRef, 5> out;
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = {TintSlot(pointers[i], fromTextures), types[i], alphas[i]};
        return out;
    };
    const auto masks = refs();
    const auto first = PlanTintMoves(masks, from, to, false);
    CHECK(first[0].to && first[1].to && !first[2].to && first[3].to && !first[4].to);
    for (std::size_t i = 0; i < pointers.size(); ++i) {
        if (first[i].to) pointers[i] = toTextures[*first[i].to];
    }
    const auto again = refs();  // moved masks point at UBE assets, which are no vanilla slot
    CHECK(!again[0].slot && !again[1].slot && again[2].slot == std::optional<std::size_t>(2) && !again[3].slot);
    const auto second = PlanTintMoves(again, from, to, false);
    CHECK(second.size() == masks.size());
    CHECK(std::ranges::all_of(second, [](const TintMove& m) { return !m.to && !m.clear; }));
}

namespace {
    // 00UBE_*Race female tint assets in UBE_AllRace.esp (all UBE races share this Nord layout), in record order.
    std::vector<TintAssetRef> UbeTintLayout() {
        using enum TintType;
        std::vector<TintAssetRef> v{{24, kSkinTone}, {26, kUpperEyeSocket}, {27, kLowerEyeSocket}, {28, kCheeks},
                                    {29, kLowerCheeks}, {30, kLaughLines}, {31, kLips}, {32, kNose},
                                    {33, kForehead}, {34, kChin}, {35, kNeck}};
        for (const std::uint16_t i : {44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 55, 56, 57, 58, 59, 70, 73, 74}) v.push_back({i, kPaint});
        v.push_back({36, kEyeliner});
        for (std::uint16_t i = 1140; i <= 1142; ++i) v.push_back({i, kPaint});
        for (std::uint16_t i = 1214; i <= 1219; ++i) v.push_back({i, kDirt});
        for (std::uint16_t i = 1220; i <= 1238; ++i) v.push_back({i, kPaint});
        for (std::uint16_t i = 1196; i <= 1245; ++i) v.push_back({i, kPaint});
        return v;
    }

    // One mask per asset of `from`, ordinary layers visible, the rest at alpha 0.
    std::vector<TintMaskRef> MasksOn(const std::vector<TintAssetRef>& from) {
        std::vector<TintMaskRef> out;
        for (std::size_t k = 0; k < from.size(); ++k) {
            const auto t = from[k].type;
            const bool layer = t != TintType::kPaint && t != TintType::kDirt && t != TintType::kNone;
            out.push_back({k, t, layer ? 0.5f : 0.0f});
        }
        return out;
    }

    // TINI of the target asset the mask at `index` in `from` moves to; nullopt: it stays.
    std::optional<std::uint16_t> MovesTo(const std::vector<TintAssetRef>& from, const std::vector<TintAssetRef>& to,
                                         const std::vector<TintMove>& plan, std::uint16_t index) {
        for (std::size_t k = 0; k < from.size(); ++k) {
            if (from[k].index == index) return plan[k].to ? std::optional(to[*plan[k].to].index) : std::nullopt;
        }
        return std::nullopt;
    }
}

TEST(PlanTintMoves_BretonLayoutMatchesByType) {
    // BretonRace female tint assets (Realistic Natural Skin Tones.esp): ordinary layers 16-27 against UBE 24-36.
    using enum TintType;
    std::vector<TintAssetRef> breton{{16, kSkinTone}, {17, kUpperEyeSocket}, {18, kLowerEyeSocket}, {19, kCheeks},
                                     {20, kLowerCheeks}, {22, kLaughLines}, {23, kLips}, {24, kNose},
                                     {25, kForehead}, {26, kChin}, {27, kNeck}};
    for (const std::uint16_t i : {40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 51, 52, 53, 54, 55}) breton.push_back({i, kPaint});
    for (const std::uint16_t i : {69, 70, 71, 72, 74}) breton.push_back({i, kNone});
    breton.push_back({21, kEyeliner});
    for (const std::uint16_t i : {50, 56, 57}) breton.push_back({i, kDirt});
    const auto ube = UbeTintLayout();
    const auto masks = MasksOn(breton);
    const auto plan = PlanTintMoves(masks, breton, ube, false);
    const auto to = [&](std::uint16_t index) { return MovesTo(breton, ube, plan, index); };
    CHECK(to(23) == std::optional<std::uint16_t>(31));  // lips
    CHECK(to(24) == std::optional<std::uint16_t>(32));  // nose
    CHECK(to(26) == std::optional<std::uint16_t>(34));  // chin, by index the COR upper eye socket (26)
    CHECK(to(27) == std::optional<std::uint16_t>(35));  // neck
    CHECK(to(16) == std::optional<std::uint16_t>(24));  // skin tone
    CHECK(to(17) == std::optional<std::uint16_t>(26) && to(18) == std::optional<std::uint16_t>(27));
    CHECK(to(19) == std::optional<std::uint16_t>(28) && to(20) == std::optional<std::uint16_t>(29));
    CHECK(to(22) == std::optional<std::uint16_t>(30) && to(25) == std::optional<std::uint16_t>(33));
    CHECK(to(21) == std::optional<std::uint16_t>(36));  // eyeliner
    // Paint, Dirt and none keep index plus type.
    CHECK(to(44) == std::optional<std::uint16_t>(44) && !to(40) && !to(54));
    CHECK(!to(70) && plan[std::ranges::find(breton, std::uint16_t{70}, &TintAssetRef::index) - breton.begin()].kept ==
                         TintKeep::kOtherType);
    CHECK(!to(50) && !to(56) && !to(57));  // Breton dirt sits on UBE paint indices
    CHECK(std::ranges::none_of(plan, [](const TintMove& m) { return m.clear; }));
}

TEST(PlanTintMoves_ImperialLayoutMatchesByType) {
    // ImperialRace female tint assets (Realistic Natural Skin Tones.esp). By index alone the lips (34) went onto
    // the COR chin.
    using enum TintType;
    std::vector<TintAssetRef> imperial{{13, kSkinTone}, {26, kUpperEyeSocket}, {27, kLowerEyeSocket}, {35, kCheeks},
                                       {36, kLowerCheeks}, {28, kLaughLines}, {34, kLips}, {29, kNose},
                                       {30, kForehead}, {31, kChin}, {32, kNeck}};
    for (const std::uint16_t i : {37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 48, 49, 50, 51, 52}) imperial.push_back({i, kPaint});
    imperial.push_back({33, kEyeliner});
    for (const std::uint16_t i : {47, 59, 60}) imperial.push_back({i, kDirt});
    const auto ube = UbeTintLayout();
    const auto plan = PlanTintMoves(MasksOn(imperial), imperial, ube, true);
    const auto to = [&](std::uint16_t index) { return MovesTo(imperial, ube, plan, index); };
    CHECK(to(34) == std::optional<std::uint16_t>(31));  // lips
    CHECK(to(13) == std::optional<std::uint16_t>(24));  // skin tone
    CHECK(to(26) == std::optional<std::uint16_t>(26) && to(27) == std::optional<std::uint16_t>(27));
    CHECK(to(35) == std::optional<std::uint16_t>(28) && to(36) == std::optional<std::uint16_t>(29));
    CHECK(to(28) == std::optional<std::uint16_t>(30) && to(29) == std::optional<std::uint16_t>(32));
    CHECK(to(30) == std::optional<std::uint16_t>(33) && to(31) == std::optional<std::uint16_t>(34));
    CHECK(to(32) == std::optional<std::uint16_t>(35) && to(33) == std::optional<std::uint16_t>(36));
    CHECK(to(44) == std::optional<std::uint16_t>(44) && !to(37) && !to(47) && !to(59) && !to(60));
    // Toggle: only the skin tone keeps its alpha.
    for (std::size_t k = 0; k < imperial.size(); ++k) CHECK(plan[k].clear == (imperial[k].type != kSkinTone));
}

TEST(PlanTintMoves_NordLayoutUnchanged) {
    // NordRace female tint assets: every ordinary layer keeps its index, as before.
    using enum TintType;
    const auto ube = UbeTintLayout();
    std::vector<TintAssetRef> nord(ube.begin(), ube.begin() + 30);
    for (auto& a : nord) {
        if (a.index == 70 || a.index == 73 || a.index == 74) a.type = kNone;  // tattoos without a mask type
    }
    for (const std::uint16_t i : {54, 65, 66}) nord.push_back({i, kDirt});
    const auto plan = PlanTintMoves(MasksOn(nord), nord, ube, false);
    for (std::size_t k = 0; k < nord.size(); ++k) {
        const auto t = nord[k].type;
        if (t == kNone || t == kDirt) {
            CHECK(!plan[k].to);
        } else {
            CHECK(plan[k].to && ube[*plan[k].to].index == nord[k].index && ube[*plan[k].to].type == t);
        }
    }
}

TEST(PlanTintMoves_SingleTypeTiebreakByIndex) {
    using enum TintType;
    const std::array<TintAssetRef, 1> from{{{30, kLips}}};
    const std::array<TintMaskRef, 1> masks{{{0, kLips, 1.0f}}};
    const std::array<TintAssetRef, 3> twoLips{{{31, kLips}, {30, kLips}, {30, kChin}}};
    CHECK(PlanTintMoves(masks, from, twoLips, false)[0].to == std::optional<std::size_t>(1));
    const std::array<TintAssetRef, 2> noIndex{{{31, kLips}, {32, kLips}}};
    const auto p = PlanTintMoves(masks, from, noIndex, false);
    CHECK(!p[0].to && p[0].kept == TintKeep::kNoCounterpart);
    const std::array<TintAssetRef, 1> none{{{30, kChin}}};
    CHECK(!PlanTintMoves(masks, from, none, false)[0].to);
}

TEST(PlanTintMoves_TypeMismatchDoesNotMove) {
    // Run 12: vanilla 70 (BothiahTattoo_01, no mask type) against COR 70 (Warpaint_Female_16, Paint).
    using enum TintType;
    const std::array<TintAssetRef, 1> from{{{70, kNone}}};
    const std::array<TintAssetRef, 1> to{{{70, kPaint}}};
    const std::array<TintMaskRef, 1> masks{{{0, kNone, 0.0f}}};
    const auto load = PlanTintMoves(masks, from, to, false);
    CHECK(!load[0].to && !load[0].clear && load[0].kept == TintKeep::kOtherType);
    const auto toggle = PlanTintMoves(masks, from, to, true);
    CHECK(!toggle[0].to && toggle[0].clear);
}

TEST(PlanTintMoves_VisiblePaintKeepsDesign) {
    // The same index holds another design in the UBE race (FemaleHeadWarPaint_01 -> Warpaint_Female_01).
    using enum TintType;
    const std::array<TintAssetRef, 3> from{{{44, kPaint}, {73, kNone}, {26, kSkinTone}}};
    const std::array<TintAssetRef, 3> to{{{26, kSkinTone}, {44, kPaint}, {73, kNone}}};
    const std::array<TintMaskRef, 3> masks{{{0, kPaint, 0.8f}, {1, kNone, 0.5f}, {2, kSkinTone, 1.0f}}};
    const auto load = PlanTintMoves(masks, from, to, false);  // load: the visible design keeps its pointer
    CHECK(!load[0].to && !load[0].clear && load[0].kept == TintKeep::kVisibleDesign);
    CHECK(!load[1].to && !load[1].clear && load[1].kept == TintKeep::kVisibleDesign);
    CHECK(load[2].to == std::optional<std::size_t>(0) && !load[2].clear);  // a visible skin tone moves
    const auto toggle = PlanTintMoves(masks, from, to, true);  // toggle: cleared instead
    CHECK(!toggle[0].to && toggle[0].clear);
    CHECK(!toggle[1].to && toggle[1].clear);
    CHECK(toggle[2].to == std::optional<std::size_t>(0) && !toggle[2].clear);
}

TEST(PlanTintMoves_InvisiblePaintMoves) {
    using enum TintType;
    const std::array<TintAssetRef, 2> from{{{44, kPaint}, {73, kNone}}};
    const std::array<TintAssetRef, 2> to{{{73, kNone}, {44, kPaint}}};
    const std::array<TintMaskRef, 2> masks{{{0, kPaint, 0.0f}, {1, kNone, 0.0f}}};
    const auto load = PlanTintMoves(masks, from, to, false);
    CHECK(load[0].to == std::optional<std::size_t>(1) && !load[0].clear && load[0].kept == TintKeep::kNone);
    CHECK(load[1].to == std::optional<std::size_t>(0) && !load[1].clear);
    const auto toggle = PlanTintMoves(masks, from, to, true);
    CHECK(toggle[0].to == std::optional<std::size_t>(1) && toggle[0].clear);
}

TEST(RewrittenAssets_FlagsChangedPathsOnly) {
    using V = std::vector<std::size_t>;
    const std::array<std::string_view, 4> recorded{"Actors\\Character\\Character Assets\\TintMasks\\FemaleHeadDirt_01.dds",
                                                   "actors\\character\\a.dds", "!COR\\Warpaints\\Warpaint_Female_17.dds", ""};
    // Case and slash differences name the same file.
    const std::array<std::string_view, 4> same{"actors/character/character assets/tintmasks/femaleheaddirt_01.dds",
                                               "ACTORS\\CHARACTER\\A.DDS", "!cor/warpaints/warpaint_female_17.dds", ""};
    CHECK(RewrittenAssets(recorded, same).empty());
    // RaceMenu's LoadTints wrote a vanilla path through a mask into the UBE asset; an empty path got one.
    const std::array<std::string_view, 4> rewritten{"actors\\character\\character assets\\tintmasks\\femaleheaddirt_01.dds",
                                                    "actors\\character\\a.dds",
                                                    "Actors\\Character\\Character Assets\\TintMasks\\BlackBloodTattoo_02.dds",
                                                    "x.dds"};
    CHECK(RewrittenAssets(recorded, rewritten) == V({2, 3}));
    // A prefix of the path is a different path.
    const std::array<std::string_view, 1> prefix{"actors\\character\\a"};
    CHECK(RewrittenAssets(std::span(recorded).subspan(1, 1), prefix) == V{0});
    // Unequal lengths: only the common prefix is compared.
    const std::array<std::string_view, 2> shortLive{"x", "actors/character/a.dds"};
    CHECK(RewrittenAssets(recorded, shortLive) == V{0});
    CHECK(RewrittenAssets(std::span(recorded).first(1), rewritten).empty());
    CHECK(RewrittenAssets(std::span<const std::string_view>{}, rewritten).empty());
}

TEST(PrivateTextures_SameListAndIndexReuseTheSlot) {
    PrivateTextures pool;
    int a = 0, b = 0, c = 0, origin1 = 0, origin2 = 0;
    CHECK(!pool.Slot(0, 3));
    CHECK(pool.Add(0, 3, &a, &origin1));
    CHECK(pool.Slot(0, 3) == &a);
    CHECK(!pool.Add(0, 3, &b, &origin2));  // made once: the engine or RaceMenu may still hold `a`
    CHECK(pool.Slot(0, 3) == &a && pool.Resolve(&a) == &origin1);
    CHECK(!pool.Slot(1, 3) && !pool.Slot(0, 4));
    CHECK(!pool.Add(1, 3, &a, &origin2));  // a private texture belongs to one slot
    CHECK(pool.Add(1, 3, &b, &origin2) && pool.Slot(1, 3) == &b && pool.Slot(0, 3) == &a);
    CHECK(!pool.Add(0, 5, nullptr, &origin1));
    CHECK(pool.Add(0, 5, &c, &origin1));  // two slots may share an origin
    CHECK(pool.Size() == 3);
}

TEST(PrivateTextures_ResolveLeavesUnknownPointersUnchanged) {
    PrivateTextures pool;
    int priv = 0, origin = 0, other = 0, unknown = 0;
    CHECK(pool.Resolve(&unknown) == &unknown);
    CHECK(pool.Resolve(nullptr) == nullptr);
    CHECK(pool.Add(2, 7, &priv, &origin));
    CHECK(pool.Resolve(&priv) == &origin);
    CHECK(pool.Resolve(&origin) == &origin);  // the race asset itself is no private texture
    CHECK(pool.Resolve(&unknown) == &unknown);
    CHECK(pool.IsPrivate(&priv) && !pool.IsPrivate(&origin) && !pool.IsPrivate(nullptr));
    CHECK(pool.SetOrigin(&priv, &other) && pool.Resolve(&priv) == &other);
    CHECK(!pool.SetOrigin(&unknown, &other) && pool.Resolve(&unknown) == &unknown);
}

namespace {
    // Stand-in for the TintSwap side of T4: textures are ints, their paths live in a map keyed by address.
    struct TintWorld {
        std::array<int, 3> vanilla{};  // TintAsset::file of the vanilla race
        std::array<int, 3> ube{};      // ... and of the UBE race
        std::deque<int> privates;      // stable addresses, never freed
        std::map<const void*, std::string> paths;
        PrivateTextures pool;
        int made = 0;

        TintWorld() {
            for (std::size_t k = 0; k < vanilla.size(); ++k) {
                paths[&vanilla[k]] = "vanilla" + std::to_string(k) + ".dds";
                paths[&ube[k]] = "ube" + std::to_string(k) + ".dds";
            }
        }
        std::vector<const void*> VanillaFiles() const { return {&vanilla[0], &vanilla[1], &vanilla[2]}; }
        std::vector<const void*> UbeFiles() const { return {&ube[0], &ube[1], &ube[2]}; }
        PrivatizeCounts Run(std::size_t list, std::span<const void*> textures) {
            auto assets = VanillaFiles();
            for (const auto* f : UbeFiles()) assets.push_back(f);
            return Privatize(
                pool, list, textures, assets,
                [&](const void*) -> const void* {
                    ++made;
                    return &privates.emplace_back();
                },
                [&](const void* slot, const void* origin) { paths[slot] = paths[origin]; });
        }
    };
}

TEST(Privatize_AdoptsRaceAssetsLeavesNullAndForeign) {
    TintWorld w;
    const int foreign = 0;
    std::array<const void*, 4> textures{&w.vanilla[0], &w.ube[1], nullptr, &foreign};
    const auto first = w.Run(0, textures);
    CHECK(first.adopted == 2 && first.created == 2 && first.kept == 0 && first.failed == 0 && w.made == 2);
    CHECK(textures[0] == w.pool.Slot(0, 0) && textures[1] == w.pool.Slot(0, 1));
    CHECK(w.pool.Resolve(textures[0]) == &w.vanilla[0] && w.pool.Resolve(textures[1]) == &w.ube[1]);
    CHECK(w.paths[textures[0]] == "vanilla0.dds" && w.paths[textures[1]] == "ube1.dds");
    CHECK(textures[2] == nullptr && textures[3] == &foreign);
    const auto again = w.Run(0, textures);  // a second pass changes nothing
    CHECK(again.adopted == 0 && again.kept == 2 && again.created == 0 && w.made == 2);
    CHECK(textures[0] == w.pool.Slot(0, 0) && textures[1] == w.pool.Slot(0, 1));
    // Another list gets its own slots.
    std::array<const void*, 1> overlay{&w.vanilla[0]};
    CHECK(w.Run(1, overlay).created == 1 && overlay[0] == w.pool.Slot(1, 0) && overlay[0] != textures[0]);
}

TEST(Privatize_UnmovedMaskKeepsRaceMenuMakeup) {
    TintWorld w;
    std::array<const void*, 2> textures{&w.ube[0], &w.ube[1]};
    w.Run(0, textures);
    // RaceMenu's LoadTints writes its saved path through the mask: into the private texture, not the race asset.
    w.paths[textures[1]] = "makeup\\lips_03.dds";
    const auto again = w.Run(0, textures);
    CHECK(again.kept == 2 && again.adopted == 0);
    CHECK(w.paths[textures[1]] == "makeup\\lips_03.dds");
    CHECK(w.paths[&w.ube[1]] == "ube1.dds");
    CHECK(w.pool.Resolve(textures[1]) == &w.ube[1]);
}

TEST(Privatize_MovedMaskTakesTheNewOriginsPath) {
    TintWorld w;
    std::array<const void*, 1> textures{&w.vanilla[2]};
    w.Run(0, textures);
    const auto* slot = textures[0];
    w.paths[slot] = "makeup\\vanilla_paint.dds";
    // MoveMasks finds the origin's slot and points the mask at the new race asset.
    CHECK(TintSlot(w.pool.Resolve(textures[0]), w.VanillaFiles()) == std::optional<std::size_t>(2));
    textures[0] = &w.ube[2];
    const auto moved = w.Run(0, textures);
    CHECK(moved.adopted == 1 && moved.created == 0 && w.made == 1);  // the slot is reused
    CHECK(textures[0] == slot);
    CHECK(w.paths[slot] == "ube2.dds");
    CHECK(w.pool.Resolve(slot) == &w.ube[2]);
}

TEST(Privatize_PlanOnResolvedSlotsMovesPrivateMasksOnToggle) {
    using enum TintType;
    TintWorld w;
    const std::array<TintAssetRef, 3> vanillaKeys{{{23, kLips}, {16, kSkinTone}, {26, kChin}}};
    const std::array<TintAssetRef, 3> ubeKeys{{{24, kSkinTone}, {31, kLips}, {34, kChin}}};
    std::array<const void*, 3> textures{&w.vanilla[0], &w.vanilla[1], &w.vanilla[2]};
    w.Run(0, textures);
    const auto refs = [&](bool resolve, const std::vector<const void*>& files) {
        std::array<TintMaskRef, 3> out;
        const std::array<TintType, 3> types{kLips, kSkinTone, kChin};
        for (std::size_t i = 0; i < out.size(); ++i) {
            out[i] = {TintSlot(resolve ? w.pool.Resolve(textures[i]) : textures[i], files), types[i], 0.5f};
        }
        return out;
    };
    // Unresolved, a privatized mask is "not from" its race and would never move.
    const auto raw = refs(false, w.VanillaFiles());
    CHECK(std::ranges::none_of(raw, [](const TintMaskRef& r) { return r.slot.has_value(); }));
    // UBE toggle on: vanilla -> UBE, every layer but the skin tone emptied.
    const auto on = PlanTintMoves(refs(true, w.VanillaFiles()), vanillaKeys, ubeKeys, true);
    CHECK(on[0].to == std::optional<std::size_t>(1) && on[0].clear);
    CHECK(on[1].to == std::optional<std::size_t>(0) && !on[1].clear);
    CHECK(on[2].to == std::optional<std::size_t>(2) && on[2].clear);
    const auto ubeFiles = w.UbeFiles();
    for (std::size_t i = 0; i < textures.size(); ++i) textures[i] = ubeFiles[*on[i].to];
    w.Run(0, textures);
    CHECK(w.pool.Resolve(textures[0]) == &w.ube[1] && w.pool.Resolve(textures[1]) == &w.ube[0]);
    CHECK(w.pool.IsPrivate(textures[0]) && w.paths[textures[0]] == "ube1.dds");
    // And back off: UBE -> vanilla on the new origins.
    const auto off = PlanTintMoves(refs(true, ubeFiles), ubeKeys, vanillaKeys, true);
    CHECK(off[0].to == std::optional<std::size_t>(0) && off[1].to == std::optional<std::size_t>(1) &&
          off[2].to == std::optional<std::size_t>(2));
}

TEST(SaveWindow_OriginsDuringTheSaveThenTheSamePrivateTextures) {
    TintWorld w;
    const int foreign = 0;
    std::array<const void*, 4> textures{&w.ube[0], &w.ube[1], &foreign, nullptr};
    w.Run(0, textures);
    const std::array<const void*, 4> privates{textures[0], textures[1], textures[2], textures[3]};
    w.paths[textures[0]] = "makeup\\blush.dds";
    const auto saved = OriginsForSave(w.pool, textures);
    CHECK(saved.size() == textures.size());
    CHECK(saved[0] == privates[0] && saved[1] == privates[1] && saved[2] == nullptr && saved[3] == nullptr);
    CHECK(textures[0] == &w.ube[0] && textures[1] == &w.ube[1] && textures[2] == &foreign && textures[3] == nullptr);
    // Something put mask 1 on another asset in between: it stays there.
    textures[1] = &w.ube[2];
    CHECK(PrivateAfterSave(w.pool, textures, saved) == 1);
    CHECK(textures[0] == privates[0] && textures[1] == &w.ube[2] && textures[2] == &foreign && textures[3] == nullptr);
    CHECK(w.paths[textures[0]] == "makeup\\blush.dds");  // the makeup survives the window
    CHECK(w.pool.Resolve(textures[0]) == &w.ube[0]);
    // A shorter list after the save: only the common positions.
    std::array<const void*, 1> shorter{&w.ube[0]};
    CHECK(PrivateAfterSave(w.pool, shorter, saved) == 1 && shorter[0] == privates[0]);
}

TEST(SaveWindow_SecondSaveKeepsTheOpenWindow) {
    TintWorld w;
    std::array<const void*, 2> base{&w.ube[0], &w.ube[1]};
    std::array<const void*, 1> overlay{&w.ube[2]};
    w.Run(0, base);
    w.Run(1, overlay);
    const std::array<const void*, 3> privates{base[0], base[1], overlay[0]};
    std::vector<std::vector<const void*>> lists{{base.begin(), base.end()}, {overlay.begin(), overlay.end()}};
    SaveWindow window;
    CHECK(!window.IsOpen());
    const auto first = window.Begin(w.pool, lists);
    CHECK(first.state == SaveWindow::Begun::kOpened && first.onOrigin == 3 && window.IsOpen());
    CHECK(lists[0][0] == &w.ube[0] && lists[0][1] == &w.ube[1] && lists[1][0] == &w.ube[2]);
    // A second save before the after-save task: the saved private textures must not be forgotten.
    const auto second = window.Begin(w.pool, lists);
    CHECK(second.state == SaveWindow::Begun::kAlreadyOpen && second.onOrigin == 0 && window.IsOpen());
    CHECK(lists[0][0] == &w.ube[0] && lists[1][0] == &w.ube[2]);
    CHECK(window.Close(w.pool, lists) == 3 && !window.IsOpen());
    CHECK(lists[0][0] == privates[0] && lists[0][1] == privates[1] && lists[1][0] == privates[2]);
    // The task of the second save finds the window closed.
    CHECK(window.Close(w.pool, lists) == 0 && lists[0][0] == privates[0]);
}

TEST(SaveWindow_NothingPrivateOpensNoWindow) {
    TintWorld w;
    std::vector<std::vector<const void*>> lists{{&w.ube[0], nullptr}};
    SaveWindow window;
    const auto begun = window.Begin(w.pool, lists);
    CHECK(begun.state == SaveWindow::Begun::kNothingPrivate && begun.onOrigin == 0 && !window.IsOpen());
    CHECK(lists[0][0] == &w.ube[0]);
    CHECK(window.Close(w.pool, lists) == 0);
}

TEST(SaveWindow_PrivatizeInsideTheWindowKeepsTheMakeup) {
    TintWorld w;
    std::array<const void*, 1> textures{&w.ube[1]};
    w.Run(0, textures);
    const auto* slot = textures[0];
    w.paths[slot] = "makeup\\lips_03.dds";
    std::vector<std::vector<const void*>> lists{{textures[0]}};
    SaveWindow window;
    CHECK(window.Begin(w.pool, lists).state == SaveWindow::Begun::kOpened);
    // A toggle or race change runs before the after-save task: the window is closed first, then privatized.
    CHECK(window.Close(w.pool, lists) == 1);
    const auto pass = w.Run(0, lists[0]);
    CHECK(pass.kept == 1 && pass.adopted == 0);
    CHECK(lists[0][0] == slot && w.paths[slot] == "makeup\\lips_03.dds");
    // Without closing, the pass would adopt the origin's data-load path.
    TintWorld v;
    std::array<const void*, 1> t2{&v.ube[1]};
    v.Run(0, t2);
    v.paths[t2[0]] = "makeup\\lips_03.dds";
    std::vector<std::vector<const void*>> l2{{t2[0]}};
    SaveWindow open;
    open.Begin(v.pool, l2);
    v.Run(0, l2[0]);
    CHECK(v.paths[l2[0][0]] == "ube1.dds");
    // Drop: a load in between, the task leaves the new masks alone.
    SaveWindow dropped;
    std::vector<std::vector<const void*>> l3{{lists[0][0]}};
    CHECK(dropped.Begin(w.pool, l3).state == SaveWindow::Begun::kOpened);
    dropped.Drop();
    CHECK(!dropped.IsOpen() && dropped.Close(w.pool, l3) == 0 && l3[0][0] == &w.ube[1]);
}

TEST(Privatize_MaskOnAnotherSlotsTextureIsKept) {
    // Deviation 3: the overlay list shares masks with the base list or holds copies of them.
    TintWorld w;
    std::array<const void*, 1> base{&w.vanilla[0]};
    w.Run(0, base);
    std::array<const void*, 1> overlay{base[0]};
    const auto pass = w.Run(1, overlay);
    CHECK(pass.kept == 1 && pass.adopted == 0 && pass.created == 0);
    CHECK(overlay[0] == w.pool.Slot(0, 0) && !w.pool.Slot(1, 0));
    // Within one list too: the pointer stays, no slot of its own.
    std::array<const void*, 2> same{&w.ube[0], nullptr};
    w.Run(2, same);
    same[1] = same[0];
    CHECK(w.Run(2, same).kept == 2 && same[1] == w.pool.Slot(2, 0) && !w.pool.Slot(2, 1));
}

TEST(AssetsToRestore_ExactlyTheRewrittenAssets) {
    using R = std::vector<AssetRestore>;
    const std::array<std::string_view, 5> recorded{"tintmasks\\lips.dds", "!COR\\Warpaints\\Warpaint_Female_04.dds",
                                                   "c.dds", "", "d.dds"};
    const std::array<std::string_view, 5> live{"TintMasks/Lips.dds", "makeup\\lips_03.dds", "c.dds", "x.dds", "d.dds"};
    const auto restore = AssetsToRestore(recorded, live);
    CHECK((restore == R{{1, "!COR\\Warpaints\\Warpaint_Female_04.dds"}, {3, ""}}));
    std::vector<std::size_t> positions;
    for (const auto& r : restore) positions.push_back(r.pos);
    CHECK(positions == RewrittenAssets(recorded, live));
    CHECK(AssetsToRestore(recorded, recorded).empty());
    CHECK((AssetsToRestore(recorded, std::span(live).first(2)) == R{{1, "!COR\\Warpaints\\Warpaint_Female_04.dds"}}));
}

TEST(MenuSwapFits_EveryTintListCoversTheUbeAssets) {
    // Crash 2026-11-06: tint list built for DaedraSeducerRace (33) against 00UBE_NordRace (108 assets).
    const std::array<std::size_t, 1> vanillaBuilt{33};
    CHECK(!MenuSwapFits(vanillaBuilt, 108));
    const std::array<std::size_t, 1> ubeBuilt{108};
    CHECK(MenuSwapFits(ubeBuilt, 108));
    const std::array<std::size_t, 1> longer{120};
    CHECK(MenuSwapFits(longer, 108));
    const std::array<std::size_t, 2> overlayShort{108, 33};  // the menu may read either list
    CHECK(!MenuSwapFits(overlayShort, 108));
    CHECK(!MenuSwapFits(std::span<const std::size_t>{}, 108));  // no list to check: no swap
}

TEST(GeneratedOutputs_VariantsAndBodyTri) {
    const auto v = GeneratedOutputs("armor\\x\\cuirass_1.nif");
    CHECK(v && v->meshes == (std::vector<std::string>{"!UBEGen\\armor\\x\\cuirass_0.nif", "!UBEGen\\armor\\x\\cuirass_1.nif"}));
    CHECK(v && v->tri == "!UBEGen\\armor\\x\\cuirass.tri");
    const auto v0 = GeneratedOutputs("armor\\x\\cuirass_0.nif");
    CHECK(v && v0 && v0->meshes == v->meshes);
    const auto ring = GeneratedOutputs("clothes\\ring\\ring.nif");
    CHECK(ring && ring->meshes == std::vector<std::string>{"!UBEGen\\clothes\\ring\\ring.nif"});
    CHECK(ring && ring->tri == "!UBEGen\\clothes\\ring\\ring.tri");
    // Never outside meshes\!UBEGen.
    CHECK(!GeneratedOutputs("..\\..\\skse\\plugins\\x_1.nif"));
    CHECK(!GeneratedOutputs("armor\\..\\..\\x.nif"));
    CHECK(!GeneratedOutputs("c:\\x.nif"));
    CHECK(!GeneratedOutputs("\\x.nif"));
    CHECK(!GeneratedOutputs("armor\\x.dds"));
    CHECK(!GeneratedOutputs(""));
}

TEST(StampedName_WeightSuffixStaysLast) {
    CHECK(StampedName("!UBEGen\\armor\\x\\cuirass_1.nif", 0x1dd62d46894f1b3) == "!UBEGen\\armor\\x\\cuirass.01dd62d46894f1b3_1.nif");
    CHECK(StampedName("!UBEGen\\armor\\x\\cuirass_0.nif", 0xab) == "!UBEGen\\armor\\x\\cuirass.00000000000000ab_0.nif");
    CHECK(StampedName("!UBEGen\\x\\halo.nif", 0xab) == "!UBEGen\\x\\halo.00000000000000ab.nif");
    CHECK(StampedName("!UBEGen\\x\\cuirass.tri", 0xab) == "!UBEGen\\x\\cuirass.00000000000000ab.tri");
}

TEST(PickGenerated_NewestStampElsePlain) {
    const std::vector<std::string> names{"cuirass_0.nif", "cuirass_1.nif", "Cuirass.00000000000000AB_1.nif",
                                         "cuirass.00000000000000ac_1.nif", "cuirass.00000000000000ff.tri",
                                         "cuirass.00000000000000ff_0.nif", "halo.nif", "ring.00000000000000ff_1.nif"};
    CHECK(PickGenerated("cuirass_1.nif", names) == std::optional<std::string>("cuirass.00000000000000ac_1.nif"));
    CHECK(PickGenerated("cuirass_0.nif", names) == std::optional<std::string>("cuirass.00000000000000ff_0.nif"));
    CHECK(PickGenerated("Halo.nif", names) == std::optional<std::string>("halo.nif"));
    CHECK(!PickGenerated("ring_0.nif", names));
    CHECK(!PickGenerated("cuirass.nif", names));  // "cuirass.<hex>_1.nif" is the weighted mesh, not this one
    CHECK(IsGeneratedOf("cuirass.tri", "cuirass.00000000000000ff.tri"));
    CHECK(IsGeneratedOf("cuirass.tri", "cuirass.tri"));
    CHECK(!IsGeneratedOf("cuirass.tri", "cuirass.000000000000fff.tri"));  // 15 hex digits
    CHECK(!IsGeneratedOf("cuirass.tri", "cuirass.00000000000000fg.tri"));
    CHECK(!IsGeneratedOf("cuirass_1.nif", "cuirass_0.nif"));
}

TEST(HeadPartsToReplace_OnlyPartsInvalidForTheNewRace) {
    // Types as BGSHeadPart::HeadPartType: 1 face, 2 eyes, 3 hair, 4 facial hair, 6 brows.
    const std::array<HeadPartRef, 4> vampire{{{1, true}, {2, false}, {3, true}, {6, true}}};
    const std::array<std::uint32_t, 5> defaults{1, 2, 3, 6, 2};
    CHECK(HeadPartsToReplace(vampire, defaults) == std::vector<std::size_t>{1});  // eyes only, first of the type
    const std::array<HeadPartRef, 3> allValid{{{1, true}, {2, true}, {3, true}}};
    CHECK(HeadPartsToReplace(allValid, defaults).empty());
    const std::array<HeadPartRef, 2> noDefault{{{4, false}, {3, false}}};  // invalid beard, no default beard: kept
    CHECK(HeadPartsToReplace(noDefault, defaults) == std::vector<std::size_t>{2});
    CHECK(HeadPartsToReplace(vampire, std::span<const std::uint32_t>{}).empty());
}

// Makeup per UBE state (2026-11-07): run 14 DS-4a lost eyeshadow, highlight and freckles on UBE off/on.
TEST(SnapshotMakeup_VisibleLayersWithoutSkinTone) {
    const std::vector<TintMaskView> masks{
        {true, TintType::kSkinTone, 0xCCCDCE, 1.0f, "SkinTone.dds"},
        {true, TintType::kLips, 0x5254A9, 0.38f, "!COR\\TintMasks\\femaleheadnord_lips.dds"},
        {true, TintType::kCheeks, 0x0, 0.0f, "cheeks.dds"},  // invisible
        {false},
        {true, TintType::kPaint, 0xFF2300, 0.45f, "SDZ21 Eyeshadow.dds"},
        {true, TintType::kPaint, 0x0, 0.5f, ""},  // no path
    };
    const auto stash = SnapshotMakeup(2, masks);
    CHECK(stash.size() == 2);
    CHECK((stash[0] == MakeupLayer{2, 1, TintType::kLips, 0x5254A9, 0.38f, "!COR\\TintMasks\\femaleheadnord_lips.dds"}));
    CHECK((stash[1] == MakeupLayer{2, 4, TintType::kPaint, 0xFF2300, 0.45f, "SDZ21 Eyeshadow.dds"}));
}

TEST(RestorableMakeup_SameListIndexInRangeSameType) {
    const std::vector<MakeupLayer> stash{
        {0, 1, TintType::kLips, 1, 0.5f, "a"},
        {0, 2, TintType::kPaint, 1, 0.5f, "b"},   // the mask there is of another type now
        {0, 9, TintType::kPaint, 1, 0.5f, "c"},   // out of range
        {1, 1, TintType::kLips, 1, 0.5f, "d"},    // other list
        {0, 3, TintType::kPaint, 1, 0.5f, "e"},   // null mask
        {0, 0, TintType::kPaint, 1, 0.5f, "f"},
    };
    const std::vector<TintMaskView> masks{{true, TintType::kPaint}, {true, TintType::kLips}, {true, TintType::kCheeks}, {false}};
    CHECK((RestorableMakeup(stash, 0, masks) == std::vector<std::size_t>{0, 5}));
    CHECK(RestorableMakeup({}, 0, masks).empty());
}

TEST(EncodeMakeup_RoundTripAndRejectsBrokenData) {
    const std::vector<MakeupLayer> stash{
        {0, 11, TintType::kPaint, 0xFF2300FF, 0.45f, "Actors\\Character\\Overlays\\(SDZ21) Lovely Makeup 3\\Eyeshadow.dds"},
        {1, 6, TintType::kLips, 0, 0.38f, ""},
    };
    const auto bytes = EncodeMakeup(stash);
    const auto back = DecodeMakeup(bytes);
    CHECK(back.has_value());
    CHECK(back && *back == stash);
    CHECK((DecodeMakeup(EncodeMakeup({})) == std::vector<MakeupLayer>{}));
    for (std::size_t n = 0; n < bytes.size(); ++n) {
        CHECK(!DecodeMakeup(std::span(bytes).first(n)).has_value());  // every truncation fails
    }
    auto extra = bytes;
    extra.push_back(0);
    CHECK(!DecodeMakeup(extra).has_value());  // trailing bytes
}

// A custom race (DaedraSeducerRace -> 00UBE_NordRace) is offered the parts of its mapped vanilla race (NordRace):
// a race switch must not take them away (Mikan eyes list only HeadPartsHuman).
TEST(ValidAfterRaceSwitch_PartsOfTheMappedVanillaRaceStay) {
    // Types as BGSHeadPart::HeadPartType: 1 face, 2 eyes, 3 hair, 6 brows.
    CHECK(ValidAfterRaceSwitch({.type = 2, .hasList = false}));
    CHECK(ValidAfterRaceSwitch({.type = 1, .listsUbe = true}));
    CHECK(!ValidAfterRaceSwitch({.type = 1, .listsRace = true}));         // head mesh: UBE race only
    CHECK(!ValidAfterRaceSwitch({.type = 1, .listsCounterpart = true}));
    CHECK(ValidAfterRaceSwitch({.type = 3, .listsRace = true}));
    CHECK(ValidAfterRaceSwitch({.type = 6, .listsCounterpart = true}));   // brows of the mapped race
    CHECK(ValidAfterRaceSwitch({.type = 2, .listsRace = true, .ubeCompatible = true}));
    CHECK(ValidAfterRaceSwitch({.type = 2, .listsCounterpart = true, .ubeCompatible = true}));  // Mikan on DaedraSeducer
    CHECK(!ValidAfterRaceSwitch({.type = 2, .listsCounterpart = true}));  // eyes the UBE mesh cannot carry
    CHECK(!ValidAfterRaceSwitch({.type = 2, .listsRace = true}));
    CHECK(!ValidAfterRaceSwitch({.type = 3}));                              // a list without any of them
    CHECK(ValidAfterRaceSwitch({.type = 3, .listsCounterpart = true}));   // hair of the mapped race
}

// Scars, facial hair and misc parts are shaped for the vanilla head: only the UBE race or the player's own race may
// offer them.
TEST(ValidAfterRaceSwitch_HeadShapedPartsOfTheMappedRaceGo) {
    CHECK(!ValidAfterRaceSwitch({.type = 5, .listsCounterpart = true}));  // scar
    CHECK(!ValidAfterRaceSwitch({.type = 4, .listsCounterpart = true}));  // facial hair
    CHECK(!ValidAfterRaceSwitch({.type = 0, .listsCounterpart = true}));  // misc (mouth, mask)
    CHECK(ValidAfterRaceSwitch({.type = 5, .listsRace = true}));
    CHECK(ValidAfterRaceSwitch({.type = 5, .listsUbe = true}));
}

// Run 15 (2026-11-12): MarksFemaleHumanoid00NoGash has no model, it is the "no scar" entry. Without it RaceMenu put the
// first scar of its list (000CoDB_MarksFemaleHumanoid01LeftGash, a mask for another head) on the vanilla head. A part
// without a model draws nothing and stays on every race switch.
TEST(ValidAfterRaceSwitch_PartWithoutModelStays) {
    CHECK(ValidAfterRaceSwitch({.type = 5, .listsCounterpart = true, .hasModel = false}));
    CHECK(ValidAfterRaceSwitch({.type = 1, .hasModel = false}));
    CHECK(!ValidAfterRaceSwitch({.type = 5, .listsCounterpart = true}));
}

TEST(NeedsScarPlaceholder_OnlyWithoutAnyScar) {
    CHECK(NeedsScarPlaceholder(std::vector<std::uint32_t>{1, 2, 3, 6}));
    CHECK(!NeedsScarPlaceholder(std::vector<std::uint32_t>{1, 5, 2}));
    CHECK(NeedsScarPlaceholder(std::vector<std::uint32_t>{}));
}

// Run 16: the UBE head of an older save wore the vanilla head's scar (000CoDB_..., a KL head mask) and the race's
// mouth (DaedraSeducer_Mouth) next to 00UBE_FemaleMouth. A misc part counts only as an extra of a worn part.
TEST(LeftoverOnUbeHead_ForeignScarsAndLooseMiscParts) {
    CHECK(LeftoverOnUbeHead({.type = 5}));                            // vanilla scar
    CHECK(LeftoverOnUbeHead({.type = 5, .extraOfWornPart = true}));   // a scar is never kept, extra or not
    CHECK(LeftoverOnUbeHead({.type = 0}));                            // race mouth, nobody's extra
    CHECK(!LeftoverOnUbeHead({.type = 0, .extraOfWornPart = true}));  // hairline of a foreign hair
    CHECK(!LeftoverOnUbeHead({.type = 5, .ubeMade = true}));          // UBE-made parts stay
    CHECK(!LeftoverOnUbeHead({.type = 0, .ubeMade = true}));          // UBE lens dummies
    CHECK(!LeftoverOnUbeHead({.type = 3}));                           // foreign hair
    CHECK(!LeftoverOnUbeHead({.type = 2}));                           // foreign eyes (Eyes handles them)
    CHECK(!LeftoverOnUbeHead({.type = 6}));                           // foreign brows
    CHECK(!LeftoverOnUbeHead({.type = 4}));                           // foreign lashes picked in RaceMenu
}

// Run 17: the model-less "no scar" part (MarksFemaleHumanoid00NoGash) keeps the UBE head's scar slot, so RaceMenu does
// not fill it with the first scar of its list; it is never a leftover.
// 2026-11-28: the DS Daedra-form preset's vanilla mouth replaced the UBE mouth and came off as a leftover: no teeth.
TEST(NeedsUbeMouth_OnlyWithoutTheUbeMouthModel) {
    const std::string_view mouth = "!UBE\\Mouth\\MouthHumanF_tangent.nif";
    CHECK(NeedsUbeMouth(std::vector<std::string_view>{"!UBE\\Head\\femaleHead_tangent.nif", "!UBE\\Eyes\\eyeswetness.nif"}, mouth));
    CHECK(NeedsUbeMouth(std::vector<std::string_view>{}, mouth));
    CHECK(!NeedsUbeMouth(std::vector<std::string_view>{"!ube/mouth/mouthhumanf_tangent.NIF"}, mouth));  // vampire mouth, other case
    CHECK(!NeedsUbeMouth(std::vector<std::string_view>{}, ""));  // no UBE mouth for this race
}

TEST(LeftoverOnUbeHead_ModelLessScarStays) {
    CHECK(!LeftoverOnUbeHead({.type = 5, .hasModel = false}));
    CHECK(!LeftoverOnUbeHead({.type = 0, .hasModel = false}));
}

// Run 15: UBE on/off put the race's default parts on, so the chosen lashes (00UBE_EyeLashesBrit), the eye wetness and
// the hair were lost. Each head keeps its own parts.
TEST(EncodeHeadParts_RoundTripAndRejectsBrokenData) {
    const HeadPartMemory memory{0xFE797D62, {0xD20144EA, 0xD2025A61, 0xD2000800, 0x8F01097F}};
    const auto bytes = EncodeHeadParts(memory);
    const auto back = DecodeHeadParts(bytes);
    CHECK(back.has_value());
    CHECK(back && *back == memory);
    CHECK((DecodeHeadParts(EncodeHeadParts({})) == HeadPartMemory{}));
    for (std::size_t n = 0; n < bytes.size(); ++n) {
        CHECK(!DecodeHeadParts(std::span(bytes).first(n)).has_value());  // every truncation fails
    }
    auto extra = bytes;
    extra.push_back(0);
    CHECK(!DecodeHeadParts(extra).has_value());  // trailing bytes
}

TEST(UsableHeadMemory_SameRaceAndTheRightHead) {
    const std::vector<RememberedPart> ube{{1, true}, {4, true}, {3, false}};  // UBE head, UBE lashes, foreign hair
    const std::vector<RememberedPart> vanilla{{1, false}, {5, false}, {3, false}};
    CHECK(UsableHeadMemory(true, true, ube));
    CHECK(!UsableHeadMemory(false, true, ube));       // another race since
    CHECK(!UsableHeadMemory(true, false, ube));       // a UBE head is no vanilla head
    CHECK(UsableHeadMemory(true, false, vanilla));
    CHECK(!UsableHeadMemory(true, true, vanilla));
    CHECK(!UsableHeadMemory(true, false, std::vector<RememberedPart>{{1, false}, {4, true}}));  // UBE part on the vanilla head
    CHECK(!UsableHeadMemory(true, true, std::vector<RememberedPart>{{4, true}}));             // no head mesh
    CHECK(!UsableHeadMemory(true, true, {}));
}

// STATUS.md item 39: Daedra Seducers' CharGen preset puts its race's face texture set on the UBE head.
TEST(UbeFaceTexture_VanillaOrForeignSetTakesItsUbeCounterpart) {
    std::array<int, 7> f{};
    int* const vanilla[]{&f[0], &f[1], &f[2]};
    int* const ube[]{&f[3], &f[4]};
    int* ubeDefault = &f[5];
    int* foreign = &f[6];  // e.g. DaedraSeducer_SkinHead_Female, in no list of the mapped races
    const std::span<int* const> v{vanilla}, u{ube};
    CHECK(UbeFaceTexture<int>(&f[1], false, v, u, ubeDefault) == &f[4]);       // by its index in the vanilla list
    CHECK(UbeFaceTexture<int>(&f[2], false, v, u, ubeDefault) == ubeDefault);   // the UBE list has no entry there
    CHECK(UbeFaceTexture<int>(foreign, false, v, u, ubeDefault) == ubeDefault);  // another race's set
    CHECK(UbeFaceTexture<int>(nullptr, false, v, u, ubeDefault) == ubeDefault);  // none: the engine would use the race's
    CHECK(UbeFaceTexture<int>(foreign, false, v, u, nullptr) == nullptr);       // no UBE default: kept
    CHECK(UbeFaceTexture<int>(&f[0], false, v, u, nullptr) == &f[3]);
}

TEST(UbeFaceTexture_UbeSetsStay) {
    std::array<int, 5> f{};
    int* const vanilla[]{&f[0]};
    int* const ube[]{&f[1], &f[2]};
    int* ubeDefault = &f[3];
    int* otherUbe = &f[4];  // e.g. UBE_AllRace.esp|011D49 from the Daedra form preset, not in this UBE race's list
    const std::span<int* const> v{vanilla}, u{ube};
    CHECK(UbeFaceTexture<int>(&f[2], false, v, u, ubeDefault) == nullptr);
    CHECK(UbeFaceTexture<int>(ubeDefault, false, v, u, ubeDefault) == nullptr);
    CHECK(UbeFaceTexture<int>(otherUbe, true, v, u, ubeDefault) == nullptr);
    CHECK(IsUbeFaceTexture<int>(otherUbe, true, u, ubeDefault));
    CHECK(IsUbeFaceTexture<int>(&f[1], false, u, ubeDefault));
    CHECK(!IsUbeFaceTexture<int>(&f[0], false, u, ubeDefault));
    CHECK(!IsUbeFaceTexture<int>(nullptr, true, u, ubeDefault));  // none is not a UBE set
}

// The off path runs each second (PollFaceTexture): a set it would write unchanged must not count as a change.
TEST(VanillaFaceTexture_UbeSetTakesItsVanillaCounterpartNeverItself) {
    std::array<int, 6> f{};
    int* const shared = &f[2];  // in both lists, e.g. a patch that put the same set into the UBE race
    int* const vanilla[]{&f[0], shared};
    int* const ube[]{&f[1], shared};
    int* ubeDefault = &f[3];
    int* vanillaDefault = &f[4];
    int* otherUbe = &f[5];
    const std::span<int* const> v{vanilla}, u{ube};
    CHECK(VanillaFaceTexture<int>(&f[1], false, u, v, ubeDefault, vanillaDefault) == std::optional<int*>{&f[0]});
    CHECK(VanillaFaceTexture<int>(otherUbe, true, u, v, ubeDefault, vanillaDefault) == std::optional<int*>{vanillaDefault});
    CHECK(VanillaFaceTexture<int>(otherUbe, true, u, v, ubeDefault, nullptr) == std::optional<int*>{nullptr});  // clear
    CHECK(!VanillaFaceTexture<int>(&f[0], false, u, v, ubeDefault, vanillaDefault));   // vanilla set: kept
    CHECK(!VanillaFaceTexture<int>(nullptr, false, u, v, ubeDefault, vanillaDefault)); // none: kept
    CHECK(!VanillaFaceTexture<int>(shared, false, u, v, ubeDefault, vanillaDefault));  // its own counterpart: no change
    // A patched vanilla default that is also the UBE default.
    CHECK(!VanillaFaceTexture<int>(vanillaDefault, false, u, v, vanillaDefault, vanillaDefault));
}

// STATUS.md item 39: base-game eyes are candidates for the player only, never a vanilla race's default eye.
TEST(CandidateSet_ForeignAndBaseGameApart) {
    using enum PartSet;
    // {ubeMade, baseGame, playable, validForMappedRace, vanillaRaceDefault}
    CHECK(CandidateSet({false, false, true, true, false}) == kForeign);    // a mod's eye
    CHECK(CandidateSet({false, false, false, true, false}) == kNone);     // a mod's NPC-only eye stays as before
    CHECK(CandidateSet({false, false, true, false, false}) == kNone);     // not for a mapped race
    CHECK(CandidateSet({true, false, true, true, false}) == kNone);       // UBE-made
    CHECK(CandidateSet({false, true, false, true, false}) == kBaseGame);  // FemaleEyesHumanDemon (a custom race's default)
    CHECK(CandidateSet({false, true, true, true, false}) == kBaseGame);
    CHECK(CandidateSet({false, true, true, true, true}) == kNone);        // e.g. NordRace's default eye: never written
    CHECK(CandidateSet({false, true, true, false, false}) == kNone);
}

// STATUS.md item 39: the worn compatible record carries the UBE paths itself (a CharGen preset stores it).
TEST(PlayerPartChanges_WornCompatibleRecordsTakeTheUbePaths) {
    using enum PartPaths;
    // {worn, compatible, target, written, current}
    const std::array<PartState, 5> parts{{
        {true, true, true, false, false},   // chosen in RaceMenu or by a preset: write
        {true, false, true, false, false},  // incompatible: stays
        {true, true, true, true, true},     // already on the current target: nothing
        {true, true, true, true, false},    // written for another target (race or sex change): write again
        {false, true, true, false, false},  // compatible but not worn: stays
    }};
    CHECK(PlayerPartChanges(parts) == (std::vector<PartChange>{{0, kWrite}, {3, kWrite}}));
}

TEST(PlayerPartChanges_OwnPathsBackWhenNoLongerWornOrUbeOff) {
    using enum PartPaths;
    const std::array<PartState, 4> parts{{
        {false, true, true, true, true},   // another part chosen: restore
        {true, true, false, true, true},   // UBE off, male or beast form: restore
        {true, true, false, false, false}, // never written: nothing to restore
        {true, false, true, true, true},   // no longer compatible (not expected): restore
    }};
    CHECK(PlayerPartChanges(parts) == (std::vector<PartChange>{{0, kRestore}, {1, kRestore}, {3, kRestore}}));
    CHECK(PlayerPartChanges({}).empty());
}

// 2026-11-12: NEB/NOV eyes carry vanilla lashes (LashesFemale.nif) as an extra part; on the UBE head they sat next to
// the UBE lashes. While the record carries the UBE paths, its extra parts not made for UBE are taken off.
TEST(SuspendedExtras_ForeignExtraPartsOfARecordOnTheUbeMesh) {
    const std::array<ExtraView, 4> extras{{
        {true, false},   // NEB_FemaleLashes_Tinted: vanilla lashes
        {true, true},    // a UBE-made extra part fits
        {false, false},  // null entry: nothing to take off
        {true, false},
    }};
    CHECK((SuspendedExtras(extras) == std::vector<std::size_t>{0, 3}));
    CHECK(SuspendedExtras({}).empty());
}

TEST(HideInRaceMenu_OnlyTheActiveHeadInTheLists) {
    constexpr std::uint32_t kEyes = 2, kHair = 3, kBrows = 6;
    CHECK(HideInRaceMenu(true, kBrows, false, false, false));   // UBE on: HPH brows hidden
    CHECK(!HideInRaceMenu(true, kBrows, true, false, false));   // UBE on: UBE brows shown
    CHECK(HideInRaceMenu(true, kEyes, false, false, false));
    CHECK(!HideInRaceMenu(true, kHair, false, false, false));   // UBE on: all hair stays
    CHECK(!HideInRaceMenu(true, kHair, true, false, false));
    CHECK(HideInRaceMenu(false, kBrows, true, false, false));   // UBE off: UBE parts hidden
    CHECK(HideInRaceMenu(false, kHair, true, false, false));
    CHECK(!HideInRaceMenu(false, kEyes, false, false, false));  // UBE off: vanilla/HPH parts shown
}

TEST(HideInRaceMenu_CompatibleForeignEyesShowInUbeMode) {
    constexpr std::uint32_t kEyes = 2;
    CHECK(!HideInRaceMenu(true, kEyes, false, true, false));   // UBE on: compatible foreign eyes shown
    CHECK(HideInRaceMenu(true, kEyes, false, false, false));   // UBE on: other foreign eyes hidden
    CHECK(!HideInRaceMenu(false, kEyes, false, true, false));  // UBE off: shown as before
    CHECK(HideInRaceMenu(false, kEyes, true, false, false));   // UBE off: UBE eyes hidden as before
}

TEST(HideInRaceMenu_CompatibleForeignBrowsShowWithoutHeadFit) {
    constexpr std::uint32_t kBrows = 6;
    CHECK(!HideInRaceMenu(true, kBrows, false, true, false));  // UBE on: brows on the UBE brow mesh shown
    CHECK(HideInRaceMenu(true, kBrows, false, false, false));  // UBE on, no head fit: other foreign brows hidden
    CHECK(!HideInRaceMenu(false, kBrows, false, true, false)); // UBE off: shown as before
}

TEST(HideInRaceMenu_HeadFitShowsForeignPartsButFacesAndEyes) {
    constexpr std::uint32_t kFace = 1, kEyes = 2, kHair = 3, kFacialHair = 4, kScar = 5, kBrows = 6;
    CHECK(!HideInRaceMenu(true, kBrows, false, false, true));       // UBE on + head fit: foreign brows shown
    CHECK(!HideInRaceMenu(true, kScar, false, false, true));
    CHECK(!HideInRaceMenu(true, kFacialHair, false, false, true));
    CHECK(!HideInRaceMenu(true, kHair, false, false, true));
    CHECK(HideInRaceMenu(true, kFace, false, false, true));         // foreign faces never on the UBE head
    CHECK(HideInRaceMenu(true, kEyes, false, false, true));         // foreign eyes only if compatible (Spec C)
    CHECK(!HideInRaceMenu(true, kEyes, false, true, true));
    CHECK(!HideInRaceMenu(true, kBrows, true, false, true));        // UBE parts shown
    CHECK(HideInRaceMenu(false, kBrows, true, false, true));        // UBE off: unchanged
    CHECK(!HideInRaceMenu(false, kBrows, false, false, true));
}

TEST(ModelCacheKey_SourceAndPath) {
    CHECK(ModelCacheKey(0x10, "!ube\\a.nif") == ModelCacheKey(0x10, "!ube\\a.nif"));
    CHECK(ModelCacheKey(0x10, "!ube\\a.nif") != ModelCacheKey(0x20, "!ube\\a.nif"));  // shared mesh, own textures
    CHECK(ModelCacheKey(0x10, "!ube\\a.nif") != ModelCacheKey(0x10, "!ubegen\\a.nif"));
}

TEST(Counterpart_SameIndexElseFallback) {
    int a = 0, b = 0, c = 0, x = 0, y = 0, d = 0;
    const std::array<int*, 3> from{&a, &b, &c};
    const std::array<int*, 2> to{&x, &y};
    CHECK(Counterpart<int>(from, to, &b, &d) == &y);
    CHECK(Counterpart<int>(from, to, &c, &d) == &d);  // `to` too short
    CHECK(Counterpart<int>(from, to, &x, &d) == &d);  // not in `from`
    CHECK(Counterpart<int>(from, to, nullptr, &d) == &d);
}

TEST(RequestedMesh_MapsOutputsBackToTheGameMesh) {
    CHECK(RequestedMesh("!UBEGen\\armor\\iron\\f\\cuirassheavy_0.nif") == "armor\\iron\\f\\cuirassheavy_1.nif");
    CHECK(RequestedMesh("!ubegen\\armor\\iron\\f\\cuirassheavy_1.nif") == "armor\\iron\\f\\cuirassheavy_1.nif");
    CHECK(RequestedMesh("!UBEGen\\armor\\iron\\shield.nif") == "armor\\iron\\shield.nif");
    CHECK(!RequestedMesh("armor\\iron\\shield.nif"));
    CHECK(!RequestedMesh("!UBEGen\\armor\\x.tri"));
    const auto outs = GeneratedOutputs(*RequestedMesh("!UBEGen\\a\\b_0.nif"));
    CHECK(outs && outs->meshes.front() == "!UBEGen\\a\\b_0.nif");
}

// Prebuild keeps converting its own armors when the game's list is gone (overwrite cleaned up): an armor up to date
// through prebuild is never recorded by the game.
TEST(PrebuildTasks_GameListThenOwnListWithoutDuplicates) {
    std::vector<ManifestEntry> game{{"!UBEGen\\a\\b_0.nif"}, {"!UBEGen\\a\\shield.nif"}};
    std::vector<ManifestEntry> own{{"!UBEGen\\a\\b_0.nif"}, {"!UBEGen\\c\\d_0.nif"}, {"armor\\bad.nif"}};
    CHECK((PrebuildTasks(game, own) == std::vector<std::string>{"a\\b_1.nif", "a\\shield.nif", "c\\d_1.nif"}));
    CHECK((PrebuildTasks({}, own) == std::vector<std::string>{"a\\b_1.nif", "c\\d_1.nif"}));
}

TEST(UpToDate_AnyMatchingEntryCounts) {
    ManifestEntry now{"!UBEGen\\a_0.nif", "s", 10, 20, 19, false, 0, 0};
    auto old = now;
    old.converterVersion = 18;
    auto same = now;
    same.ok = true;
    const ManifestEntry* none[]{nullptr, &old};
    const ManifestEntry* one[]{&old, &same};
    CHECK(!UpToDate(none, now));
    CHECK(UpToDate(one, now));
    CHECK(!UpToDate({}, now));
}

// UBE's SOS addon names UBE races only; RCS checks it against the armor race NordRace and it renders nothing.
TEST(VanillaRacesFor_CounterpartsOfUbeOnlyAddons) {
    int u1 = 0, u2 = 0, v1 = 0, v2 = 0, other = 0;
    const std::function<int*(const int*)> vanillaFor = [&](const int* r) -> int* {
        if (r == &u1) return &v1;
        if (r == &u2) return &v2;
        return nullptr;
    };
    const std::array<int*, 3> ube{&u1, &u2, &u1};
    CHECK((VanillaRacesFor<int>(ube, vanillaFor, {}) == std::vector<int*>{&v1, &v2}));
    const std::array<int*, 3> hasV1{&u1, &u2, &v1};
    CHECK((VanillaRacesFor<int>(hasV1, vanillaFor, {}) == std::vector<int*>{&v2}));
    const std::array<int*, 1> sibling{&v2};  // the armor's vanilla variant keeps vanilla actors
    CHECK((VanillaRacesFor<int>(ube, vanillaFor, sibling) == std::vector<int*>{&v1}));
    const std::array<int*, 1> none{&other};
    CHECK(VanillaRacesFor<int>(none, vanillaFor, {}).empty());
}


TEST(SoftbodyRaceExcluded_BeastRaceIdsAndCustomDescendantIds) {
    CHECK(IsSoftbodyExcludedRaceId("KhajiitRace"));
    CHECK(IsSoftbodyExcludedRaceId("khajiitracevampire"));
    CHECK(IsSoftbodyExcludedRaceId("MyKhajiitHybridRace"));
    CHECK(IsSoftbodyExcludedRaceId("ArgonianRace"));
    CHECK(IsSoftbodyExcludedRaceId("CustomArgonianVampireRace"));
    CHECK(!IsSoftbodyExcludedRaceId("NordRace"));
    CHECK(!IsSoftbodyExcludedRaceId("WoodElfRace"));
    CHECK(!IsSoftbodyExcludedRaceId("DremoraRace"));

    const std::array<std::string_view, 3> humanDescendant{"MyCustomRace", "MyIntermediateRace", "NordRace"};
    const std::array<std::string_view, 3> khajiitDescendant{"MyCustomRace", "MyIntermediateRace", "KhajiitRace"};
    const std::array<std::string_view, 2> argonianVampire{"MyCustomVampireRace", "ArgonianRaceVampire"};
    CHECK(!IsSoftbodyExcludedRaceChain(humanDescendant));
    CHECK(IsSoftbodyExcludedRaceChain(khajiitDescendant));
    CHECK(IsSoftbodyExcludedRaceChain(argonianVampire));
}
