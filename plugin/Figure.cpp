#include "Figure.h"

#include "Records.h"
#include "Seh.h"
#include "Skee.h"
#include "State.h"
#include "ubeconv.h"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <stdexcept>
#include <format>
#include <set>
#include <map>
#include <memory>
#include <thread>
#include <unordered_set>
#include <vector>

namespace UBEComp::Figure {

    namespace {
        namespace fs = std::filesystem;
        using Clock = std::chrono::steady_clock;
        constexpr const char* kKey = "UBEComp";  // kept from the old name: BodyFitPhysics and saved presets read this key
        constexpr const char* kClotheKey = "OClothe";  // OBody's clothed refit (ORefit), 3BA sliders

        std::atomic<const ubeconv::FigureTable*> g_table = nullptr;  // set once by the worker, never freed
        std::atomic<bool> g_off = false;                             // feature off or failed: Refresh clears stale morphs
        std::atomic<bool> g_softbodyTable = false;                    // FigureTable targets GT Softbody instead of standard UBE

        // The conversion state of one body. Main thread only.
        struct Body {
            std::map<std::string, float> last;  // 3BA input of the last conversion
            std::map<std::string, float> seen;  // 3BA input of the last check
            bool applied = false;               // the morphs under kKey match last
            std::size_t lastCount = 0;          // UBE morphs set by the last conversion
            bool native = false;               // the last check found a preset made for UBE
            // BodyReady
            std::set<RE::NiAVObject*> shapes;
            Clock::time_point shapesSince{};
            Clock::time_point waitSince{};
            bool waiting = false;
        };
        Body g_player;
        // NPCs with a fixed UBE race (STATUS.md item 24), by reference FormID. The state needs no reset on a load:
        // the morphs come with the save, a changed input converts again, a missing key too.
        std::unordered_map<RE::FormID, Body> g_npcs;
        std::vector<RE::FormID> g_npcQueue;  // still to check in this round
        constexpr std::size_t kNpcsPerCheck = 2;
        std::unordered_set<std::string> g_unknown;
        // The "preset made for UBE" line, once per actor per load or toggle (run 20: the first check after a load and
        // the load's Refresh both logged it; an NPC back in range is a new Body). Refresh counts up synchronously, so
        // a check that runs before Refresh's task already belongs to the new epoch. Main thread only, except g_epoch.
        std::atomic<unsigned> g_epoch = 1;
        std::unordered_map<RE::FormID, unsigned> g_nativeLogged;  // actor -> epoch of its last line

        // Names only, copied out: skee does not lock while visiting (engine notes §11.3).
        struct Names : Skee::IBodyMorphInterface::MorphValueVisitor {
            std::vector<std::string> names;
            void Visit(RE::TESObjectREFR*, const char* name, const char* key, float) override {
                if (name && key && std::string_view(key) != kKey) names.emplace_back(name);
            }
        };

        // The player if the conversion applies to it now, else nullptr.
        RE::PlayerCharacter* Target(const ubeconv::FigureTable* table, Skee::IBodyMorphInterface* morphs) {
            auto* player = RE::PlayerCharacter::GetSingleton();
            const bool softbodyRace = player && g_softbodyTable.load() && Records::IsUbeRace(player->GetRace());
            return table && morphs && player && (softbodyRace || (State::IsUBE() && Records::UbeFor(player->GetRace()))) ? player : nullptr;
        }

        // A loaded woman already using a UBE race: OBody can give her 3BA/CBBE presets like the player.
        bool NpcTarget(RE::Actor* actor, Skee::IBodyMorphInterface* morphs) {
            auto* base = actor ? actor->GetActorBase() : nullptr;
            return base && !actor->IsPlayerRef() && actor->Is3DLoaded() && !actor->IsChild() && base->GetSex() == RE::SEX::kFemale &&
                   (Records::VanillaFor(actor->GetRace()) ||
                    (g_softbodyTable.load() && Records::IsUbeRace(actor->GetRace()))) && morphs->HasMorphs(actor);
        }

        // Log prefix: nothing for the player, "Name (FormID): " for an NPC.
        std::string Who(RE::Actor* actor) {
            return actor->IsPlayerRef() ? std::string() : std::format("{} ({:08X}): ", actor->GetName(), actor->GetFormID());
        }

        // Equal up to float noise: "sum minus our own value" is not bit-exact once our value changed.
        bool Same(const std::map<std::string, float>& a, const std::map<std::string, float>& b) {
            return std::ranges::equal(a, b, [](const auto& x, const auto& y) {
                return x.first == y.first && std::abs(x.second - y.second) <= 1e-5f;
            });
        }

