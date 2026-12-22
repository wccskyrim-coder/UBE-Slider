#include "ArmorSelect.h"

#include "AutoConvert.h"

#include "Hook.h"
#include "Logic.h"
#include "Records.h"
#include "State.h"

#include <Windows.h>

#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace UBEComp::ArmorSelect {

    namespace {
        // Engine notes §1: void(TESObjectARMO*, TESRace*, BipedAnim**, bool isFemale), AE ID 17792.
        using AddArmorFn = void (*)(RE::TESObjectARMO*, RE::TESRace*, RE::BipedAnim**, bool);
        // DAV src/main/Hooks.cpp: Hooks::InitWornArmor(TESObjectARMO*, Actor*, BSTSmartPointer<BipedAnim>*).
        // BSTSmartPointer<BipedAnim> is a single BipedAnim* (same layout as BipedAnim*).
        using DavInitWornFn = void (*)(RE::TESObjectARMO*, RE::Actor*, RE::BipedAnim**);

        bool g_installed = false;
        ConvertCallback g_convert;
        DavInitWornFn g_dav = nullptr;

        std::shared_mutex g_existsLock;
        std::unordered_map<std::string, bool> g_exists;  // normalized path -> found

        std::mutex g_generatedLock;
        std::unordered_map<std::string, std::optional<std::string>> g_generated;  // "!ubegen\" name -> its current file

        std::mutex g_modelLock;
        std::unordered_map<std::string, RE::TESModelTextureSwap*> g_models;  // Logic::ModelCacheKey -> own model, never freed

        std::mutex g_logLock;
        std::unordered_set<std::string> g_logged;

        bool Exists(const std::string& normalized) {
            {
                std::shared_lock lock(g_existsLock);
                if (const auto it = g_exists.find(normalized); it != g_exists.end()) return it->second;
            }
            RE::BSResourceNiBinaryStream stream(std::string("meshes\\") + normalized);
            const bool found = stream.good();
            std::unique_lock lock(g_existsLock);
            g_exists[normalized] = found;
            return found;
        }

        // The current file of a generated name (Logic::PickGenerated over its loose folder), else the name itself when
        // the engine finds it (a packed !UBEGen). Found once per session; AutoConvert sets it after a conversion.
        std::optional<std::string> Generated(const std::string& name) {
            {
                std::lock_guard lock(g_generatedLock);
                if (const auto it = g_generated.find(name); it != g_generated.end()) return it->second;
            }
            const auto slash = name.find_last_of('\\');
            const auto dir = name.substr(0, slash);
            std::vector<std::string> files;
            try {
                std::error_code ec;
                for (std::filesystem::directory_iterator it(std::filesystem::current_path() / "Data" / "meshes" / dir, ec), end;
                     !ec && it != end; it.increment(ec))
                    files.push_back(it->path().filename().string());
            } catch (...) {
                // a name outside the code page: that folder is not ours
            }
            std::optional<std::string> file;
            if (const auto pick = Logic::PickGenerated(name.substr(slash + 1), files)) file = dir + "\\" + *pick;
            else if (Exists(name)) file = name;
            std::lock_guard lock(g_generatedLock);
            return g_generated.try_emplace(name, file).first->second;
        }

        // Own copy of an ARMA model with another path (engine notes §2, variant b). Byte copy keeps the
        // engine vtable and the alternate-texture pointers; only the path string is new. One copy per source
        // model and path: ARMAs sharing a mesh keep their own alternate textures.
        // ponytail: never freed, one per redirected ARMA model (a few hundred at most per session).
        RE::TESModel* ModelFor(const RE::TESModelTextureSwap* source, const std::string& path) {
            std::lock_guard lock(g_modelLock);
            auto& slot = g_models[Logic::ModelCacheKey(reinterpret_cast<std::uintptr_t>(source), path)];
            if (!slot) {
                slot = static_cast<RE::TESModelTextureSwap*>(RE::malloc(sizeof(RE::TESModelTextureSwap)));
                std::memcpy(static_cast<void*>(slot), source, sizeof(RE::TESModelTextureSwap));
                std::construct_at(&slot->model, path.c_str());  // copied handle was not ours; no release
            }
            return slot;
        }

        void LogUnconverted(const std::string& normalized, RE::TESObjectARMO* armor) {
            {
                std::lock_guard lock(g_logLock);
                if (!g_logged.insert(normalized).second) return;
                if (auto dir = SKSE::log::log_directory()) {
                    std::ofstream out(*dir / "UBESlider_Unconverted.txt", std::ios::app);
                    const auto* file = armor->GetFile(0);
                    out << (file ? file->GetFilename() : "?"sv) << '\t' << std::format("{:08X}", armor->GetFormID()) << '\t'
                        << armor->GetName() << '\t' << normalized << '\n';
                }
            }
            if (g_convert) g_convert(normalized, armor);
        }

        // Which ARMA model does `part` point at? nullptr if it is none of the addon's four models.
        const RE::TESModelTextureSwap* AddonModel(const RE::TESObjectARMA* addon, const RE::TESModel* part) {
            for (const auto& m : addon->bipedModels)
                if (part == &m) return &m;
            for (const auto& m : addon->bipedModel1stPersons)
                if (part == &m) return &m;
            return nullptr;
        }

        // Stages 2-4 for the slots the original call just filled with `armor`.
        void Redirect(RE::TESObjectARMO* armor, RE::BipedAnim* biped) {
            const bool softbody = AutoConvert::SoftbodyTargeting();
            for (auto& obj : biped->objects) {
                if (obj.item != armor || !obj.addon || !obj.part || (Records::IsUbeAddon(obj.addon) && !softbody)) continue;
                const auto* source = AddonModel(obj.addon, obj.part);
                if (!source) continue;
                const auto normalized = Logic::NormalizeMeshPath(source->GetModel());
                RE::TESModel* part = nullptr;
                // UBE-made addons are already on the UBE rig, but still need the GT Softbody skinning/morph overlay.
                // Their source lives under !UBE and is intentionally not sent through the 3BA -> UBE stage again.
                if (softbody && (Records::IsUbeAddon(obj.addon) || normalized.starts_with("!ube\\"))) {
                    if (const auto file = Generated("!ubegen\\" + normalized)) part = ModelFor(source, *file);
                    if (g_convert) g_convert(normalized, armor);
                } else {
                    const auto exists = [](const std::string& p) { return p.starts_with("!ubegen\\") ? Generated(p).has_value() : Exists(p); };
                    switch (Logic::PickRedirect(normalized, exists)) {
                        case Logic::Redirect::HandMade: part = ModelFor(source, "!UBE\\" + Logic::StripPgDups(normalized)); break;
                        case Logic::Redirect::Generated:
                            if (const auto file = Generated("!ubegen\\" + normalized)) part = ModelFor(source, *file);
                            if (g_convert) g_convert(normalized, armor);  // once per session: rebuilt if the source changed
                            break;
                        case Logic::Redirect::None:
                            if (!normalized.empty() && !normalized.starts_with("!ube")) LogUnconverted(normalized, armor);
                            break;
                    }
                }
                if (!part) continue;
                // The addon's other slots (item = the addon) share the model pointer; a different one there makes
                // the engine hide those partitions of the redirected mesh (rags: calves, slot 38).
                for (auto& other : biped->objects)
                    if (other.addon == obj.addon && other.part == obj.part && &other != &obj) other.part = part;
                obj.part = part;
            }
        }

        // The actor that owns the biped; held so the reference stays alive for the whole thunk.
        RE::NiPointer<RE::TESObjectREFR> Owner(RE::BipedAnim** biped) {
            return biped && *biped ? (*biped)->actorRef.get() : RE::NiPointer<RE::TESObjectREFR>();
        }

        // The race to pick the addons with instead of the actor's own, and whether the meshes go to the UBE variants.
        struct Swap {
            RE::TESRace* race = nullptr;  // nullptr: the call stays untouched
            bool redirect = false;
        };

        bool Fits(const RE::TESObjectARMA* addon, const RE::TESRace* race) {
            return addon && (addon->race == race || std::ranges::find(addon->additionalRaces, race) != addon->additionalRaces.end());
        }

        // An NPC with a fixed UBE race (e.g. the YI NPCs in SotN) wearing an armor without an addon for that race: no
        // armor names a UBE race outside UBE's own body parts, so it rendered nothing. It wears the addon of the
        // vanilla race instead, like the UBE player; a woman's meshes go to the UBE variants, a man's stay vanilla.
        RE::TESRace* NpcVanillaFor(RE::TESObjectARMO* armor, RE::TESRace* race) {
            auto* vanilla = Records::VanillaFor(race);
            if (!vanilla || std::ranges::any_of(armor->armorAddons, [&](const RE::TESObjectARMA* aa) { return Fits(aa, race); }))
                return nullptr;
            {
                std::lock_guard lock(g_logLock);
                if (g_logged.insert(std::format("npc {:08X}", armor->GetFormID())).second)
                    logger::info("ArmorSelect: {} ({:08X}) has no addon for {}, NPCs of that race wear the {} addon",
                                 armor->GetName(), armor->GetFormID(), race->GetFormEditorID(), vanilla->GetFormEditorID());
            }
            return vanilla;
        }

        // The UBE player wears the addon of its UBE race. During GT Softbody targeting, every mapped female
        // source race and every mapped UBE race can enter the second-stage conversion.
        Swap SwapFor(RE::TESObjectARMO* armor, RE::TESObjectREFR* owner, RE::TESRace* race, bool female) {
            if (!armor || !owner || !race) return {};
            if (owner == RE::PlayerCharacter::GetSingleton())
                return State::IsUBE() ? Swap{Records::UbeFor(race), true} : Swap{};

            if (female && AutoConvert::SoftbodyTargeting()) {
                if (auto* ube = Records::UbeFor(race)) {
                    // Prefer a native UBE addon when one exists; otherwise keep the source race so its armor
                    // is converted through the ordinary UBE stage followed by GT Softbody.
                    const bool hasUbeAddon = std::ranges::any_of(armor->armorAddons, [&](const RE::TESObjectARMA* aa) {
                        return Fits(aa, ube);
                    });
                    return {hasUbeAddon ? ube : race, true};
                }

                if (Records::IsUbeRace(race)) {
                    // A custom UBE race may have no name-based VanillaFor() reverse mapping. Keep its own addon
                    // where possible; otherwise find the mapped source race whose addon actually exists.
                    const bool hasUbeAddon = std::ranges::any_of(armor->armorAddons, [&](const RE::TESObjectARMA* aa) {
                        return Fits(aa, race);
                    });
                    if (hasUbeAddon) return {race, true};

                    for (auto* sourceRace : Records::MappedRaces()) {
                        if (Records::UbeFor(sourceRace) != race) continue;
                        const bool hasSourceAddon = std::ranges::any_of(armor->armorAddons, [&](const RE::TESObjectARMA* aa) {
                            return Fits(aa, sourceRace);
                        });
                        if (hasSourceAddon) return {sourceRace, true};
                    }
                    return {race, true};
                }
            }
            return {NpcVanillaFor(armor, race), female};
        }

        // Rules 6 and 8 around the single original call `call`.
        template <class F>
        void RunForUbe(RE::TESObjectARMO* armor, RE::BipedAnim** biped, bool redirect, F&& call) {
            auto& slots = armor->bipedModelData.bipedObjectSlots;
            const auto saved = slots;
            if (State::GetSettings().slot53Rule) {
                slots = static_cast<RE::BIPED_MODEL::BipedObjectSlot>(Logic::EffectiveSlots(saved.underlying(), true));
            }
            call();
            slots = saved;

            try {
                if (redirect && *biped) Redirect(armor, *biped);
            } catch (const std::exception& ex) {
                logger::error("ArmorSelect: {}", ex.what());
            } catch (...) {
                logger::error("ArmorSelect: unknown exception in redirect");
            }
        }

        // DIAG (STATUS.md item 8): who rebuilds the player's armor while RaceMenu sliders move; module+offset per
        // frame on its first call, then its number per call.
        void DiagStack(RE::TESObjectREFR* owner) {
            if (!State::GetSettings().diag || !owner || !owner->IsPlayerRef()) return;
            void* frames[32];
            const auto n = RtlCaptureStackBackTrace(1, 32, frames, nullptr);
            std::string line;
            for (USHORT i = 0; i < n; ++i) {
                HMODULE m = nullptr;
                char path[MAX_PATH] = "?";
                if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       static_cast<LPCSTR>(frames[i]), &m))
                    GetModuleFileNameA(m, path, MAX_PATH);
                line += std::format(" {}+{:X}", std::filesystem::path(path).filename().string(),
                                    reinterpret_cast<std::uintptr_t>(frames[i]) - reinterpret_cast<std::uintptr_t>(m));
            }
            static std::mutex lock;
            static std::unordered_map<std::string, std::size_t> ids;
            std::scoped_lock guard(lock);
            const auto [it, added] = ids.try_emplace(line, ids.size());
            if (added) logger::info("DIAG rebuild #{}:{}", it->second, line);
            else logger::info("DIAG rebuild #{}", it->second);
        }

        template <int Site>
        struct AddArmor {
            static void thunk(RE::TESObjectARMO* armor, RE::TESRace* race, RE::BipedAnim** biped, bool female) {
                RE::NiPointer<RE::TESObjectREFR> owner;
                Swap swap;
                try {
                    owner = Owner(biped);
                    DiagStack(owner.get());  // DIAG
                    swap = SwapFor(armor, owner.get(), race, female);
                } catch (...) {
                    swap = {};
                }
                if (!swap.race) return original(armor, race, biped, female);
                RunForUbe(armor, biped, swap.redirect, [&] { original(armor, swap.race, biped, female); });
            }
            static inline AddArmorFn original = nullptr;
        };

        // Call site 1 when DAV replaced it (Step 4): every call goes to DAV, which needs the actor.
        // For the UBE player and NPCs of NpcVanillaFor the actor's race is swapped around DAV's call (DAV reads
        // Actor::GetRace), as RaceSwapper's CallAttachToBipedDAV does.
        struct AddArmorDAV {
            static void thunk(RE::TESObjectARMO* armor, RE::TESRace* race, RE::BipedAnim** biped, bool female) {
                RE::NiPointer<RE::TESObjectREFR> owner;
                RE::Actor* actor = nullptr;
                Swap swap;
                try {
                    owner = Owner(biped);
                    DiagStack(owner.get());  // DIAG
                    actor = owner ? owner->As<RE::Actor>() : nullptr;
                    // The runtime race is what DAV reads; a beast form or race change maps to nothing.
                    swap = actor ? SwapFor(armor, actor, actor->GetRace(), female) : Swap{};
                } catch (...) {
                    actor = nullptr;
                    swap = {};
                }
                if (!actor) return original(armor, race, biped, female);  // DAV needs an actor; engine path
                if (!swap.race) return g_dav(armor, actor, biped);
                RunForUbe(armor, biped, swap.redirect, [&] {
                    auto& actorRace = actor->GetActorRuntimeData().race;
                    const auto savedRace = actorRace;
                    actorRace = swap.race;
                    g_dav(armor, actor, biped);
                    actorRace = savedRace;
                });
            }
            static inline AddArmorFn original = nullptr;
        };

        template <class Hooked>
        bool Write(std::uintptr_t site, std::string_view name) {
            const auto o = Hook::WriteCallChecked(site, reinterpret_cast<std::uintptr_t>(&Hooked::thunk), name);
            Hooked::original = reinterpret_cast<AddArmorFn>(o);
            return o != 0;
        }

        // Step 4 (engine notes §1, "DAV coexistence"). DAV's Patches.cpp WriteInitWornPatch NOPs 0x17
        // bytes at InitWornForm+0x2F0 and writes `mov rdx,r13; mov rcx,rbp; mov rax,imm64; call rax`.
        // We read DAV's function from the imm64, restore the engine sequence and hook its call at +0x302
        // like site 1. `callee` is the engine function taken from a verified E8 at another site, so no
        // Address Library lookup is needed. Bytes are written only after the full pattern matched.
        bool InstallForDAV(std::uintptr_t callee) {
            if (!REL::Module::IsAE()) {
                // The restored engine bytes are known for AE (1.6/1.7) only; MatchDavPatch checks DAV's
                // patch, not the engine code under it, so SE/VR could get AE bytes over other code.
                logger::error("ArmorSelect: DAV coexistence is supported on AE only");
                return false;
            }
            const auto base = RELOCATION_ID(24232, 24736).address() + 0x2F0;
            const std::span<const std::uint8_t, 0x17> code(reinterpret_cast<const std::uint8_t*>(base), 0x17);
            logger::info("ArmorSelect: site 1 not a call, checking for DAV's patch: {}", Hook::HexDump(code));
            if (!callee) {
                logger::error("ArmorSelect: engine callee unknown (site 2 not hooked), DAV path not installed");
                return false;
            }
            const auto dav = Logic::MatchDavPatch(code);
            if (!dav) {
                logger::error("ArmorSelect: site 1 holds an unknown patch, DAV path not installed");
                return false;
            }
            const auto original = Logic::OriginalInitWornBytes(base, callee);
            if (!original) {
                logger::error("ArmorSelect: engine callee out of rel32 range, DAV path not installed");
                return false;
            }

            g_dav = reinterpret_cast<DavInitWornFn>(*dav);
            REL::safe_write(base, original->data(), original->size());
            logger::info("ArmorSelect: engine call restored at site 1, DAV at {:X} called from our thunk", *dav);
            if (!Write<AddArmorDAV>(base + 0x12, "InitWornArmor (DAV)")) {
                // Cannot happen after the write above; DAV is then bypassed, so say so loudly.
                logger::critical("ArmorSelect: hook after restore failed, DAV variants inactive");
                return false;
            }
            return true;
        }
    }  // namespace

    bool Install() {
        // Engine notes §1: four call sites of the same per-armor function. Sites 2 and 3 first: the DAV
        // path takes the engine callee from their verified E8 calls.
        Write<AddArmor<1>>(RELOCATION_ID(24233, 24737).address() + 0x78, "AddArmor2");
        Write<AddArmor<2>>(RELOCATION_ID(24237, 24741).address() + 0xEE, "AddArmor3");
        const auto callee = reinterpret_cast<std::uintptr_t>(AddArmor<1>::original);
        const auto check = reinterpret_cast<std::uintptr_t>(AddArmor<2>::original);
        // No E8 at site 1 is expected with DAV and handled below, so check it here instead of letting
        // WriteCallChecked log an error; InstallForDAV logs the bytes and every real failure.
        const auto wornSite = RELOCATION_ID(24232, 24736).address() + 0x302;
        bool worn = *reinterpret_cast<const std::uint8_t*>(wornSite) == 0xE8 &&
                    Write<AddArmor<0>>(wornSite, "InitWornArmor");
        if (!worn) {
            if (callee && check && callee != check) {
                logger::error("ArmorSelect: sites 2 and 3 call different functions, DAV path not installed");
            } else {
                worn = InstallForDAV(callee);
            }
        }
        const bool skin = Write<AddArmor<3>>(
            RELOCATION_ID(15499, 15676).address() + REL::VariantOffset(0x173, 0x359, 0x173).offset(), "Skin");
        g_installed = worn && skin;
        if (!g_installed) logger::error("ArmorSelect: required hooks missing, UBE toggle disabled");
        return g_installed;
    }

    bool Installed() { return g_installed; }

    void SetGenerated(const std::string& name, const std::string& file) {
        std::lock_guard lock(g_generatedLock);
        g_generated[name] = file;
    }

    void MarkMissing(const std::string& name) {
        std::lock_guard lock(g_generatedLock);
        g_generated[name] = std::nullopt;
    }

    void SetConvertCallback(ConvertCallback cb) { g_convert = std::move(cb); }
}
