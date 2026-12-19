// Developer tool: inspect, convert and measure nifs outside the game.
#include "ubeconv.h"

#include <cmath>
#include <cctype>
#include <cstdio>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <exception>
#include <limits>
#include <map>
#include <optional>
#include <array>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace ubeconv;

int DryRun(int argc, char** argv);  // dryrun.cpp
int Prebuild(int argc, char** argv);  // prebuild.cpp
int Morphs(int argc, char** argv);  // morphs.cpp

namespace {
    const char* KindName(PartKind k) {
        switch (k) {
            case PartKind::Torso: return "torso";
            case PartKind::Hands: return "hands";
            case PartKind::Feet: return "feet";
            default: return "armor";
        }
    }

    struct Args {
        std::vector<std::filesystem::path> roots;
        std::vector<std::string> positional;
        float cut = 1.0f;
        std::filesystem::path built;  // --built: the user's built UBE torso (ConvertOptions::builtTorso)
        bool noWeights = false;       // --no-weights: keep the armor's own bone weights
        std::filesystem::path shapesOf;  // --shapes-of: the user's built mesh (ConvertOptions::armorShapes)
        std::filesystem::path materialOf;  // --material-of: the game mesh (ConvertOptions::materialSource)
        std::filesystem::path save;      // --save: morphclip writes the nif as the last preset shaped it
    };

    Args Parse(int argc, char** argv) {
        Args a;
        for (int i = 2; i < argc; ++i) {
            if (!std::strcmp(argv[i], "--root") && i + 1 < argc) {
                a.roots.emplace_back(argv[++i]);
            } else if (!std::strcmp(argv[i], "--cut") && i + 1 < argc) {
                a.cut = std::stof(argv[++i]);
            } else if (!std::strcmp(argv[i], "--built") && i + 1 < argc) {
                a.built = argv[++i];
            } else if (!std::strcmp(argv[i], "--shapes-of") && i + 1 < argc) {
                a.shapesOf = argv[++i];
            } else if (!std::strcmp(argv[i], "--material-of") && i + 1 < argc) {
                a.materialOf = argv[++i];
            } else if (!std::strcmp(argv[i], "--save") && i + 1 < argc) {
                a.save = argv[++i];
            } else if (!std::strcmp(argv[i], "--no-weights")) {
                a.noWeights = true;
            } else {
                a.positional.emplace_back(argv[i]);
            }
        }
        return a;
    }

    int Usage() {
        std::fprintf(stderr,
                     "usage:\n"
                     "  ubeconv-cli inspect <nif|tri>\n"
                     "  ubeconv-cli bones <nif> [max height]\n"
                     "  ubeconv-cli morphclip <nif> <tri> [value | <preset.xml> [weight]] [--save <nif>]\n"
                     "  ubeconv-cli refsign --root <BodySlide dir> [--root ...]\n"
                     "  ubeconv-cli softbody-check --root <BodySlide dir> [--root ...] (UBE-Necoco reference preflight)\n"
                     "  ubeconv-cli convert --root <dir> [--root ...] <in.nif> <out.nif> <out.tri> <bodyTriPath> [--cut D] [--built <torso.nif>] [--no-weights] [--shapes-of <built.nif>] [--material-of <game.nif>]\n"
                     "  ubeconv-cli compare <a.nif> <b.nif>\n"
                     "  ubeconv-cli eyes <reference.nif> <nif> [<nif> ...]\n"
                     "  ubeconv-cli headfit <vanilla head.nif> <ube head.nif> <part.nif> <out.nif> [<fadeStart> <fadeEnd> [<smooth rounds>]]\n"
                     "  ubeconv-cli expressions <vanilla head.nif> <vanilla.tri> <ube head.nif> <ube.tri> <out dir> <brows.nif> <brows.tri> [<part.nif> <part.tri> ...]\n"
                     "  ubeconv-cli clip --root <dir> [--root ...] <a.nif> [<b.nif>]\n"
                     "  ubeconv-cli dryrun --mo2 <instance> --profile <name> --data <game Data> --out <dir>"
                     " [--extra <Data-like dir> ...] [--limit N] [--only <path part>]\n"
                     "  ubeconv-cli prebuild --mo2 <instance> --profile <name> --data <game Data> --out <mod folder>"
                     " [--list <file>] [--only <project key part>] [--force]\n"
                     "  ubeconv-cli morphs --mo2 <instance> --profile <name> --data <game Data> --out <csv>"
                     " [--extra <dir> ...] [--reg R] [--min L] [--max H] [--preset <xml> [--weight W] [--refit]]\n"
                     "      with --preset: --out gets that preset converted to UBE, for morphclip\n");
        return 2;
    }