        void Check();

        void Build() {
            const auto start = Clock::now();
            const auto& s = State::GetSettings();
            std::unique_ptr<ubeconv::FigureTable> table;
            std::string error;
            // nifly on user-installed files: a crash in there must not take the game down (as in AutoConvert).
            const bool built = Guarded(
                [&] {
                    const auto dataRoot = fs::current_path() / "Data";
                    const std::vector<fs::path> roots{dataRoot / "CalienteTools" / "BodySlide"};
                    const auto assets = ubeconv::LoadAssets(roots);
                    const auto src = ubeconv::LoadSliderBody(roots, ubeconv::k3BAOsp, ubeconv::k3BASet, ubeconv::k3BAShape);
                    ubeconv::FigureOptions o;
                    o.regularization = s.figureRegularization;
                    o.lo = s.figureMin;
                    o.hi = s.figureMax;

                    const auto softbodyTemplate = roots.front() / "RefTemplates" / "SoftbodyUBE.xml";
                    const auto bodyOutput = dataRoot / "meshes" / "!UBE" / "Body";
                    const bool softbodyBuilt =
                        fs::is_regular_file(softbodyTemplate) &&
                        fs::is_regular_file(bodyOutput / "femalebody_tangent_0.nif") &&
                        fs::is_regular_file(bodyOutput / "femalebody_tangent_1.nif") &&
                        fs::is_regular_file(bodyOutput / "femalebody_tangent.tri");
                    if (softbodyBuilt) {
                        const auto softbody = ubeconv::LoadSoftbodyAssets(roots);
                        const auto refIt = softbody->referenceBody.sliders.find("Soft To DefaultUBE");
                        if (refIt == softbody->referenceBody.sliders.end() || refIt->second.empty())
                            throw std::runtime_error("Softbody conversion reference is missing its non-empty 'Soft To DefaultUBE' mapping morph");

                        // Soft To DefaultUBE moves the GT Softbody reference surface into standard UBE space.
                        // Detect the direction against the standard UBE body, then solve the FigureTable on GT Softbody's
                        // own vertex and morph set so SKEE never writes standard-UBE deltas onto Softbody vertices.
                        const float refSign = ubeconv::DetectRefSign(
                            softbody->referenceBody.base, refIt->second, assets->ubeIndex);
                        table = std::make_unique<ubeconv::FigureTable>(ubeconv::BuildFigureTable(
                            softbody->body, src, softbody->referenceBody, refIt->second, refSign, o));
                        g_softbodyTable = true;
                    } else {
                        table = std::make_unique<ubeconv::FigureTable>(ubeconv::BuildFigureTable(
                            assets->ube, src, assets->ref, assets->ref.sliders.at(assets->refSlider), assets->refSign, o));
                        g_softbodyTable = false;
                    }
                    table->transferred.clear();
                },
                error);
            if (!built) {
                logger::error("Figure: conversion table not built ({}), figure conversion off", error);
                g_off = true;
                Refresh();
                return;
            }
            const auto seconds = std::chrono::duration<double>(Clock::now() - start).count();
            logger::info("Figure: conversion table ready, {} 3BA sliders -> {} {} sliders, {:.1f} s", table->src.size(),
                         table->ube.size(), g_softbodyTable.load() ? "GT Softbody" : "UBE", seconds);
            g_table = table.release();
            Refresh();
            for (;;) {  // the check, on this worker
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                SKSE::GetTaskInterface()->AddTask(Check);
            }
        }

        // From Refresh only, not every second: keeps the unlocked visit off the hot path (engine notes §11.3).
        void LogUnknown() {
            try {
                const auto* table = g_table.load();
                auto* morphs = Skee::BodyMorphs();
                auto* player = Target(table, morphs);
                if (!player) return;
                Names v;
                morphs->VisitMorphValues(player, v);
                for (const auto& name : v.names) {
                    if (!std::ranges::binary_search(table->src, name) && !std::ranges::binary_search(table->ube, name) &&
                        g_unknown.insert(name).second) {
                        logger::info("Figure: morph {} cannot be converted, ignored", name);
                    }
                }
            } catch (...) {
                logger::error("Figure: exception while listing morphs");
            }
        }

