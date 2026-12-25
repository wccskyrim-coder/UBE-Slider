#include "Pipeline.h"

#include <ExtraData.hpp>

#include "Seh.h"

#include <algorithm>
#include <cwctype>
#include <stdexcept>

namespace UBEComp::Pipeline {

    namespace {
        namespace fs = std::filesystem;
        using ubeconv::PathText;

        fs::path Utf8Path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
        fs::path Tmp(fs::path p) { return p += ".tmp"; }
        std::uint64_t Mtime(const fs::path& p) {
            return static_cast<std::uint64_t>(fs::last_write_time(p).time_since_epoch().count());
        }

        std::uint64_t Fingerprint(std::initializer_list<std::uint64_t> values) {
            std::uint64_t hash = 1469598103934665603ULL;
            for (const auto value : values) {
                for (unsigned i = 0; i < 8; ++i) {
                    hash ^= static_cast<std::uint8_t>(value >> (i * 8));
                    hash *= 1099511628211ULL;
                }
            }
            return hash;
        }

        // The shapes of a nif; empty if missing or unreadable.
        std::vector<Logic::ShapeInfo> Shapes(const fs::path& file) {
            std::vector<Logic::ShapeInfo> shapes;
            if (file.empty()) return shapes;
            std::string error;
            const bool read = Guarded(
                [&] {
                    nifly::NifFile nif;
                    if (nif.Load(file) != 0) throw std::runtime_error("cannot load");
                    for (auto* s : nif.GetShapes()) shapes.push_back({s->name.get(), s->GetNumVertices()});
                },
                error);
            return read ? shapes : std::vector<Logic::ShapeInfo>{};
        }

        // The slider set that built this mesh (Logic::PickProject against the game mesh `built`).
        const Project* PickProject(const ProjectIndex& projects, const std::string& key, const std::vector<Logic::ShapeInfo>& built) {
            const auto it = projects.find(key);
            if (it == projects.end()) return nullptr;
            std::vector<Logic::ProjectCandidate> candidates;
            for (const auto& p : it->second) {
                std::error_code ec;
                candidates.push_back({!p.source.empty() && fs::is_regular_file(p.source, ec), p.evidence, p.shapes});
            }
            std::vector<std::string> names;
            for (const auto& s : built) names.push_back(s.name);
            const auto pick = Logic::PickProject(candidates, names);
            return pick ? &it->second[*pick] : nullptr;
        }

        // Where a GeneratedOutputs name (relative to meshes) lives now among all roots (Logic::PickGenerated).
        bool There(const Env& env, const std::string& name) {
            const fs::path rel = fs::path("meshes") / fs::path(name);
            return Logic::PickGenerated(rel.filename().string(), env.list(rel.parent_path())).has_value();
        }

        std::string BodyTriReference(const fs::path& nifPath) {
            nifly::NifFile nif;
            if (nif.Load(nifPath) != 0)
                throw std::runtime_error("cannot inspect BODYTRI on " + PathText(nifPath));
            std::string value;
            auto& header = nif.GetHeader();
            for (std::uint32_t i = 0; i < header.GetNumBlocks(); ++i) {
                auto* owner = header.GetBlock<nifly::NiObjectNET>(i);
                if (!owner) continue;
                for (const auto& ref : owner->extraDataRefs) {
                    auto* extra = header.GetBlock<nifly::NiStringExtraData>(ref);
                    if (!extra || extra->name.get() != "BODYTRI") continue;
                    const auto candidate = extra->stringData.get();
                    if (candidate.empty()) continue;
                    if (!value.empty() && value != candidate)
                        throw std::runtime_error("NIF has conflicting BODYTRI paths: " + value + " and " + candidate);
                    value = candidate;
                }
            }
            return value;
        }

        fs::path ResolveBodyTri(const Env& env, const std::string& relative) {
            if (relative.empty()) return {};
            const fs::path rel(relative);
            if (rel.is_absolute() || std::ranges::any_of(rel, [](const fs::path& part) { return part == ".."; }))
                throw std::runtime_error("unsafe BODYTRI path in source NIF: " + relative);
            const auto resolved = env.resolve(fs::path("meshes") / rel);
            if (resolved.empty() || !fs::is_regular_file(resolved))
                throw std::runtime_error("source NIF BODYTRI is not available as a loose file: " + relative);
            return resolved;
        }
    }