    int Inspect(const Args& a) {
        if (a.positional.size() != 1) return Usage();
        if (a.positional[0].ends_with(".tri")) {
            for (const auto& shape : ReadTri(a.positional[0])) {
                std::uint32_t maxIndex = 0;
                float maxLen = 0;
                std::string maxMorph;
                for (const auto& m : shape.morphs)
                    for (const auto& [i, d] : m.diff) {
                        maxIndex = std::max(maxIndex, static_cast<std::uint32_t>(i));
                        if (d.length() > maxLen) maxLen = d.length(), maxMorph = m.name;
                    }
                std::printf("%-48s %5zu morphs  max vertex index %u  max offset %.2f (%s)\n", shape.name.c_str(),
                            shape.morphs.size(), maxIndex, maxLen, maxMorph.c_str());
            }
            return 0;
        }
        nifly::NifFile nif;
        if (nif.Load(a.positional[0]) != 0) throw std::runtime_error("cannot load " + a.positional[0]);
        // In tree order, prefixed with the 3D index alternate textures (ARMA) name.
        const auto shapes = ShapesInTreeOrder(nif);
        for (std::size_t i = 0; i < shapes.size(); ++i) {
            auto* s = shapes[i];
            std::string tex;
            nif.GetTextureSlot(s, tex, 0);
            const auto verts = GlobalVerts(nif, s);
            const auto b = s->GetBounds();
            std::printf("[%zu] %-44s %7zu %-6s%s %s  bounds (%.1f %.1f %.1f) r %.1f\n", i, s->name.get().c_str(), verts.size(),
                        KindName(ClassifyShape(nif, s)), s->flags & 1 ? " hidden" : "", tex.c_str(), b.center.x, b.center.y,
                        b.center.z, b.radius);
            // Skinning blocks the renderer reads: skeleton root, bones, SSE partition vertex data.
            if (const auto* ref = s->SkinInstanceRef()) {
                const auto& hdr = nif.GetHeader();
                if (auto* skin = hdr.GetBlock<nifly::NiSkinInstance>(*ref)) {
                    std::size_t nullBones = 0;
                    for (auto& bone : skin->boneRefs) nullBones += hdr.GetBlock(bone) ? 0 : 1;
                    const auto* target = hdr.GetBlock<nifly::NiNode>(skin->targetRef);
                    std::printf("  skin: root '%s' (block %u), %zu bones, %zu missing\n",
                                target ? target->name.get().c_str() : "?", skin->targetRef.index, static_cast<std::size_t>(skin->boneRefs.GetSize()), nullBones);
                    if (const auto* part = hdr.GetBlock<nifly::NiSkinPartition>(skin->skinPartitionRef)) {
                        std::size_t tris = 0;
                        for (const auto& p : part->partitions) tris += p.triangles.size();
                        std::printf("  skin partition: %zu vert data, %u verts, data size %u, vertex size %u, %zu tris in %zu parts\n",
                                    part->vertData.size(), part->numVertices, part->dataSize, part->vertexSize, tris,
                                    part->partitions.size());
                    }
                }
            }
            // Dismember partitions: the engine draws a partition only if its slot is in the armor addon's slots.
            nifly::NiVector<nifly::BSDismemberSkinInstance::PartitionInfo> parts;
            std::vector<int> triParts;
            std::vector<nifly::Triangle> tris;
            if (!nif.GetShapePartitions(s, parts, triParts) || !s->GetTriangles(tris)) continue;
            for (std::size_t p = 0; p < parts.size(); ++p) {
                std::size_t count = 0;
                float lo = std::numeric_limits<float>::max(), hi = std::numeric_limits<float>::lowest();
                for (std::size_t t = 0; t < tris.size() && t < triParts.size(); ++t) {
                    if (triParts[t] != static_cast<int>(p)) continue;
                    ++count;
                    for (const auto v : {tris[t].p1, tris[t].p2, tris[t].p3}) {
                        lo = std::min(lo, verts[v].z);
                        hi = std::max(hi, verts[v].z);
                    }
                }
                std::printf("  partition %3u  %7zu tris  z %.2f..%.2f\n", parts[p].partID, count, count ? lo : 0.0f, count ? hi : 0.0f);
            }
        }
        return 0;
    }