        // DIAG (STATUS.md item 6): what SKEE sees, the worn biped objects (BipedAnim::objects[].partClone), with a
        // linear extra data search like SKEE's NifUtils::GetExtraData (the engine's lookup is a binary search and can
        // miss), and per shape whether SKEE morphed it (it adds "SHAPEDATA" on the first morph). Logged when it changes.
        std::string g_diagMorph;
        const char* DiagExtra(RE::NiObjectNET* o, std::string_view name, bool string) {
            for (std::uint16_t i = 0; i < o->extraDataSize; ++i) {
                auto* e = o->extra[i];
                if (!e || e->GetName() != name) continue;
                if (!string) return "";
                auto* s = netimmerse_cast<RE::NiStringExtraData*>(e);
                return s && s->value ? s->value : "";
            }
            return nullptr;
        }
        void DiagMorphs() {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player) return;
            const auto& biped = player->GetBiped(false);
            if (!biped) return;
            std::string line;
            std::set<RE::NiAVObject*> seen;
            for (auto& o : biped->objects) {
                auto* obj = o.partClone.get();
                if (!obj || !seen.insert(obj).second) continue;
                line += std::format(" | {:08X}/{:08X} '{}' [{} x{} p{}]", o.item ? o.item->GetFormID() : 0, o.addon ? o.addon->GetFormID() : 0,
                                    obj->name.c_str(), obj->AsNode() ? "node" : "geo", obj->extraDataSize, obj->parent ? "+" : "-");
                RE::BSVisit::TraverseScenegraphObjects(obj, [&](RE::NiAVObject* x) {
                    if (const char* tri = DiagExtra(x, "BODYTRI", true)) line += std::format(" TRI@'{}'={}", x->name.c_str(), tri);
                    if (auto* g = x->AsGeometry()) line += std::format(" '{}'{}", g->name.c_str(), DiagExtra(g, "SHAPEDATA", false) ? "+" : "-");
                    return RE::BSVisit::BSVisitControl::kContinue;
                });
            }
            auto* morphs = Skee::BodyMorphs();
            line += std::format(" | skee has morphs {}", morphs && morphs->HasMorphs(player));
            if (line != g_diagMorph) {
                g_diagMorph = line;
                logger::info("DIAG morphs:{}", line);
            }
        }

        // DIAG (STATUS.md item 29): YI NPCs show naked. Per worn biped slot of an NPC the item, the addon, the model the
        // slot points at and its loaded 3D with every shape (c = culled). Logged when it changes.
        std::unordered_map<RE::FormID, std::string> g_diagNpc;
        void DiagNpc(RE::Actor* actor) {
            const auto& biped = actor->GetBiped(false);
            if (!biped) return;
            std::string line;
            for (std::size_t i = 0; i < std::size(biped->objects); ++i) {
                auto& o = biped->objects[i];
                if (!o.item) continue;
                line += std::format(" | s{} {:08X}/{:08X} '{}'", i, o.item->GetFormID(), o.addon ? o.addon->GetFormID() : 0,
                                    o.part ? o.part->GetModel() : "-");
                auto* obj = o.partClone.get();
                if (!obj) {
                    line += " no 3D";
                    continue;
                }
                line += std::format(" 3D '{}'{}{}", obj->name.c_str(), obj->parent ? "" : " unattached", obj->GetAppCulled() ? " c" : "");
                RE::BSVisit::TraverseScenegraphObjects(obj, [&](RE::NiAVObject* x) {
                    if (auto* g = x->AsGeometry()) line += std::format(" '{}'{}", g->name.c_str(), g->GetAppCulled() ? " c" : "");
                    return RE::BSVisit::BSVisitControl::kContinue;
                });
            }
            auto& last = g_diagNpc[actor->GetFormID()];
            if (line != last) {
                last = line;
                logger::info("DIAG npc {}race {}:{}", Who(actor), actor->GetRace() ? actor->GetRace()->GetFormEditorID() : "?", line);
            }
        }

        // SKSE mod event "UBEComp_FigureChanged" (old name kept, BodyFitPhysics listens for it) (sender: the actor, numArg: UBE morphs now under kKey, 0 when removed),
        // sent right after the morphs changed. Readers of the morphs (BodyFitPhysics) need not poll for the late write.
        void Announce(RE::Actor* actor, std::size_t count) {
            SKSE::ModCallbackEvent e{"UBEComp_FigureChanged", "", static_cast<float>(count), actor};
            if (auto* source = SKSE::GetModCallbackEventSource()) source->SendEvent(&e);
        }

        // Off the main thread, as OBody does: applied from the main thread the body stayed wrinkled until OBody applied
        // again (STATUS.md item 10). SKEE writes the vertices at once on the main thread, queues them from any other.
        void Apply(RE::Actor* actor) {
            std::thread([actor = RE::NiPointer<RE::Actor>(actor)] {
                auto* morphs = Skee::BodyMorphs();
                if (morphs && actor && actor->Is3DLoaded()) morphs->ApplyBodyMorphs(actor.get(), true);
            }).detach();
        }

