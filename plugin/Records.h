#pragma once

namespace UBEComp::Records {
    bool Init();
    bool Enabled();
    RE::TESRace* UbeFor(RE::TESRace* vanilla);
    // The vanilla race whose UBE counterpart `ube` is by name ("00UBE_NordRace" -> NordRace); nullptr for other races.
    RE::TESRace* VanillaFor(const RE::TESRace* ube);
    // GT Softbody eligibility: excludes Khajiit/Argonian and custom races inheriting either through MorphRace.
    bool SoftbodyExcluded(const RE::TESRace* race);
    RE::TESObjectARMO* UbeSkin();
    // RaceMenu shows playable head parts only: UBE on, UBE-made ones, all hair, and with head fit the other
    // foreign parts except faces and incompatible eyes, without head fit still compatible brows; UBE off, no UBE-made ones. Touches only parts that were playable at data load; NPCs keep their parts either way.
    void FilterRaceMenu(bool ube);
    // Spec C: playable head parts of `type` (at data load) that are not UBE-made, not from the base game and valid for a mapped race.
    std::vector<RE::BGSHeadPart*> ForeignParts(RE::BGSHeadPart::HeadPartType type);
    // STATUS.md item 39 (Logic::CandidateSet): head parts of `type` defined in Skyrim.esm, Update.esm or a DLC and valid
    // for a mapped race, playable or not (a CharGen preset may hold either, e.g. FemaleEyesHumanDemon), without the
    // default parts of the vanilla races (by name, both sexes; logged). For the player's worn parts only.
    std::vector<RE::BGSHeadPart*> BaseGameParts(RE::BGSHeadPart::HeadPartType type);
    // Spec C reference: model paths (relative to meshes\) of the default eyes of every vanilla race (by name, not custom races), both
    // sexes, deduplicated. Read at data load, before any TintSwap redirect.
    std::vector<std::string> VanillaDefaultEyeMeshes();
    // Model paths of the default head parts of `type` of every UBE race, both sexes, deduplicated.
    std::vector<std::string> UbeDefaultMeshes(RE::BGSHeadPart::HeadPartType type);
    // Every mapped race, vanilla and custom (Spec F).
    std::vector<RE::TESRace*> MappedRaces();
    // Model path of the race's default face head part for `sex`; nullptr if none. Call at data load: TintSwap may
    // swap a race's face data later.
    const char* DefaultFaceModel(const RE::TESRace* race, RE::SEX sex);
    // Defined in UBE_AllRace.esp (head parts, face texture sets: STATUS.md item 39).
    bool UbeMade(const RE::TESForm* form);
    // The UBE race's default head part of `type` for `sex`, else another UBE race's default of that type valid for it.
    RE::BGSHeadPart* UbeDefaultPart(RE::TESRace* ube, RE::SEX sex, RE::BGSHeadPart::HeadPartType type);
    RE::BGSHeadPart* UbeDefaultEyes(RE::TESRace* ube, RE::SEX sex);
    // The addon names a UBE race as `race` or in `additionalRaces`.
    bool IsUbeAddon(const RE::TESObjectARMA* addon);
}