    // Validate every UBE-Necoco GT Softbody OSP installed under the supplied BodySlide roots.
    // Missing FutaPatch OSD data is reported as deferred; all other references fail closed.
    int SoftbodyCheck(const Args& a) {
        if (a.roots.empty() || !a.positional.empty()) return Usage();
        const auto lower = [](std::string value) {
            std::ranges::transform(value, value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return value;
        };
        std::vector<std::filesystem::path> projects;
        for (const auto& root : a.roots) {
            const auto dir = root / "SliderSets";
            if (!std::filesystem::is_directory(dir)) continue;
            for (const auto& entry : std::filesystem::directory_iterator(dir)) {
                if (!entry.is_regular_file() || lower(entry.path().extension().string()) != ".osp") continue;
                const auto name = lower(entry.path().filename().string());
                if (name.find("ube-necoco") == std::string::npos && name.find("ube necoco") == std::string::npos) continue;
                if (std::ranges::find(projects, entry.path()) == projects.end()) projects.push_back(entry.path());
            }
        }
        std::ranges::sort(projects);
        if (projects.empty()) throw std::runtime_error("no UBE-Necoco GT Softbody OSP projects found under SliderSets");

        std::size_t passed = 0, failed = 0, deferred = 0;
        for (const auto& project : projects) {
            std::vector<OspSet> sets;
            try {
                sets = ReadOsp(project);
            } catch (const std::exception& e) {
                std::printf("%s: FAILED (%s)\n", PathText(project.filename()).c_str(), e.what());
                ++failed;
                continue;
            }
            for (const auto& set : sets) {
                std::printf("\n[%s / %s]\n", PathText(project.filename()).c_str(), set.name.c_str());
                for (const auto& shape : set.shapes) {
                    if (shape.name == "SoftbodyFutaPatch") {
                        std::size_t refs = 0;
                        for (const auto& slider : set.sliders)
                            refs += static_cast<std::size_t>(std::ranges::count_if(slider.data, [&](const OspData& d) {
                                return d.target == shape.name;
                            }));
                        std::printf("  %-30s DEFERRED (%zu OSD refs; FutaPatch OSD not supplied)\n",
                                    shape.name.c_str(), refs);
                        ++deferred;
                        continue;
                    }
                    try {
                        const auto body = LoadSliderBody(a.roots, std::filesystem::path("SliderSets") / project.filename(),
                                                         set.name, shape.name);
                        std::size_t offsets = 0, maxIndex = 0;
                        bool hasIndex = false;
                        for (const auto& [slider, diff] : body.sliders) {
                            offsets += diff.size();
                            for (const auto& [index, delta] : diff) {
                                if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z))
                                    throw std::runtime_error("non-finite offset in slider " + slider);
                                maxIndex = std::max(maxIndex, static_cast<std::size_t>(index));
                                hasIndex = true;
                                if (index >= body.base.size())
                                    throw std::runtime_error("vertex index " + std::to_string(index) + " exceeds " +
                                                             std::to_string(body.base.size()) + " vertices");
                            }
                        }
                        if (body.base.empty() || body.normals.size() != body.base.size() ||
                            body.weights.size() != body.base.size() || body.sliders.empty())
                            throw std::runtime_error("empty or inconsistent source shape/slider data");
                        std::printf("  %-30s %7zu verts  %4zu sliders  %9zu offsets  %3zu bones  max index ",
                                    shape.name.c_str(), body.base.size(), body.sliders.size(), offsets, body.bones.size());
                        if (hasIndex) std::printf("%zu", maxIndex);
                        else std::printf("-");
                        std::printf("  OK\n");
                        ++passed;
                    } catch (const std::exception& e) {
                        std::printf("  %-30s FAILED (%s)\n", shape.name.c_str(), e.what());
                        ++failed;
                    }
                }
            }
        }
        std::printf("\nSoftbody preflight: %zu passed, %zu failed, %zu deferred\n", passed, failed, deferred);
        return failed ? 1 : 0;
    }
    int RefSign(const Args& a) {
        if (a.roots.empty()) return Usage();
        const auto assets = LoadAssets(a.roots);
        const auto& off = assets->ref.sliders.at(assets->refSlider);
        const auto& ube = assets->ubeIndex;  // torso + hands + feet, like the reference shape
        double plus = 0.0, minus = 0.0;
        for (const auto& [i, d] : off) {
            plus += ube.NearestDistance(assets->ref.base[i] + d);
            minus += ube.NearestDistance(assets->ref.base[i] - d);
        }
        std::printf("sign %+.0f  mean(+1) %.4f  mean(-1) %.4f  entries %zu\n", assets->refSign,
                    plus / off.size(), minus / off.size(), off.size());
        return 0;
    }

    int ConvertCmd(const Args& a) {
        if (a.roots.empty() || a.positional.size() != 4) return Usage();
        const auto assets = LoadAssets(a.roots);
        ConvertOptions opt;
        opt.cutDistance = a.cut;
        opt.bodyTriPath = a.positional[3];
        opt.builtTorso = a.built;
        opt.weights = !a.noWeights;
        if (!a.shapesOf.empty()) {
            nifly::NifFile built;
            if (built.Load(a.shapesOf) != 0) throw std::runtime_error("cannot load " + PathText(a.shapesOf));
            for (auto* s : built.GetShapes()) opt.armorShapes.push_back(s->name.get());
        }
        opt.materialSource = a.materialOf;
        const auto r = Convert(*assets, a.positional[0], a.positional[1], a.positional[2], opt);
        std::printf("refSign %+.0f\n", r.refSign);
        for (const auto& s : r.converted) std::printf("converted  %s\n", s.c_str());
        for (const auto& s : r.replacedBody) std::printf("body       %s\n", s.c_str());
        for (const auto& s : r.weighted) std::printf("weights    %s\n", s.c_str());
        for (const auto& s : r.left) std::printf("left out   %s\n", s.c_str());
        for (const auto& s : r.material) std::printf("material   %s\n", s.c_str());
        std::printf("breasts under rigid shapes %.2f\n", r.breastCover);
        for (const auto& s : r.rigid) std::printf("rigid      %s\n", s.c_str());
        for (const auto& s : r.folded) std::printf("no breast  %s\n", s.c_str());
        return 0;
    }

    int CompareCmd(const Args& a) {
        if (a.positional.size() != 2) return Usage();
        std::printf("%-48s %7s %-7s %10s %10s\n", "shape", "verts", "mode", "mean", "max");
        for (const auto& d : Compare(a.positional[0], a.positional[1])) {
            std::printf("%-48s %7zu %-7s %10.4f %10.4f\n", d.shape.c_str(), d.verts, d.byIndex ? "index" : "nearest",
                        d.mean, d.max);
        }
        return 0;
    }

    // Calibration for Spec C: UV layout overlap (IoU) of each mesh with the reference eye mesh (first positional).
    int EyesCmd(const Args& a) {
        if (a.positional.size() < 2) return Usage();
        nifly::NifFile target;
        if (target.Load(a.positional[0]) != 0) throw std::runtime_error("cannot load " + a.positional[0]);
        const auto ref = ShapeLayout(target);
        std::printf("mesh,uvs,tris,iou\n");
        for (std::size_t i = 1; i < a.positional.size(); ++i) {
            const auto& path = a.positional[i];
            nifly::NifFile nif;
            if (nif.Load(path) != 0) {
                std::printf("%s,-,-,cannot load\n", path.c_str());
                continue;
            }
            const auto layout = ShapeLayout(nif);
            std::printf("%s,%zu,%zu,%.4f\n", path.c_str(), layout.uvs.size(), layout.tris.size(), UVLayoutIoU(layout, ref));
        }
        return 0;
    }
    struct ClipStat {
        std::size_t verts = 0, inside = 0;
        double mean = 0.0;
    };
    ClipStat Stat(const std::vector<float>& d) {
        ClipStat s;
        s.verts = d.size();
        for (const float x : d) {
            s.mean += x;
            if (x < -kInsideTolerance) ++s.inside;
        }
        if (!d.empty()) s.mean /= static_cast<double>(d.size());
        return s;
    }

    // Per bone, the skin-to-bone translation of every shape that uses it: shapes of one outfit bound in different
    // poses (3BA clothes next to a UBE body) deform apart in game.
    int BonesCmd(const Args& a) {
        if (a.positional.empty() || a.positional.size() > 2) return Usage();
        const float maxZ = a.positional.size() == 2 ? std::stof(a.positional[1]) : std::numeric_limits<float>::max();
        nifly::NifFile nif;
        if (nif.Load(a.positional[0]) != 0) throw std::runtime_error("cannot load " + a.positional[0]);
        std::map<std::string, std::vector<std::string>> rows;
        for (auto* s : nif.GetShapes()) {
            std::vector<std::string> bones;
            nif.GetShapeBoneList(s, bones);
            for (const auto& b : bones) {
                nifly::MatTransform t;
                if (!nif.GetShapeTransformSkinToBone(s, b, t)) continue;
                char buf[160];
                std::snprintf(buf, sizeof buf, "%s (%.2f %.2f %.2f)", s->name.get().c_str(), t.translation.x, t.translation.y,
                              t.translation.z);
                rows[b].push_back(buf);
            }
        }
        for (const auto& [bone, shapes] : rows) {
            std::printf("%-28s", bone.c_str());
            for (const auto& x : shapes) std::printf("  %s", x.c_str());
            std::printf("\n");
        }

        // Weights of the other shapes against the body shape's (nearest vertex), for the vertices within 2 units of
        // it: physics bones weighted differently move cloth and skin apart.
        nifly::NiShape* body = nullptr;
        for (auto* s : nif.GetShapes()) {
            std::string tex;
            nif.GetTextureSlot(s, tex, 0);
            if (IsBodyTexture(tex) || tex.find("!UBE\\Body") != std::string::npos) body = s;
        }
        if (!body) return 0;
        const auto weights = [&](nifly::NiShape* s, std::size_t count) {
            std::map<std::string, std::vector<float>> out;
            std::vector<std::string> bones;
            nif.GetShapeBoneList(s, bones);
            for (std::uint32_t b = 0; b < bones.size(); ++b) {
                std::unordered_map<std::uint16_t, float> w;
                nif.GetShapeBoneWeights(s, b, w);
                auto& v = out[bones[b]];
                v.assign(count, 0.0f);
                for (const auto& [i, x] : w) if (i < count) v[i] = x;
            }
            return out;
        };
        const auto bodyVerts = GlobalVerts(nif, body);
        const PointIndex index(bodyVerts);
        const auto bodyW = weights(body, bodyVerts.size());
        for (auto* s : nif.GetShapes()) {
            if (s == body) continue;
            const auto verts = GlobalVerts(nif, s);
            const auto w = weights(s, verts.size());
            std::map<std::string, double> diff;
            std::size_t near = 0;
            for (std::uint32_t i = 0; i < verts.size(); ++i) {
                if (verts[i].z > maxZ || index.NearestDistance(verts[i]) > 2.0f) continue;
                ++near;
                const auto j = index.Query(verts[i], 1).front().index;
                std::set<std::string> names;
                for (const auto& [n, v] : w) names.insert(n);
                for (const auto& [n, v] : bodyW) names.insert(n);
                for (const auto& n : names) {
                    const auto a = w.contains(n) ? w.at(n)[i] : 0.0f;
                    const auto b = bodyW.contains(n) ? bodyW.at(n)[j] : 0.0f;
                    diff[n] += std::fabs(a - b);
                }
            }
            std::printf("\n%s: %zu of %zu vertices within 2 of %s, mean weight difference per bone:\n", s->name.get().c_str(), near,
                        verts.size(), body->name.get().c_str());
            for (const auto& [n, d] : diff) {
                if (near && d / near >= 0.005) std::printf("  %-28s %.3f\n", n.c_str(), d / near);
            }
        }
        return 0;
    }

    int ClipCmd(const Args& a) {
        if (a.roots.empty() || a.positional.empty() || a.positional.size() > 2) return Usage();
        const auto assets = LoadAssets(a.roots);
        // Body shapes of the source against the zeroed 3BA reference: near 0 if the mesh was built with Zeroed Sliders.
        {
            nifly::NifFile src;
            if (src.Load(a.positional[0]) != 0) throw std::runtime_error("cannot load " + a.positional[0]);
            for (auto* s : src.GetShapes()) {
                std::string tex;
                src.GetTextureSlot(s, tex, 0);
                if (!IsBodyTexture(tex)) continue;
                const auto d = SignedDistances(GlobalVerts(src, s), assets->ref.base, assets->ref.normals);
                double sum = 0.0;
                float worst = 0.0f;
                for (const float x : d) sum += std::fabs(x), worst = std::max(worst, std::fabs(x));
                std::printf("body %-35s %7zu verts, off the zeroed 3BA reference: mean %.3f, max %.3f\n", s->name.get().c_str(),
                            d.size(), d.empty() ? 0.0 : sum / static_cast<double>(d.size()), worst);
            }
        }
        const auto ca = Clearance(a.positional[0], assets->ref);  // 3BA source vs full 3BA reference
        std::vector<ShapeClearance> cb;
        if (a.positional.size() == 2) cb = Clearance(a.positional[1], assets->ube);  // converted vs UBE body
        std::printf("%-40s %7s %9s %9s", "shape", "verts", "inside(a)", "mean(a)");
        if (!cb.empty()) std::printf(" %9s %9s %9s", "inside(b)", "mean(b)", "mean|d|");
        std::printf("\n");
        for (const auto& s : ca) {
            const auto sa = Stat(s.distances);
            std::printf("%-40s %7zu %9zu %9.4f", s.shape.c_str(), sa.verts, sa.inside, sa.mean);
            if (!cb.empty()) {
                const ShapeClearance* o = nullptr;
                for (const auto& t : cb) {
                    if (t.shape == s.shape) o = &t;
                }
                if (!o) {
                    std::printf(" %9s %9s %9s", "-", "-", "-");
                } else {
                    const auto sb = Stat(o->distances);
                    std::printf(" %9zu %9.4f", sb.inside, sb.mean);
                    if (o->distances.size() == s.distances.size() && !s.distances.empty()) {
                        double d = 0.0;
                        for (std::size_t i = 0; i < s.distances.size(); ++i) d += std::fabs(s.distances[i] - o->distances[i]);
                        std::printf(" %9.4f", d / static_cast<double>(s.distances.size()));
                    } else {
                        std::printf(" %9s", "-");
                    }
                }
            }
            std::printf("\n");
        }
        // Where the vertices inside the body are: count per 10-unit height band, source (a) / converted (b).
        const auto bands = [](const std::string& path, const std::vector<ShapeClearance>& c) {
            nifly::NifFile nif;
            std::map<std::string, std::map<int, std::size_t>> out;
            if (nif.Load(path) != 0) return out;
            for (const auto& sc : c) {
                auto* s = FindShape(nif, sc.shape);
                if (!s) continue;
                const auto verts = GlobalVerts(nif, s);
                for (std::size_t i = 0; i < verts.size() && i < sc.distances.size(); ++i)
                    if (sc.distances[i] < 0.0f) ++out[sc.shape][static_cast<int>(std::floor(verts[i].z / 10.0f)) * 10];
            }
            return out;
        };
        const auto ba = bands(a.positional[0], ca);
        const auto bb = a.positional.size() == 2 ? bands(a.positional[1], cb) : decltype(ba){};
        for (const auto& [shape, za] : ba) {
            std::printf("%s inside by height:", shape.c_str());
            std::set<int> zs;
            for (const auto& [z, n] : za) zs.insert(z);
            if (bb.contains(shape))
                for (const auto& [z, n] : bb.at(shape)) zs.insert(z);
            for (const int z : zs) {
                const auto n1 = za.contains(z) ? za.at(z) : 0;
                const auto n2 = bb.contains(shape) && bb.at(shape).contains(z) ? bb.at(shape).at(z) : 0;
                std::printf("  z%d: %zu/%zu", z, n1, n2);
            }
            std::printf("\n");
        }
        return 0;
    }
    // Do the converted shapes follow the body under the RaceMenu morphs? The vertices of the other shapes inside the
    // morphed body (the converted body shape, !UBE texture) by height: at rest, then per morph at `value`, or for a
    // BodySlide preset (.xml) at weight `value` (0..1).
    int MorphClipCmd(const Args& a) {
        if (a.positional.size() < 2 || a.positional.size() > 4) return Usage();
        const auto tri = ReadTri(a.positional[1]);
        // Nipple tips: the body vertices NippleLength moves most (UBE body).
        std::set<std::uint32_t> tips;
        for (const auto& ts : tri)
            for (const auto& m : ts.morphs)
                if (ts.name == "BaseShape" && m.name == "NippleLength") {
                    float most = 0;
                    for (const auto& [i, d] : m.diff) most = std::max(most, d.length());
                    for (const auto& [i, d] : m.diff)
                        if (d.length() > 0.7f * most) tips.insert(static_cast<std::uint32_t>(i));
                }
        const bool preset = a.positional.size() >= 3 && a.positional[2].ends_with(".xml");
        const float value = a.positional.size() == (preset ? 4u : 3u) ? std::stof(a.positional.back()) : 1.0f;
        nifly::NifFile nif;
        if (nif.Load(a.positional[0]) != 0) throw std::runtime_error("cannot load " + a.positional[0]);
        nifly::NiShape* body = nullptr;
        for (auto* s : nif.GetShapes()) {
            std::string tex;
            nif.GetTextureSlot(s, tex, 0);
            if (tex.find("!UBE\\Body") != std::string::npos) body = s;
        }
        if (!body) throw std::runtime_error("no UBE body shape");
        std::map<std::string, std::vector<Vector3>> rest;
        for (auto* s : nif.GetShapes()) {
            std::vector<Vector3> v;
            nif.GetVertsForShape(s, v);
            rest[s->name.get()] = std::move(v);
        }
        // Applies `values` (morph -> factor) and counts; `report` prints the height bands.
        float tipHigh = 0.0f;  // highest nipple tip over the garment, last call
        std::size_t tipsAbove = 0;
        const auto inside =[&](const std::map<std::string, float>& values, bool report) {
            for (auto* s : nif.GetShapes()) {
                auto v = rest[s->name.get()];
                for (const auto& ts : tri) {
                    if (ts.name != s->name.get()) continue;
                    for (const auto& m : ts.morphs) {
                        const auto it = values.find(m.name);
                        if (it == values.end()) continue;
                        for (const auto& [i, d] : m.diff)
                            if (i < v.size()) v[i] += d * it->second;
                    }
                }
                nif.SetVertsForShape(s, v);
            }
            nif.CalcNormalsForShape(body);
            const auto bv = GlobalVerts(nif, body);
            const auto bn = GlobalNormals(nif, body);
            std::size_t n = 0;
            // Nipple tips against the garment's triangles; a closest point on an open edge (hem, hole) does not count.
            std::vector<Vector3> cv;
            std::vector<std::array<std::uint32_t, 3>> ct;
            std::vector<std::vector<std::uint32_t>> around;  // triangles per garment vertex
            std::set<std::pair<std::uint32_t, std::uint32_t>> open;
            {
                std::map<std::pair<std::uint32_t, std::uint32_t>, int> edges;
                for (auto* s : nif.GetShapes()) {
                    if (s == body) continue;
                    const auto base = static_cast<std::uint32_t>(cv.size());
                    const auto v = GlobalVerts(nif, s);
                    cv.insert(cv.end(), v.begin(), v.end());
                    std::vector<nifly::Triangle> tris;
                    s->GetTriangles(tris);
                    for (const auto& t : tris) {
                        const std::array<std::uint32_t, 3> g{base + t.p1, base + t.p2, base + t.p3};
                        ct.push_back(g);
                        for (int e = 0; e < 3; ++e) ++edges[std::minmax(g[e], g[(e + 1) % 3])];
                    }
                }
                for (const auto& [e, c] : edges)
                    if (c == 1) open.insert(e);
                around.resize(cv.size());
                for (std::uint32_t t = 0; t < ct.size(); ++t)
                    for (const auto i : ct[t]) around[i].push_back(t);
            }
            tipHigh = -1e9f;
            tipsAbove = 0;
            if (!cv.empty()) {
                const PointIndex index(cv);
                for (const auto b : tips) {
                    if (b >= bv.size()) continue;
                    const auto& p = bv[b];
                    float best = 1e9f, h = 0.0f;
                    bool onOpen = false;
                    for (const auto i : index.Nearest(p, 6))
                        for (const auto t : around[i]) {
                            // Counter-clockwise as seen from outside the body.
                            std::array<std::uint32_t, 3> I = ct[t];
                            auto n = (cv[I[1]] - cv[I[0]]).cross(cv[I[2]] - cv[I[0]]);
                            if (n.length() < 1e-9f) continue;
                            if (n.dot(bn[b]) < 0) std::swap(I[1], I[2]), n = n * -1.0f;
                            n = n / n.length();
                            // Closest point: in the triangle, else on the first edge it lies outside of.
                            const auto q = p - n * (p - cv[I[0]]).dot(n);
                            Vector3 c = q;
                            int edge = -1;
                            for (int e = 0; e < 3 && edge < 0; ++e) {
                                const auto& x = cv[I[e]];
                                const auto ab = cv[I[(e + 1) % 3]] - x;
                                if (ab.cross(q - x).dot(n) >= 0) continue;
                                c = x + ab * std::clamp((p - x).dot(ab) / ab.dot(ab), 0.0f, 1.0f);
                                edge = e;
                            }
                            if ((p - c).length() >= best) continue;
                            best = (p - c).length();
                            h = (p - c).dot(n);
                            onOpen = edge >= 0 && open.contains(std::minmax(I[edge], I[(edge + 1) % 3]));
                        }
                    if (onOpen || best > 2.0f) continue;
                    tipHigh = std::max(tipHigh, h);
                    if (h > 0.0f) ++tipsAbove;
                }
            }
            if (report && tipHigh > -1e8f)
                std::printf("  nipple tips (%zu vertices): highest %.2f over the garment, %zu above it\n", tips.size(), tipHigh, tipsAbove);
            for (auto* s : nif.GetShapes()) {
                if (s == body) continue;
                const auto gv = GlobalVerts(nif, s);
                const auto ds = SignedDistances(gv, bv, bn);
                std::map<int, std::size_t> band;
                for (std::size_t i = 0; i < ds.size(); ++i)
                    if (ds[i] < -0.1f) ++n, ++band[static_cast<int>(std::floor(gv[i].z / 10.0f)) * 10];
                if (report) {
                    std::printf("  %s inside by height:", s->name.get().c_str());
                    for (const auto& [z, c] : band) std::printf("  z%d: %zu", z, c);
                    std::printf("\n");
                }
            }
            return n;
        };
        std::printf("at rest:\n");
        const auto base = inside({}, true);
        if (preset) {
            for (const auto& p : ReadPresets(a.positional[2])) {
                std::map<std::string, float> values;
                for (const auto& [k, v] : p.smallValues) values[k] += v * (1.0f - value);
                for (const auto& [k, v] : p.bigValues) values[k] += v * value;
                std::printf("preset %s at weight %.2f:\n", p.name.c_str(), value);
                std::printf("  %zu inside (at rest %zu)\n", inside(values, true), base);
            }
            if (!a.save.empty() && nif.Save(a.save) != 0) throw std::runtime_error("cannot save " + a.save.string());
            return 0;
        }
        std::set<std::string> names;
        for (const auto& ts : tri)
            for (const auto& m : ts.morphs) names.insert(m.name);
        std::vector<std::pair<std::size_t, std::string>> rows;
        for (const auto& name : names) rows.emplace_back(inside({{name, value}}, false), name);
        std::ranges::sort(rows, std::greater{});
        std::printf("inside the body deeper than 0.1 at rest: %zu; per morph at %.2f, worst first:\n", base, value);
        for (std::size_t i = 0; i < rows.size() && i < 25; ++i) std::printf("  %6zu  %s\n", rows[i].first, rows[i].second.c_str());
        return 0;
    }

    // Head-bone space surface of a head nif's largest shape.
    HeadSurface Surface(nifly::NifFile& nif) {
        auto* shape = LargestShape(nif);
        std::vector<nifly::Triangle> tris;
        if (!shape || !shape->GetTriangles(tris)) throw std::runtime_error("a head nif has no triangle shape");
        auto verts = HeadBoneVerts(nif, shape);
        if (verts.empty()) throw std::runtime_error("a head is not skinned to the head bone");
        return HeadSurface(std::move(verts), tris);
    }

    // Calibration for Spec E: fits every shape of a head part nif from the vanilla head onto the UBE head and writes it.
    // Everything in head-bone space. near = vertices closer than fadeEnd to the vanilla head; sitErr = mean over them
    // of |height over the UBE head - height over the vanilla head|: 0 means the part sits on the UBE head exactly as
    // on the vanilla head.
    int HeadFitCmd(const Args& a) {
        if (a.positional.size() != 4 && a.positional.size() != 6 && a.positional.size() != 7) return Usage();
        const float fadeStart = a.positional.size() >= 6 ? std::stof(a.positional[4]) : 2.0f;
        const float fadeEnd = a.positional.size() >= 6 ? std::stof(a.positional[5]) : 6.0f;
        const int smooth = a.positional.size() == 7 ? std::stoi(a.positional[6]) : 0;
        nifly::NifFile vanillaNif, ubeNif, part;
        for (auto [nif, path] : {std::pair{&vanillaNif, &a.positional[0]}, std::pair{&ubeNif, &a.positional[1]},
                                 std::pair{&part, &a.positional[2]}}) {
            if (nif->Load(*path) != 0) throw std::runtime_error("cannot load " + *path);
        }
        const auto vanilla = Surface(vanillaNif);
        auto clock = std::chrono::steady_clock::now();
        const auto ms = [&clock] {
            const auto now = std::chrono::steady_clock::now();
            const double d = std::chrono::duration<double, std::milli>(now - clock).count();
            clock = now;
            return d;
        };
        const auto ube = Surface(ubeNif);
        std::printf("UBE head surface %.1f ms\n", ms());
        // Hair (smooth rounds) is fitted on evened heads with the real UBE skin as guard, as in game.
        std::optional<HeadSurface> vanillaEven, ubeEven;
        if (smooth > 0) {
            vanillaEven.emplace(EvenHead(vanilla.Points(), vanilla.Triangles()), vanilla.Triangles());
            ubeEven.emplace(EvenHead(ube.Points(), ube.Triangles()), ube.Triangles());
            std::printf("evened heads %.1f ms\n", ms());
        }
        std::printf("fade %.2f..%.2f\n%-40s %7s %7s %12s %12s %10s\n", fadeStart, fadeEnd, "shape", "verts", "near",
                    "sitErr(ube)", "sitErr(fit)", "maxOffset");
        for (auto* s : part.GetShapes()) {
            auto verts = HeadBoneVerts(part, s);
            if (verts.empty()) {
                std::printf("%-40s not skinned to the head bone, skipped\n", s->name.get().c_str());
                continue;
            }
            std::vector<nifly::Triangle> tris;
            s->GetTriangles(tris);
            const auto real = MeasurePart(vanilla, verts, tris);
            ms();
            const auto offsets = smooth > 0 ? FitPart(*ubeEven, MeasurePart(*vanillaEven, verts, tris), verts, fadeStart, fadeEnd, smooth, &ube)
                                            : FitPart(ube, real, verts, fadeStart, fadeEnd);
            const double fitMs = ms();
            const auto original = verts;
            std::size_t n = 0, under = 0;
            double before = 0.0, after = 0.0;
            float maxOffset = 0.0f;
            for (std::size_t i = 0; i < verts.size(); ++i) {
                const float h = real.verts[i];
                const float unfitted = ube.Height(verts[i]);
                maxOffset = std::max(maxOffset, offsets[i].length());
                verts[i] += offsets[i];
                if (std::isnan(h) || std::isnan(unfitted) || std::fabs(h) >= fadeEnd) continue;  // open edges stay
                ++n;
                before += std::fabs(unfitted - h);
                const float fitted = ube.Height(verts[i]);
                after += std::isnan(fitted) ? 0.0 : std::fabs(fitted - h);
                if (h > 0.0f && fitted < 0.0f) ++under;
            }
            // poke: points inside the triangles (a 1/5 barycentric grid, other points than the fit's) less than
            // fadeStart above the vanilla head that end up under the UBE skin.
            std::size_t above = 0, poked = 0;
            for (const auto& t : tris) {
                for (int i = 0; i <= 5; ++i) {
                    for (int j = 0; i + j <= 5; ++j) {
                        const int k = 5 - i - j;
                        if (i == 5 || j == 5 || k == 5) continue;
                        const auto at = [&](const std::vector<Vector3>& p) {
                            return (p[t.p1] * static_cast<float>(i) + p[t.p2] * static_cast<float>(j) + p[t.p3] * static_cast<float>(k)) / 5.0f;
                        };
                        const float h = vanilla.Height(at(original));
                        if (!(h > 0.0f && h < fadeStart)) continue;
                        ++above;
                        if (ube.Height(at(verts)) < 0.0f) ++poked;
                    }
                }
            }
            std::printf("%-40s %7zu %7zu %12.4f %12.4f %10.4f  under %zu  poke %zu/%zu  fit %.1f ms\n", s->name.get().c_str(),
                        verts.size(), n, n ? before / n : 0.0, n ? after / n : 0.0, maxOffset, under, poked, above, fitMs);
            SetHeadBoneVerts(part, s, verts);
        }
        if (part.Save(a.positional[3]) != 0) throw std::runtime_error("cannot save " + a.positional[3]);
        return 0;
    }

    // Moves a FaceGen TRI's base and morph deltas into head-bone space. The engine applies a TRI by vertex index to its
    // nif's largest shape, so the base becomes that shape's points; the TRI's own may differ a little (Expressive Facial
    // Animation was made on another vanilla head, up to 1.2 units off). The skin to head-bone transform may rotate a
    // little (the vanilla head), so deltas turn with it. Returns that transform for TriMorphsBack.
    nifly::MatTransform TriToHeadBone(const std::string& nifPath, FaceTri& tri) {
        constexpr float kMaxOff = 2.0f;
        nifly::NifFile nif;
        if (nif.Load(nifPath) != 0) throw std::runtime_error("cannot load " + nifPath);
        auto* shape = LargestShape(nif);
        const auto* skin = shape ? nif.GetVertsForShape(shape) : nullptr;
        nifly::MatTransform toBone;
        if (!skin || !nif.GetShapeTransformSkinToBone(shape, kHeadBone, toBone))
            throw std::runtime_error(nifPath + ": no shape skinned to the head bone");
        if (skin->size() != tri.verts.size()) throw std::runtime_error(nifPath + ": vertex count differs from its TRI");
        for (std::size_t i = 0; i < tri.verts.size(); ++i) {
            const auto off = tri.verts[i].DistanceTo((*skin)[i]);
            if (off > kMaxOff)
                throw std::runtime_error(std::format("{}: its TRI is not in the same vertex order (vertex {} is {:.3f} off)", nifPath, i, off));
            tri.verts[i] = toBone.ApplyTransform((*skin)[i]);
        }
        for (auto& m : tri.morphs)
            for (auto& d : m.deltas) d = toBone.ApplyTransformToDiff(d);
        return toBone;
    }

    void TriMorphsBack(FaceTri& tri, const nifly::MatTransform& toBone) {
        const auto toSkin = toBone.InverseTransform();
        for (auto& m : tri.morphs)
            for (auto& d : m.deltas) d = toSkin.ApplyTransformToDiff(d);
    }

    bool IsExpressionMorph(const std::string& name) { return name.starts_with("Dialogue") || name.starts_with("Mood"); }

    float LargestMove(const std::vector<Vector3>& deltas) {
        float most = 0.0f;
        for (const auto& d : deltas) most = std::max(most, d.length());
        return most;
    }

    // STATUS.md item 30: expressions on the UBE head. The tester's choice: happy and surprised come from a
    // vanilla-topology head (Expressive Facial Animation), every UBE vertex taking the delta at its closest vanilla point
    // facing the same way; the other Dialogue/Mood morphs stay UBE's. Parts (brows first, then lashes, mouth, eye rims)
    // keep their own UBE morph plus the change of the UBE head under them, fading off the skin. Then the brows reach at
    // least vanilla strength in surprise (0.80) and brow raise (0.41): such a morph is scaled on the head and every part
    // alike, so nothing parts from the skin. Blink, phoneme, look and combat morphs stay UBE's. Writes the TRIs under
    // <out dir> with their file names.
    int ExpressionsCmd(const Args& a) {
        if (a.positional.size() < 7 || (a.positional.size() - 5) % 2 != 0) return Usage();
        constexpr float kMinDot = 0.3f, kFadeStart = 0.3f, kFadeEnd = 1.0f, kMaxScale = 3.0f;
        constexpr std::size_t kNearest = 16;
        constexpr std::array<std::string_view, 2> kTake{"Happy", "Surprise"};
        constexpr std::array<std::pair<std::string_view, float>, 2> kBrowFloor{{{"Surprise", 0.80f}, {"BrowUp", 0.41f}}};
        const auto has = [](const std::string& name, std::string_view word) { return name.find(word) != std::string::npos; };
        const std::filesystem::path outDir = a.positional[4];
        std::filesystem::create_directories(outDir);
        auto vanillaTri = ReadFaceTri(a.positional[1]);
        auto ubeTri = ReadFaceTri(a.positional[3]);
        TriToHeadBone(a.positional[0], vanillaTri);
        const auto ubeToBone = TriToHeadBone(a.positional[2], ubeTri);
        const auto& vanillaBase = vanillaTri.verts;
        const auto& ubeBase = ubeTri.verts;
        const HeadSurface vanilla(vanillaBase, vanillaTri.tris), ube(ubeBase, ubeTri.tris);

        std::vector<HeadBinding> bind(ubeBase.size());
        std::vector<float> gap(ubeBase.size());
        for (std::size_t i = 0; i < ubeBase.size(); ++i) {
            Vector3 n;
            ube.Height(ubeBase[i], &n);
            bind[i] = vanilla.BindFacing(ubeBase[i], n, kMinDot, kNearest);
            const auto& f = vanillaTri.tris[bind[i].tri];
            gap[i] = (vanillaBase[f.p1] * bind[i].w[0] + vanillaBase[f.p2] * bind[i].w[1] + vanillaBase[f.p3] * bind[i].w[2]).DistanceTo(ubeBase[i]);
        }
        auto sorted = gap;
        std::ranges::sort(sorted);
        std::printf("UBE head %zu verts -> vanilla head %zu verts; gap to the bound point p50 %.3f p90 %.3f p99 %.3f max %.3f\n",
                    ubeBase.size(), vanillaBase.size(), sorted[sorted.size() / 2], sorted[sorted.size() * 9 / 10],
                    sorted[sorted.size() * 99 / 100], sorted.back());

        // Head: the taken morphs, keeping UBE's own for the parts.
        const std::vector<Vector3> zero(vanillaBase.size());
        std::map<std::string, std::vector<Vector3>> before;  // name -> UBE's own head morph
        for (auto& m : ubeTri.morphs) {
            if (!IsExpressionMorph(m.name) || std::ranges::none_of(kTake, [&](auto w) { return has(m.name, w); })) continue;
            const auto src = std::ranges::find(vanillaTri.morphs, m.name, &FaceMorph::name);
            if (src == vanillaTri.morphs.end()) throw std::runtime_error("vanilla TRI lacks " + m.name);
            before[m.name] = m.deltas;
            // Per vertex the stronger of the two, blended smoothly: Expressive's smile does not lift the brows, UBE's
            // does, and that lift stays.
            const auto taken = FollowHead(bind, vanillaTri.tris, zero, src->deltas);
            for (std::size_t i = 0; i < taken.size(); ++i) {
                const float e = taken[i].length() * taken[i].length(), u = m.deltas[i].length() * m.deltas[i].length();
                const float w = e + u > 0.0f ? e / (e + u) : 0.0f;
                m.deltas[i] = taken[i] * w + m.deltas[i] * (1.0f - w);
            }
        }

        // Parts follow the head's change.
        struct Part {
            std::filesystem::path file;
            FaceTri tri;
            nifly::MatTransform toBone;
        };
        std::vector<Part> parts;
        for (std::size_t p = 5; p < a.positional.size(); p += 2) {
            Part part{a.positional[p + 1], ReadFaceTri(a.positional[p + 1]), {}};
            part.toBone = TriToHeadBone(a.positional[p], part.tri);
            std::vector<HeadBinding> partBind;
            std::size_t follow = 0;
            for (const auto& v : part.tri.verts) {
                partBind.push_back(ube.Bind(v, kFadeStart, kFadeEnd));
                follow += partBind.back().follow > 0.0f;
            }
            for (auto& m : part.tri.morphs) {
                const auto it = before.find(m.name);
                if (it == before.end()) continue;
                const auto now = std::ranges::find(ubeTri.morphs, m.name, &FaceMorph::name);
                const auto add = FollowHead(partBind, ubeTri.tris, it->second, now->deltas);
                for (std::size_t i = 0; i < add.size(); ++i) m.deltas[i] += add[i];
            }
            std::printf("%-30s %6zu verts, %6zu follow the head\n", part.file.filename().string().c_str(), part.tri.verts.size(), follow);
            parts.push_back(std::move(part));
        }

        // Brow floors: one factor per morph, from the brows (the first part), on the head and every part.
        std::printf("%-20s %5s %9s %9s %9s %9s %6s\n", "morph", "from", "head old", "head new", "brows", "brows new", "scale");
        for (auto& m : ubeTri.morphs) {
            const bool taken = before.contains(m.name);
            const auto floor = std::ranges::find_if(kBrowFloor, [&](const auto& f) { return has(m.name, f.first); });
            if (!IsExpressionMorph(m.name) && floor == kBrowFloor.end()) continue;
            const auto& browMorphs = parts.front().tri.morphs;
            const auto brow = std::ranges::find(browMorphs, m.name, &FaceMorph::name);
            const float browMove = brow != browMorphs.end() ? LargestMove(brow->deltas) : 0.0f;
            const float headOld = LargestMove(taken ? before[m.name] : m.deltas);
            float scale = 1.0f;
            if (floor != kBrowFloor.end() && browMove > 0.0f && browMove < floor->second) {
                scale = std::min(floor->second / browMove, kMaxScale);
                for (auto& d : m.deltas) d *= scale;
                for (auto& part : parts) {
                    const auto pm = std::ranges::find(part.tri.morphs, m.name, &FaceMorph::name);
                    if (pm == part.tri.morphs.end()) continue;
                    for (auto& d : pm->deltas) d *= scale;
                }
            }
            std::printf("%-20s %5s %9.2f %9.2f %9.2f %9.2f %6.2f\n", m.name.c_str(), taken ? "expr" : "ube", headOld,
                        LargestMove(m.deltas), browMove, browMove * scale, scale);
        }

        auto ubeOut = ubeTri;
        TriMorphsBack(ubeOut, ubeToBone);
        WriteFaceTri(outDir / std::filesystem::path(a.positional[3]).filename(), ubeOut);
        for (auto& part : parts) {
            TriMorphsBack(part.tri, part.toBone);
            WriteFaceTri(outDir / part.file.filename(), part.tri);
        }
        return 0;
    }
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return Usage();
    try {
        const auto args = Parse(argc, argv);
        const std::string cmd = argv[1];
        if (cmd == "inspect") return Inspect(args);
        if (cmd == "bones") return BonesCmd(args);
        if (cmd == "morphclip") return MorphClipCmd(args);
        if (cmd == "refsign") return RefSign(args);
        if (cmd == "softbody-check") return SoftbodyCheck(args);
        if (cmd == "convert") return ConvertCmd(args);
        if (cmd == "compare") return CompareCmd(args);
        if (cmd == "eyes") return EyesCmd(args);
        if (cmd == "clip") return ClipCmd(args);
        if (cmd == "headfit") return HeadFitCmd(args);
        if (cmd == "expressions") return ExpressionsCmd(args);
        if (cmd == "dryrun") return DryRun(argc, argv);
        if (cmd == "prebuild") return Prebuild(argc, argv);
        if (cmd == "morphs") return Morphs(argc, argv);
        return Usage();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