        // An OBody preset change rebuilds the player's 3D; the new shapes appear unmorphed and SKEE morphs them on attach
        // a few hundred ms later. Our apply in between left the body wrinkled until the next OBody apply (STATUS.md item
        // 10, log 2026-10-27: wrinkled exactly when the conversion came before SKEE's attach). Ready when every shape that
        // carries its own BODYTRI has SKEE's SHAPEDATA, or the shapes stayed the same for kSettle (no morph of its tri
        // applies, so SKEE never adds SHAPEDATA to it).
        constexpr auto kSettle = std::chrono::seconds(1);

        bool BodyReady(RE::Actor* actor, Body& b) {
            std::set<RE::NiAVObject*> shapes;
            bool unmorphed = false;
            if (const auto& biped = actor->GetBiped(false)) {
                for (auto& o : biped->objects) {
                    if (auto* obj = o.partClone.get()) {
                        RE::BSVisit::TraverseScenegraphObjects(obj, [&](RE::NiAVObject* x) {
                            if (x->AsGeometry() && DiagExtra(x, "BODYTRI", false)) {
                                shapes.insert(x);
                                if (!DiagExtra(x, "SHAPEDATA", false)) unmorphed = true;
                            }
                            return RE::BSVisit::BSVisitControl::kContinue;
                        });
                    }
                }
            }
            const auto now = Clock::now();
            if (shapes != b.shapes) {
                b.shapes = std::move(shapes);
                b.shapesSince = now;
            }
            const bool ready = !unmorphed || now - b.shapesSince >= kSettle;
            if (!ready && !b.waiting) {
                b.waiting = true;
                b.waitSince = now;
            } else if (ready && b.waiting) {
                b.waiting = false;
                logger::info("Figure: {}waited {} ms for SKEE to morph the new body 3D", Who(actor),
                             std::chrono::duration_cast<std::chrono::milliseconds>(now - b.waitSince).count());
            }
            return ready;
        }

        // Converts the 3BA/CBBE morphs of `actor` into UBE morphs under kKey once they held still for one check.
        void CheckBody(RE::Actor* actor, Body& b, const ubeconv::FigureTable* table, Skee::IBodyMorphInterface* morphs) {
            try {
                if (State::GetSettings().diag && !actor->IsPlayerRef()) DiagNpc(actor);  // DIAG
                // Locked reads only (engine notes §11.3): per 3BA name the sum over all keys, minus our own key where
                // the name is a UBE slider too. Assumes skee's sum mode (iBodyMorphMode=0, §11.1).
                std::map<std::string, float> input, clothe;
                for (const auto& name : table->src) {
                    float value = morphs->GetBodyMorphs(actor, name.c_str());
                    if (std::ranges::binary_search(table->ube, name)) value -= morphs->GetMorph(actor, name.c_str(), kKey);
                    if (std::abs(value) > 1e-6f) input[name] = value;
                    const float refit = morphs->GetMorph(actor, name.c_str(), kClotheKey);
                    if (std::abs(refit) > 1e-6f) clothe[name] = refit;
                }
                // A preset made for UBE already fits the UBE body: only OBody's clothed refit (3BA sliders) is
                // converted. The refit does not count when telling the preset apart.
                auto all = input;
                for (const auto& [name, refit] : clothe) {
                    if (std::abs(all[name] -= refit) <= 1e-6f) all.erase(name);
                }
                for (const auto& name : table->ube) {
                    if (std::ranges::binary_search(table->src, name)) continue;
                    const float value = morphs->GetBodyMorphs(actor, name.c_str()) - morphs->GetMorph(actor, name.c_str(), kKey);
                    if (std::abs(value) > 1e-6f) all[name] = value;
                }
                const bool native = ubeconv::UbeNative(*table, all);
                if (native) {
                    if (auto& epoch = g_nativeLogged[actor->GetFormID()]; epoch != g_epoch.load()) {
                        logger::info("Figure: {}the body morphs come from a preset made for UBE, only OBody's clothed refit converted", Who(actor));
                        epoch = g_epoch.load();
                    }
                } else if (b.native) {
                    logger::info("Figure: {}the body morphs come from a 3BA/CBBE preset again, converted", Who(actor));
                    g_nativeLogged.erase(actor->GetFormID());  // back to a UBE preset logs again
                }
                b.native = native;
                if (native) input = std::move(clothe);
                // OBody applying the same preset again removed our key, the input stayed the same (STATUS.md item 10).
                if (b.applied && b.lastCount > 0 && !morphs->HasBodyMorphKey(actor, kKey)) {
                    logger::info("Figure: {}the UBE morphs were removed by someone else, converted again", Who(actor));
                    // The input must still hold still for one check: whoever removed them may be setting a preset
                    // (2026-10-31 08:58:54: a half-set UBE preset was taken for a 3BA one and converted).
                    b.applied = false;
                }
                if (b.applied && Same(input, b.last)) return;
                // OBody sets a preset slider by slider on its own thread: convert only what held still for one check,
                // never a half-set preset.
                if (!Same(input, b.seen)) {
                    b.seen = input;
                    return;
                }
                if (!BodyReady(actor, b)) return;
                const auto out = ubeconv::ConvertFigure(*table, input);
                morphs->ClearBodyMorphKeys(actor, kKey);
                for (const auto& [name, value] : out) morphs->SetMorph(actor, name.c_str(), kKey, value);
                Apply(actor);
                Announce(actor, out.size());
                logger::info("Figure: {}{} 3BA morphs -> {} UBE morphs", Who(actor), input.size(), out.size());
                b.last = std::move(input);
                b.lastCount = out.size();
                b.applied = true;
            } catch (...) {
                b.applied = false;  // retry on the next check
                logger::error("Figure: exception during conversion, conversion aborted, retried on the next check");
            }
        }

