#include "Records.h"

#include "Eyes.h"
#include "HeadFit.h"
#include "Logic.h"
#include "State.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace UBEComp::Records {

    namespace {
        constexpr std::string_view kUbePlugin = "UBE_AllRace.esp";
        constexpr RE::FormID kUbeSkinLocal = 0x0144E7;  // 00UBE_SkinNaked

        bool g_enabled = false;
        RE::TESObjectARMO* g_skin = nullptr;
        std::unordered_map<RE::TESRace*, RE::TESRace*> g_map;  // race -> UBE (vanilla and custom races, Spec F)
        std::unordered_set<const RE::TESRace*> g_ubeRaces;     // values of g_map
        std::unordered_map<const RE::TESRace*, RE::TESRace*> g_vanilla;  // UBE race -> vanilla race of the name rule

        std::string Lower(std::string_view s) {
            std::string r(s);
            std::ranges::transform(r, r.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return r;
        }

        bool FromUbePlugin(const RE::TESForm* f) {
            const auto* file = f ? f->GetFile(0) : nullptr;
            return file && file->GetFilename() == kUbePlugin;
        }

        // Defined in Skyrim.esm, Update.esm or a DLC.
        bool BaseGame(const RE::TESForm* f) {
            static constexpr std::array kFiles{"Skyrim.esm", "Update.esm", "Dawnguard.esm", "HearthFires.esm", "Dragonborn.esm"};
            const auto* file = f ? f->GetFile(0) : nullptr;
            return file && std::ranges::any_of(kFiles, [&](const char* name) { return _stricmp(file->fileName, name) == 0; });
        }

        // The part may be worn by a mapped race (vanilla or custom).
        bool ValidForMappedRace(const RE::BGSHeadPart* part) {
            return part->validRaces &&
                   std::ranges::any_of(g_map, [&](const auto& m) { return part->validRaces->HasForm(m.first); });
        }

        // Playable head parts with their origin, recorded before PatchHeadParts widens the UBE lists.
        struct MenuPart {
            RE::BGSHeadPart* part;
            bool ubeMade;
        };
        std::vector<MenuPart> g_menuParts;
        // 2026-11-28: parts of UBE versions from other mods (Kalilies Brows for UBE, LDD UBE brows): their list holds
        // UBE races only. They count as UBE-made: no mesh swap, no HeadFit, never a leftover. Filled before
        // PatchHeadParts adds the mapped races to those lists.
        std::unordered_set<const RE::TESForm*> g_ubeReady;

        void RecordMenuParts() {
            std::unordered_map<const RE::BGSListForm*, bool> ubeMadeByList;  // many parts share a list
            const auto ubeMade = [&](const RE::BGSListForm* list) {
                if (!list) return false;
                const auto [it, added] = ubeMadeByList.try_emplace(list, false);
                if (added) {
                    const bool anyUbe = std::ranges::any_of(g_ubeRaces, [&](const RE::TESRace* r) { return list->HasForm(r); });
                    const bool anyVanilla = std::ranges::any_of(g_map, [&](const auto& m) { return list->HasForm(m.first); });
                    it->second = anyUbe && !anyVanilla;
                }
                return it->second;
            };
            for (auto* hp : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::BGSHeadPart>()) {
                if (hp && !FromUbePlugin(hp) && ubeMade(hp->validRaces)) g_ubeReady.insert(hp);
                // Never playable before: Headpart Whitelist and NPC-only parts stay hidden.
                if (hp && hp->flags.all(RE::BGSHeadPart::Flag::kPlayable)) g_menuParts.push_back({hp, ubeMade(hp->validRaces)});
            }
            const auto ube = std::ranges::count_if(g_menuParts, &MenuPart::ubeMade);
            logger::info("Records: {} playable head parts, {} of them UBE-made, {} UBE versions from other plugins",
                         g_menuParts.size(), ube, g_ubeReady.size());
        }

        // UBE head parts list only UBE races as valid; add the mapped races.
        void PatchHeadParts() {
            std::size_t added = 0;
            for (auto* hp : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::BGSHeadPart>()) {
                if (!(FromUbePlugin(hp) || g_ubeReady.contains(hp)) || !hp->validRaces) continue;
                for (const auto& [vanilla, ube] : g_map) {
                    if (hp->validRaces->HasForm(ube) && !hp->validRaces->HasForm(vanilla)) {
                        hp->validRaces->AddForm(vanilla);
                        ++added;
                    }
                }
            }
            logger::info("Records: {} head part race entries added", added);
        }

        // UBE's female head and mouth carry no sex flag. RaceMenu's CharGen.LoadPreset (Daedra Seducers' form change)
        // keeps only preset parts flagged for the actor's sex and leaves the race's default head in their place.
        void FlagFemaleDefaults() {
            std::size_t flagged = 0;
            for (const auto* ube : g_ubeRaces) {
                const auto* face = ube->faceRelatedData[RE::SEX::kFemale];
                if (!face || !face->headParts) continue;
                for (auto* hp : *face->headParts) {
                    if (!hp || hp->flags.any(RE::BGSHeadPart::Flag::kMale, RE::BGSHeadPart::Flag::kFemale)) continue;
                    hp->flags.set(RE::BGSHeadPart::Flag::kFemale);
                    ++flagged;
                }
            }
            logger::info("Records: {} UBE female default head parts flagged female", flagged);
        }

        // The UBE skin's addons are valid for UBE races only; allow the mapped races.
        void PatchSkinAddons() {
            for (auto* aa : g_skin->armorAddons) {
                if (!aa) continue;
                for (const auto& [vanilla, ube] : g_map) {
                    const bool hasUbe = aa->race == ube ||
                                        std::find(aa->additionalRaces.begin(), aa->additionalRaces.end(), ube) != aa->additionalRaces.end();
                    const bool hasVanilla = std::find(aa->additionalRaces.begin(), aa->additionalRaces.end(), vanilla) !=
                                            aa->additionalRaces.end();
                    if (hasUbe && !hasVanilla) aa->additionalRaces.push_back(vanilla);
                }
            }
        }

        // RCS (UBE-*.json) gives the UBE races vanilla armor races and checks addons against them: an addon naming UBE
        // races only renders nothing on UBE actors, e.g. UBE's SOS schlong. Such addons outside the UBE skin get the
        // vanilla counterparts (Logic::VanillaRacesFor), except where another addon of the same armor is valid for that
        // race: that one stays the vanilla actors' variant.
        void PatchUbeOnlyAddons() {
            std::vector<RE::TESRace*> vanillas;
            for (const auto& [ube, vanilla] : g_vanilla) vanillas.push_back(vanilla);
            const auto inSkin = [](const RE::TESObjectARMA* aa) {
                return std::ranges::find(g_skin->armorAddons, aa) != g_skin->armorAddons.end();
            };
            std::unordered_map<RE::TESObjectARMA*, std::vector<RE::TESRace*>> siblings;  // addon -> races taken
            for (auto* armor : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::TESObjectARMO>()) {
                if (!armor || armor == g_skin) continue;
                for (auto* aa : armor->armorAddons) {
                    if (!aa || inSkin(aa) || !IsUbeAddon(aa)) continue;
                    auto& taken = siblings[aa];
                    for (auto* other : armor->armorAddons) {
                        if (!other || other == aa) continue;
                        for (auto* vanilla : vanillas) {
                            if (other->IsValidRace(vanilla) && std::ranges::find(taken, vanilla) == taken.end())
                                taken.push_back(vanilla);
                        }
                    }
                }
            }
            const std::function<RE::TESRace*(const RE::TESRace*)> vanillaFor = [](const RE::TESRace* r) { return VanillaFor(r); };
            std::size_t patched = 0;
            for (auto& [aa, taken] : siblings) {
                std::vector<RE::TESRace*> named(aa->additionalRaces.begin(), aa->additionalRaces.end());
                if (aa->race) named.insert(named.begin(), aa->race);
                const auto add = Logic::VanillaRacesFor<RE::TESRace>(named, vanillaFor, taken);
                if (add.empty()) continue;
                for (auto* race : add) aa->additionalRaces.push_back(race);
                ++patched;
                logger::info("Records: {} ({:08X}) names UBE races only, {} vanilla races added", aa->GetFormEditorID(),
                             aa->GetFormID(), add.size());
            }
            logger::info("Records: {} UBE-only addons opened to their vanilla races", patched);
        }

        // UBE's skin addons have no first-person models: in first person nothing is drawn. Take those of the vanilla
        // skin addon for the same body part (lowest slot); each first-person mesh brings its own textures.
        void PatchFirstPerson() {
            const RE::TESRace* donor = nullptr;  // lowest form ID, so the pick does not depend on map order
            for (const auto& [race, ube] : g_map) {
                if (race->skin && Logic::UbeRaceEditorId(race->GetFormEditorID()) && (!donor || race->formID < donor->formID))
                    donor = race;
            }
            if (!donor) return;
            const auto lowestSlot = [](const RE::TESObjectARMA* aa) { return std::countr_zero(aa->GetSlotMask().underlying()); };
            std::size_t patched = 0;
            for (auto* aa : g_skin->armorAddons) {
                if (!IsUbeAddon(aa)) continue;  // the skin also holds vanilla addons (elves, beasts, horses)
                for (std::size_t sex = 0; sex < RE::SEXES::kTotal; ++sex) {
                    const char* own = aa->bipedModel1stPersons[sex].GetModel();
                    if (own && *own) continue;
                    for (const auto* from : donor->skin->armorAddons) {
                        const char* model = from ? from->bipedModel1stPersons[sex].GetModel() : nullptr;
                        if (!model || !*model || lowestSlot(from) != lowestSlot(aa)) continue;
                        aa->bipedModel1stPersons[sex].SetModel(model);
                        ++patched;
                        break;
                    }
                }
            }
            logger::info("Records: {} first-person models taken from {}", patched, donor->skin->GetFormEditorID());
        }
    }  // namespace

    bool Init() {
        auto* dh = RE::TESDataHandler::GetSingleton();
        if (!dh->LookupModByName(kUbePlugin)) {
            logger::error("Records: {} not loaded, UBESlider disabled", kUbePlugin);
            return false;
        }
        g_skin = dh->LookupForm<RE::TESObjectARMO>(kUbeSkinLocal, kUbePlugin);
        if (!g_skin) {
            logger::error("Records: 00UBE_SkinNaked not found, UBESlider disabled");
            return false;
        }
        std::unordered_map<std::string, RE::TESRace*> ubeByEdid;  // lowercase EditorID
        for (auto* race : dh->GetFormArray<RE::TESRace>()) {
            const char* edid = race ? race->GetFormEditorID() : nullptr;
            if (edid && *edid && FromUbePlugin(race)) ubeByEdid.emplace(Lower(edid), race);
        }
        // Spec F: the vanilla rule, a custom race through its MorphRace, both overridden by [Races] in the ini.
        const auto& ini = State::GetSettings().races;
        std::unordered_set<std::string> playable;  // lowercase EditorIDs
        for (auto* race : dh->GetFormArray<RE::TESRace>()) {
            const char* edid = race ? race->GetFormEditorID() : nullptr;
            if (edid && *edid && race->data.flags.all(RE::RACE_DATA::Flag::kPlayable)) playable.insert(Lower(edid));
        }
        // A race the player can have: playable, or the vampire variant of a playable race ("<EditorID>Vampire").
        const auto playerRace = [&](std::string edid) {
            if (playable.contains(edid)) return true;
            return edid.ends_with("vampire") && playable.contains(edid.substr(0, edid.size() - 7));
        };
        std::size_t byName = 0;
        for (auto* race : dh->GetFormArray<RE::TESRace>()) {
            const char* edid = race ? race->GetFormEditorID() : nullptr;
            if (!edid || !*edid || FromUbePlugin(race)) continue;
            const auto entry = ini.find(Lower(edid));
            const std::string iniTarget = entry != ini.end() ? entry->second : "";
            const char* morph = race->morphRace ? race->morphRace->GetFormEditorID() : nullptr;
            for (const auto& candidate : Logic::UbeRaceCandidates(edid, morph ? morph : "", iniTarget, playerRace(Lower(edid)))) {
                const auto ube = ubeByEdid.find(Lower(candidate));
                if (ube == ubeByEdid.end()) {
                    if (candidate == iniTarget) logger::warn("Records: [Races] {}: {} is no UBE race, ignored", edid, iniTarget);
                    continue;
                }
                g_map.emplace(race, ube->second);
                if (candidate != iniTarget && Logic::UbeRaceEditorId(edid)) {
                    ++byName;
                } else {
                    logger::info("Records: {} mapped to {} ({})", edid, candidate,
                                 candidate == iniTarget ? "ini" : std::string("MorphRace ") + morph);
                }
                break;
            }
        }
        if (g_map.empty()) {
            logger::error("Records: no UBE races found, UBESlider disabled");
            g_skin = nullptr;
            return false;
        }
        logger::info("Records: {} races mapped to UBE, {} of them vanilla", g_map.size(), byName);
        for (const auto& [vanilla, ube] : g_map) {
            g_ubeRaces.insert(ube);
            const char* edid = vanilla->GetFormEditorID();
            const auto name = edid ? Logic::UbeRaceEditorId(edid) : std::nullopt;
            const char* ubeEdid = ube->GetFormEditorID();
            if (name && ubeEdid && Lower(*name) == Lower(ubeEdid)) g_vanilla.emplace(ube, vanilla);
        }
        // The player keeps the vanilla race and switches with the "UBE Body" slider; RaceMenu lists playable races only.
        std::size_t hiddenRaces = 0;
        for (auto* race : dh->GetFormArray<RE::TESRace>()) {
            if (race && FromUbePlugin(race) && race->data.flags.all(RE::RACE_DATA::Flag::kPlayable)) {
                race->data.flags.reset(RE::RACE_DATA::Flag::kPlayable);
                ++hiddenRaces;
            }
        }
        logger::info("Records: {} UBE races hidden in RaceMenu", hiddenRaces);
        RecordMenuParts();
        PatchHeadParts();
        FlagFemaleDefaults();
        PatchSkinAddons();
        PatchUbeOnlyAddons();
        PatchFirstPerson();
        g_enabled = true;
        return true;
    }

    bool Enabled() { return g_enabled; }

    RE::TESRace* UbeFor(RE::TESRace* vanilla) {
        const auto it = g_map.find(vanilla);
        return it != g_map.end() ? it->second : nullptr;
    }

    RE::TESObjectARMO* UbeSkin() { return g_skin; }

    void FilterRaceMenu(bool ube) {
        std::size_t hidden = 0;
        for (const auto& [part, ubeMade] : g_menuParts) {
            const bool hide = Logic::HideInRaceMenu(ube, part->type.underlying(), ubeMade, Eyes::UbeCompatible(part),
                                                    HeadFit::Active());
            if (hide) {
                part->flags.reset(RE::BGSHeadPart::Flag::kPlayable);
                ++hidden;
            } else {
                part->flags.set(RE::BGSHeadPart::Flag::kPlayable);
            }
        }
        logger::info("Records: RaceMenu lists for UBE {}, {} head parts hidden", ube ? "on" : "off", hidden);
    }

    bool UbeMade(const RE::TESForm* form) { return FromUbePlugin(form) || g_ubeReady.contains(form); }

    RE::BGSHeadPart* UbeDefaultPart(RE::TESRace* ube, RE::SEX sex, RE::BGSHeadPart::HeadPartType type) {
        if (!ube || sex >= RE::SEX::kTotal) return nullptr;
        const auto partOf = [sex, type](const RE::TESRace* race) -> RE::BGSHeadPart* {
            const auto* face = race->faceRelatedData[sex];
            if (!face || !face->headParts) return nullptr;
            for (auto* part : *face->headParts) {
                if (part && part->type.get() == type) return part;
            }
            return nullptr;
        };
        if (auto* own = partOf(ube)) return own;
        // UBE ships default eyes only for some races (e.g. none for Dark Elf or the vampires); without UBE eyes the
        // vanilla eyes sit on the UBE head. Borrow another UBE race's default that is valid here; lowest form ID first.
        std::vector<const RE::TESRace*> others(g_ubeRaces.begin(), g_ubeRaces.end());
        std::ranges::sort(others, {}, &RE::TESRace::formID);
        for (const auto* other : others) {
            auto* part = partOf(other);
            if (part && (!part->validRaces || part->validRaces->HasForm(ube))) return part;
        }
        return nullptr;
    }

    RE::BGSHeadPart* UbeDefaultEyes(RE::TESRace* ube, RE::SEX sex) {
        return UbeDefaultPart(ube, sex, RE::BGSHeadPart::HeadPartType::kEyes);
    }

    RE::TESRace* VanillaFor(const RE::TESRace* ube) {
        const auto it = g_vanilla.find(ube);
        return it != g_vanilla.end() ? it->second : nullptr;
    }

    bool SoftbodyExcluded(const RE::TESRace* race) {
        // A custom race can inherit through another custom MorphRace. Walk until the chain ends or repeats.
        std::unordered_set<const RE::TESRace*> seen;
        std::vector<std::string_view> ancestry;
        for (auto* current = race; current && seen.insert(current).second; current = current->morphRace) {
            if (const char* edid = current->GetFormEditorID(); edid && *edid) ancestry.emplace_back(edid);
        }
        return Logic::IsSoftbodyExcludedRaceChain(ancestry);
    }

    bool IsUbeAddon(const RE::TESObjectARMA* addon) {
        if (!addon) return false;
        if (g_ubeRaces.contains(addon->race)) return true;
        return std::ranges::any_of(addon->additionalRaces, [](const RE::TESRace* r) { return g_ubeRaces.contains(r); });
    }

    std::vector<RE::BGSHeadPart*> ForeignParts(RE::BGSHeadPart::HeadPartType type) {
        std::vector<RE::BGSHeadPart*> out;
        for (const auto& [part, ubeMade] : g_menuParts) {
            if (part->type.get() != type) continue;
            // Base-game parts are excluded (Logic::CandidateSet): UBE has its own versions, and they would hit every NPC
            // without FaceGen.
            const Logic::PartOrigin origin{ubeMade, BaseGame(part), true, ValidForMappedRace(part), false};
            if (Logic::CandidateSet(origin) == Logic::PartSet::kForeign) out.push_back(part);
        }
        return out;
    }

    std::vector<RE::BGSHeadPart*> BaseGameParts(RE::BGSHeadPart::HeadPartType type) {
        // The default parts of `type` of every vanilla race (by name, both sexes): most generic NPCs wear them.
        std::unordered_set<const RE::BGSHeadPart*> defaults;
        for (const auto& m : g_map) {
            if (!Logic::UbeRaceEditorId(m.first->GetFormEditorID())) continue;
            for (const auto* face : m.first->faceRelatedData) {
                if (!face || !face->headParts) continue;
                for (const auto* part : *face->headParts)
                    if (part && part->type.get() == type) defaults.insert(part);
            }
        }
        std::vector<RE::BGSHeadPart*> out;
        std::size_t excluded = 0;
        for (auto* part : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::BGSHeadPart>()) {
            if (!part || part->type.get() != type) continue;
            const Logic::PartOrigin origin{UbeMade(part), BaseGame(part), part->flags.all(RE::BGSHeadPart::Flag::kPlayable),
                                           ValidForMappedRace(part), defaults.contains(part)};
            const auto set = Logic::CandidateSet(origin);
            if (set == Logic::PartSet::kBaseGame) {
                out.push_back(part);
            } else if (origin.baseGame && origin.vanillaRaceDefault && origin.validForMappedRace && !origin.ubeMade) {
                logger::info("Records: {} ({:08X}) is a vanilla race default, never written", part->formEditorID.c_str(),
                             part->GetFormID());
                ++excluded;
            }
        }
        logger::info("Records: {} base-game head parts of type {} are candidates, {} vanilla race defaults left out",
                     out.size(), static_cast<int>(type), excluded);
        return out;
    }

    std::vector<std::string> VanillaDefaultEyeMeshes() {
        std::vector<std::string> out;
        for (const auto& m : g_map) {
            const auto* vanilla = m.first;
            // Custom races (Spec F) may bring eyes with their own UV layout: not a reference.
            if (!vanilla || !Logic::UbeRaceEditorId(vanilla->GetFormEditorID())) continue;
            for (const auto* face : vanilla->faceRelatedData) {
                if (!face || !face->headParts) continue;
                for (const auto* part : *face->headParts) {
                    if (!part || part->type.get() != RE::BGSHeadPart::HeadPartType::kEyes) continue;
                    const char* model = part->GetModel();
                    if (model && *model && std::ranges::find(out, std::string(model)) == out.end()) out.emplace_back(model);
                }
            }
        }
        return out;
    }

    std::vector<std::string> UbeDefaultMeshes(RE::BGSHeadPart::HeadPartType type) {
        std::vector<std::string> out;
        for (const auto* ube : g_ubeRaces) {
            for (const auto* face : ube->faceRelatedData) {
                if (!face || !face->headParts) continue;
                for (const auto* part : *face->headParts) {
                    if (!part || part->type.get() != type) continue;
                    const char* model = part->GetModel();
                    if (model && *model && std::ranges::find(out, std::string(model)) == out.end()) out.emplace_back(model);
                }
            }
        }
        return out;
    }

    std::vector<RE::TESRace*> MappedRaces() {
        std::vector<RE::TESRace*> out;
        for (const auto& m : g_map) out.push_back(m.first);
        return out;
    }

    const char* DefaultFaceModel(const RE::TESRace* race, RE::SEX sex) {
        const auto* face = race && sex < RE::SEX::kTotal ? race->faceRelatedData[sex] : nullptr;
        if (!face || !face->headParts) return nullptr;
        for (const auto* part : *face->headParts) {
            if (part && part->type.get() == RE::BGSHeadPart::HeadPartType::kFace) {
                const char* model = part->GetModel();
                return model && *model ? model : nullptr;
            }
        }
        return nullptr;
    }
}