    bool Recorded(Outcome o) { return o == Outcome::Converted || o == Outcome::Failed || o == Outcome::AlreadyUbe; }

    const char* OutcomeText(Outcome o) {
        switch (o) {
            case Outcome::UpToDate: return "up to date";
            case Outcome::Converted: return "converted";
            case Outcome::Failed: return "failed";
            case Outcome::NotLoose: return "source not loose";
            case Outcome::Unsupported: return "unsupported mesh path";
            case Outcome::AlreadyUbe: return "already UBE";
            case Outcome::Unknown3BA: return "body unknown, not converted";
            case Outcome::PublishFailed: return "publishing failed";
        }
        return "?";
    }

    ProjectIndex IndexProjects(const std::vector<fs::path>& bs, std::size_t& sets, std::size_t& bad) {
        ProjectIndex projects;
        std::vector<std::wstring> seen;
        for (const auto& root : bs) {
            std::error_code ec;
            for (fs::directory_iterator it(root / "SliderSets", ec), end; !ec && it != end; it.increment(ec)) {
                auto name = it->path().filename().wstring();
                std::ranges::transform(name, name.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
                if (!name.ends_with(L".osp") || std::ranges::find(seen, name) != seen.end()) continue;
                seen.push_back(name);
                try {
                    for (const auto& s : ubeconv::ReadOsp(it->path())) {
                        std::vector<Logic::ShapeInfo> shapes;
                        std::vector<std::string> names;
                        for (const auto& sh : s.shapes) {
                            shapes.push_back({sh.name, 0});
                            names.push_back(sh.name);
                        }
                        std::vector<std::string> sliders;
                        for (const auto& sl : s.sliders) sliders.push_back(sl.name);
                        const auto shapeData = fs::path("ShapeData") / Utf8Path(s.dataFolder) / Utf8Path(s.sourceFile);
                        fs::path source;
                        for (const auto& r : bs) {
                            std::error_code e;
                            if (fs::is_regular_file(r / shapeData, e)) {
                                source = r / shapeData;
                                break;
                            }
                        }
                        projects[Logic::ProjectKey(s.outputPath, s.outputFile)].push_back(
                            {source, fs::path("CalienteTools") / "BodySlide" / shapeData,
                             PathText(root.parent_path().parent_path().filename()), s.name, Logic::Has3BAEvidence(shapes, sliders),
                             std::move(names)});
                        ++sets;
                    }
                } catch (...) {
                    ++bad;
                }
            }
        }
        return projects;
    }

    Result ConvertMesh(const Env& env, const std::string& mesh, std::span<const Logic::ManifestEntry* const> known, bool force) {
        Result r;
        const auto outs = Logic::GeneratedOutputs(mesh);
        if (!outs) {
            r.outcome = Outcome::Unsupported;
            return r;
        }
        // Records name either weight variant (vanilla Elven gauntlets: "_0"). Both convert from the same game mesh, the
        // "_1" one where it exists, so a request for either computes the same manifest entry (plugin and prebuild).
        fs::path gameRel = fs::path("meshes") / fs::path(mesh);
        auto game = env.resolve(gameRel);
        if (mesh.ends_with("_0.nif")) {
            const auto heavy = fs::path("meshes") / fs::path(mesh.substr(0, mesh.size() - 6) + "_1.nif");
            if (auto h = env.resolve(heavy); !h.empty()) gameRel = heavy, game = std::move(h);
        }
        const auto gameShapes = Shapes(game);
        const Project* project =
            env.projects ? PickProject(*env.projects, Logic::ProjectKeyForMesh(Logic::StripPgDups(mesh)), gameShapes) : nullptr;
        const bool ubeNamespace = mesh.starts_with("!ube\\");
        if (ubeNamespace) project = nullptr;  // UBE-owned ShapeData is already in the target family: stage 2 only.
        // Only projects for another body (CBBE) found, but the game mesh has a 3BA body: the 3BA project is hidden,
        // e.g. by another mod's slider set file of the same name. Convert what the game shows.
        if (project && !project->evidence && Logic::Has3BAEvidence(gameShapes, {})) {
            r.detail += "no 3BA BodySlide project found, converting the 3BA game mesh; ";
            project = nullptr;
        }
        const fs::path source = project ? project->source : game;
        std::error_code ec;
        if (source.empty() || !fs::is_regular_file(source, ec)) {
            r.outcome = Outcome::NotLoose;  // the file may become loose later (no BSA reading)
            r.detail += PathText(project ? project->rel : gameRel);
            return r;
        }
        // Relative to Data: the manifest travels with a shared !UBEGen and must not carry the install path.
        r.entry = {outs->meshes.front(), PathText(project ? project->rel : gameRel), fs::file_size(source), Mtime(source),
                   Logic::kConverterVersion, false};
        // From ShapeData the material comes from the game mesh, which a patcher (PGPatcher TruePBR) may have changed; a
        // rebuild in BodySlide changes it too, and with it the zapped shapes. The optional Softbody stage also folds
        // its two built body variants and body TRI into this manifest fingerprint.
        fs::path material;
        if (project && !game.empty()) {
            material = game;
            r.entry.materialSize = fs::file_size(game);
            r.entry.materialMtime = Mtime(game);
        }
        std::array<fs::path, 2> softbodyBuiltBodies{};
        fs::path softbodyBuiltTri;
        if (env.softbodyAssets) {
            for (const int variant : {0, 1}) {
                softbodyBuiltBodies[variant] = env.resolve(fs::path("meshes") / "!UBE" / "Body" /
                    ("femalebody_tangent_" + std::to_string(variant) + ".nif"));
                if (softbodyBuiltBodies[variant].empty() || !fs::is_regular_file(softbodyBuiltBodies[variant])) {
                    r.outcome = Outcome::Failed;
                    r.detail += "GT Softbody BodySlide output is missing for weight variant " + std::to_string(variant);
                    return r;
                }
            }
            softbodyBuiltTri = env.resolve(fs::path("meshes") / "!UBE" / "Body" / "femalebody_tangent.tri");
            if (softbodyBuiltTri.empty() || !fs::is_regular_file(softbodyBuiltTri)) {
                r.outcome = Outcome::Failed;
                r.detail += "GT Softbody BodySlide body TRI is missing";
                return r;
            }
            // Track both built weight variants and the BodySlide TRI in the manifest fingerprint. A body rebuild must
            // invalidate every armor output even when the armor's ShapeData and game material did not change.
            const auto baseSize = r.entry.materialSize;
            const auto baseMtime = r.entry.materialMtime;
            const auto size0 = fs::file_size(softbodyBuiltBodies[0]);
            const auto size1 = fs::file_size(softbodyBuiltBodies[1]);
            const auto triSize = fs::file_size(softbodyBuiltTri);
            const auto mtime0 = Mtime(softbodyBuiltBodies[0]);
            const auto mtime1 = Mtime(softbodyBuiltBodies[1]);
            const auto triMtime = Mtime(softbodyBuiltTri);
            r.entry.materialSize = Fingerprint({baseSize, size0, size1, triSize});
            r.entry.materialMtime = Fingerprint({baseMtime, mtime0, mtime1, triMtime});
        }
        const bool outputsThere = std::ranges::all_of(outs->meshes, [&](const std::string& m) { return There(env, m); });
        std::vector<const Logic::ManifestEntry*> usable;
        for (const auto* e : known) usable.push_back(e && e->ok && !outputsThere ? nullptr : e);
        if (!force && Logic::UpToDate(usable, r.entry)) {
            const bool ok = std::ranges::any_of(usable, [&](const auto* e) { return e && e->ok && !Logic::NeedsConversion(e, r.entry); });
            r.outcome = Outcome::UpToDate;
            r.detail += ok ? "ok" : "failed before";
            return r;
        }

        // Shapes for the "already UBE" and 3BA-evidence checks.
        std::vector<Logic::ShapeInfo> shapes;
        bool alreadyUbe = ubeNamespace;
        std::string sourceBodyTri;
        std::string error;
        if (!Guarded(
                [&] {
                    nifly::NifFile nif;
                    if (nif.Load(source) != 0) throw std::runtime_error("cannot load " + PathText(source));
                    for (auto* s : nif.GetShapes()) {
                        shapes.push_back({s->name.get(), s->GetNumVertices()});
                        std::string tex;
                        nif.GetTextureSlot(s, tex, 0);
                        // A !UBE namespace path or a non-3BA body texture identifies an already-UBE mesh.
                        if (ubeconv::IsBodyTexture(tex) && ubeconv::ClassifyTexture(tex, 0.0f) == ubeconv::PartKind::Armor)
                            alreadyUbe = true;
                    }
                    if (alreadyUbe && env.softbodyAssets)
                        sourceBodyTri = BodyTriReference(source);
                },
                error)) {
            r.outcome = Outcome::Failed;
            r.detail += error;
            return r;
        }
        if (alreadyUbe && !env.softbodyAssets) {
            r.outcome = Outcome::AlreadyUbe;
            return r;
        }
        if (!alreadyUbe && !Logic::Has3BAEvidence(shapes, {}) && !(project && project->evidence)) {
            if (!env.convertUnknown) {
                r.outcome = Outcome::Unknown3BA;  // not recorded: switching bConvertUnknown on later converts it
                return r;
            }
            r.detail += "no 3BA evidence, assumed 3BA; ";
        }
        if (!env.assets) {
            r.outcome = Outcome::Failed;
            r.detail += "UBE conversion references not loaded (the Softbody stage also needs the source UBE bone map)";
            return r;
        }
        if (alreadyUbe && !env.softbodyAssets) {
            r.outcome = Outcome::AlreadyUbe;
            return r;
        }

        // The armor shapes the user's build kept; a zapped bra stays in the ShapeData.
        std::vector<std::string> built;
        for (const auto& s : Shapes(material)) built.push_back(s.name);

        // Fresh file names per conversion (Logic::StampedName): the engine keeps models and SKEE tri files by path for
        // the session. An old tri on the rebuilt mesh, or a held old weight variant blended with the new one, stretches
        // it into spikes.
        const auto stamp = static_cast<std::uint64_t>(fs::file_time_type::clock::now().time_since_epoch().count());
        std::vector<std::string> files;
        for (const auto& m : outs->meshes) files.push_back(Logic::StampedName(m, stamp));
        const auto triRel = Logic::StampedName(outs->tri, stamp);
        const auto tri = env.writeMeshes / fs::path(triRel);
        const auto removeTemps = [&] {
            for (const auto& f : files) {
                const auto stage1 = Tmp(env.writeMeshes / fs::path(f));
                fs::remove(stage1, ec);
                fs::remove(Tmp(stage1), ec);
            }
            const auto stage1Tri = Tmp(tri);
            fs::remove(stage1Tri, ec);
            fs::remove(Tmp(stage1Tri), ec);
        };
        fs::create_directories(tri.parent_path(), ec);
        // One conversion per weight variant: the spliced torso is the user's built one of that weight, so the neck seam
        // meets the head. The .tri is the same for all.
        for (std::size_t i = 0; i < files.size(); ++i) {
            ubeconv::ConvertOptions options;
            options.bodyTriPath = triRel;
            const int variant = outs->meshes[i].ends_with("_0.nif") ? 0 : 1;
            // Stage 1 stays in the standard UBE torso index space. GT Softbody has its own
            // topology and is applied only in Stage 2 from the separate builtBody path.
            if (!env.softbodyAssets) {
                options.builtTorso = env.resolve(fs::path("meshes") / "!UBE" / "Body" /
                    ("femalebody_tangent_" + std::to_string(variant) + ".nif"));
            }
            options.armorShapes = built;
            options.materialSource = material;
            options.foldBreasts = env.softbodyAssets == nullptr;

            const auto finalMesh = env.writeMeshes / fs::path(files[i]);
            const auto stage1Mesh = Tmp(finalMesh);
            const auto stage1Tri = Tmp(tri);
            if (alreadyUbe) {
                if (!Guarded([&] {
                        fs::copy_file(source, stage1Mesh, fs::copy_options::overwrite_existing);
                        const auto priorTri = ResolveBodyTri(env, sourceBodyTri);
                        if (priorTri.empty())
                            ubeconv::WriteTri(stage1Tri, {});
                        else
                            fs::copy_file(priorTri, stage1Tri, fs::copy_options::overwrite_existing);
                    }, error)) {
                    removeTemps();
                    r.outcome = Outcome::Failed;
                    r.detail += "cannot stage already-UBE mesh for GT Softbody: " + error;
                    return r;
                }
            } else if (!Guarded([&] { r.report = ubeconv::Convert(*env.assets, source, stage1Mesh, stage1Tri, options); },
                               error)) {
                removeTemps();
                r.outcome = Outcome::Failed;
                r.detail += error;
                return r;
            }

            if (env.softbodyAssets) {
                const auto stage2Mesh = Tmp(stage1Mesh);
                const auto stage2Tri = Tmp(stage1Tri);
                ubeconv::SoftbodyConvertOptions softbodyOptions;
                softbodyOptions.builtBody = softbodyBuiltBodies[variant];
                softbodyOptions.builtBodyTri = softbodyBuiltTri;
                softbodyOptions.bodyTriPath = triRel;
                // The Stage-1 report map is in standard UBE index space, not GT target space.
                // Derive a validated GT-index map from the surviving BaseShape in Stage 2.
                softbodyOptions.bodyKeepMap.clear();
                softbodyOptions.sourceBodyBones = env.assets->ube.bones;
                softbodyOptions.sourceBodyBones.insert(softbodyOptions.sourceBodyBones.end(),
                                                       env.assets->ref.bones.begin(), env.assets->ref.bones.end());
                softbodyOptions.rigidArmorShapes = r.report.rigid;
                softbodyOptions.rigidArmorDetectionComplete = !alreadyUbe;
                ubeconv::SoftbodyConvertReport softbodyReport;
                if (!Guarded([&] {
                        softbodyReport = ubeconv::ConvertSoftbody(*env.softbodyAssets, stage1Mesh, stage1Tri,
                                                                   stage2Mesh, stage2Tri, softbodyOptions);
                    }, error)) {
                    removeTemps();
                    r.outcome = Outcome::Failed;
                    r.detail += "GT Softbody stage failed: " + error;
                    return r;
                }
                try {
                    fs::remove(stage1Mesh, ec);
                    fs::remove(stage1Tri, ec);
                    fs::rename(stage2Mesh, stage1Mesh);
                    fs::rename(stage2Tri, stage1Tri);
                } catch (const std::exception& ex) {
                    removeTemps();
                    r.outcome = Outcome::Failed;
                    r.detail += std::string("GT Softbody temporary output promotion failed: ") + ex.what();
                    return r;
                }
                r.detail += std::format("GT Softbody: body retargeted {}, auxiliaries {}, garments weighted {}, garments morphed {}, rigid armor shapes {}, reference-only sliders {}; ",
                    softbodyReport.replacedBody.size(), softbodyReport.addedBodyShapes.size(),
                    softbodyReport.weightedShapes.size(), softbodyReport.morphedShapes.size(),
                    softbodyReport.rigidShapes.size(), softbodyReport.referenceOnlyMorphs);
            }
        }
        try {
            fs::rename(Tmp(tri), tri);
            for (std::size_t i = 1; i < files.size(); ++i)
                fs::rename(Tmp(env.writeMeshes / fs::path(files[i])), env.writeMeshes / fs::path(files[i]));
            fs::rename(Tmp(env.writeMeshes / fs::path(files.front())), env.writeMeshes / fs::path(files.front()));
        } catch (const std::exception& e) {
            // Environmental (locked file, disk full): not recorded, retried next time.
            removeTemps();
            r.outcome = Outcome::PublishFailed;
            r.detail += e.what();
            return r;
        }
        r.entry.ok = true;
        r.outcome = Outcome::Converted;
        r.files = std::move(files);
        r.tri = triRel;
        return r;
    }
}