        // A few NPCs per check, round robin over the loaded ones: each read costs some hundred locked SKEE calls.
        void CheckNpcs(const ubeconv::FigureTable* table, Skee::IBodyMorphInterface* morphs) {
            if (!State::GetSettings().figureNpcs) return;
            if (g_npcQueue.empty()) {
                std::unordered_set<RE::FormID> loaded;
                if (auto* lists = RE::ProcessLists::GetSingleton()) {
                    for (auto* handles : {&lists->highActorHandles, &lists->middleHighActorHandles})
                        for (auto& h : *handles)
                            if (auto actor = h.get(); actor && NpcTarget(actor.get(), morphs)) loaded.insert(actor->GetFormID());
                }
                std::erase_if(g_npcs, [&](const auto& e) { return !loaded.contains(e.first); });
                g_npcQueue.assign(loaded.begin(), loaded.end());
            }
            for (std::size_t n = 0; n < kNpcsPerCheck && !g_npcQueue.empty(); ++n) {
                const auto id = g_npcQueue.back();
                g_npcQueue.pop_back();
                auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
                if (actor && NpcTarget(actor, morphs)) CheckBody(actor, g_npcs[id], table, morphs);
            }
        }

        void Check() {
            try {
                if (State::GetSettings().diag) DiagMorphs();  // DIAG
            } catch (...) {
            }
            const auto* table = g_table.load();
            auto* morphs = Skee::BodyMorphs();
            if (!table || !morphs) return;
            if (auto* player = Target(table, morphs)) CheckBody(player, g_player, table, morphs);
            try {
                CheckNpcs(table, morphs);
            } catch (...) {
                g_npcQueue.clear();
                logger::error("Figure: exception while checking NPCs, retried on the next check");
            }
        }

        void DoClear() {
            try {
                auto* morphs = Skee::BodyMorphs();
                auto* player = RE::PlayerCharacter::GetSingleton();
                g_player.applied = false;
                g_player.last.clear();
                if (!morphs || !player || !morphs->HasBodyMorphKey(player, kKey)) return;
                morphs->ClearBodyMorphKeys(player, kKey);
                Apply(player);
                Announce(player, 0);
                logger::info("Figure: UBE morphs removed");
            } catch (...) {
                logger::error("Figure: exception while removing morphs");
            }
        }
    }  // namespace

    void Install() {
        if (!State::GetSettings().figure) {
            logger::info("Figure: off (bEnabled=0)");
            g_off = true;
            return;
        }
        if (!Skee::BodyMorphs()) {
            logger::info("Figure: SKEE body morph interface unavailable, figure conversion off");
            g_off = true;
            return;
        }
        std::thread(Build).detach();
        logger::info("Figure: started");
    }

    void Refresh() {
        if (g_off) {
            SKSE::GetTaskInterface()->AddTask(DoClear);
            return;
        }
        ++g_epoch;
        SKSE::GetTaskInterface()->AddTask([] {
            g_player.applied = false;
            LogUnknown();
            Check();
        });
    }

    void Clear() { SKSE::GetTaskInterface()->AddTask(DoClear); }
}
