// Audit the GT Softbody UBE-Necoco BodySlide assets supplied by the user.
#include "ubeconv.h"

#include <tinyxml2.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace {
    namespace fs = std::filesystem;

    constexpr const char* kReferenceTemplate = "RefTemplates/SoftbodyUBE.xml";
    constexpr const char* kTargetOsp = "SliderSets/GT_Softbody (UBE-Necoco).osp";
    constexpr const char* kTargetSet = "GT_Softbody (UBE-Necoco)";
    constexpr const char* kReferenceOsp = "SliderSets/Softbody Convert Reference (UBE-Necoco).osp";
    constexpr const char* kReferenceSet = "Softbody Convert Reference (UBE-Necoco)";
    constexpr const char* kBodyShape = "Softbody";

    const ubeconv::OspSet& FindSet(const std::vector<ubeconv::OspSet>& sets, const std::string& name) {
        const auto it = std::ranges::find(sets, name, &ubeconv::OspSet::name);
        if (it == sets.end()) throw std::runtime_error("BodySlide set not found: " + name);
        return *it;
    }

    std::size_t DataCount(const ubeconv::OspSet& set) {
        std::size_t count = 0;
        for (const auto& slider : set.sliders) count += slider.data.size();
        return count;
    }

    void PrintSet(const char* label, const fs::path& osp, const ubeconv::OspSet& set) {
        std::printf("\n[%s]\n  OSP: %s\n  Set: %s\n  ShapeData folder: %s\n"
                    "  Source NIF: %s\n  Output: %s\\%s\n  Shapes: %zu\n  Sliders: %zu\n  OSD entries: %zu\n",
                    label, ubeconv::PathText(osp).c_str(), set.name.c_str(), set.dataFolder.c_str(),
                    set.sourceFile.c_str(), set.outputPath.c_str(), set.outputFile.c_str(), set.shapes.size(),
                    set.sliders.size(), DataCount(set));
        for (const auto& shape : set.shapes)
            std::printf("    shape: %-28s data folder: %s\n", shape.name.c_str(),
                        shape.dataFolder.empty() ? "(set folder)" : shape.dataFolder.c_str());
    }

    void PrintBody(const char* label, const ubeconv::SliderBody& body) {
        std::unordered_set<std::string> boneNames;
        std::size_t weightedVertices = 0;
        std::size_t weightEntries = 0;
        for (const auto& weights : body.weights) {
            if (!weights.empty()) ++weightedVertices;
            for (const auto& [bone, weight] : weights) {
                if (bone < body.bones.size()) boneNames.insert(body.bones[bone]);
                if (weight > 0.0f) ++weightEntries;
            }
        }
        std::printf("\n[%s]\n  Shape: %s\n  NIF: %s\n  Vertices: %zu\n  Triangles: %zu\n"
                    "  Morph sliders: %zu\n  Skeleton bones: %zu\n  Weighted vertices: %zu\n"
                    "  Weight entries: %zu\n  Neck seam vertices: %zu\n  BodySlide default sliders: %zu\n",
                    label, body.shape.c_str(), ubeconv::PathText(body.nif).c_str(), body.base.size(),
                    body.tris.size(), body.sliders.size(), boneNames.size(), weightedVertices, weightEntries,
                    body.neck.size(), body.defaults.size());
        for (const auto& [name, values] : body.defaults)
            std::printf("    default: %s (_0 %.3f, _1 %.3f)\n", name.c_str(), values[0], values[1]);
        std::vector<std::string> sorted(boneNames.begin(), boneNames.end());
        std::ranges::sort(sorted);
        for (const auto& bone : sorted) std::printf("    bone: %s\n", bone.c_str());
    }

    using TriangleKey = std::array<std::uint32_t, 3>;
    using PerVertexWeights = std::vector<std::unordered_map<std::string, float>>;

    std::vector<TriangleKey> TriangleKeys(const std::vector<nifly::Triangle>& tris) {
        std::vector<TriangleKey> keys;
        keys.reserve(tris.size());
        for (const auto& tri : tris) {
            TriangleKey key{tri.p1, tri.p2, tri.p3};
            std::ranges::sort(key);
            keys.push_back(key);
        }
        std::ranges::sort(keys);
        return keys;
    }

    PerVertexWeights ExpectedWeights(const ubeconv::SliderBody& body) {
        PerVertexWeights out(body.weights.size());
        for (std::size_t v = 0; v < body.weights.size(); ++v) {
            for (const auto& [bone, weight] : body.weights[v]) {
                if (bone < body.bones.size() && weight > 0.0f)
                    out[v][body.bones[bone]] += weight;
            }
        }
        return out;
    }

    PerVertexWeights BuiltWeights(nifly::NifFile& nif, nifly::NiShape* shape,
                                  const std::vector<std::string>& bones, std::size_t vertexCount) {
        PerVertexWeights out(vertexCount);
        for (std::size_t b = 0; b < bones.size(); ++b) {
            std::unordered_map<std::uint16_t, float> weights;
            nif.GetShapeBoneWeights(shape, static_cast<std::uint32_t>(b), weights);
            for (const auto& [vertex, weight] : weights) {
                if (vertex < out.size() && weight > 0.0f) out[vertex][bones[b]] += weight;
            }
        }
        return out;
    }

    bool InspectBuiltShape(const char* label, const fs::path& file,
                           const ubeconv::SliderBody& expected, int variant) {
        nifly::NifFile nif;
        if (nif.Load(file) != 0) throw std::runtime_error("cannot load built NIF: " + ubeconv::PathText(file));

        std::vector<nifly::NiShape*> matches;
        for (auto* candidate : nif.GetShapes())
            if (candidate->name.get() == expected.shape) matches.push_back(candidate);

        std::printf("\n[%s / %s]\n  File: %s\n", label, expected.shape.c_str(),
                    ubeconv::PathText(file).c_str());
        if (matches.size() != 1) {
            std::printf("  Shape matches: %zu (expected exactly one); %s\n",
                        matches.size(), matches.empty() ? "shape missing" : "duplicate shape names");
            return false;
        }

        auto* shape = matches.front();
        const auto actual = ubeconv::GlobalVerts(nif, shape);
        const auto defaults = ubeconv::DefaultShape(expected, variant);
        std::vector<nifly::Triangle> actualTris;
        const bool gotTriangles = shape->GetTriangles(actualTris);
        std::vector<std::string> actualBones;
        nif.GetShapeBoneList(shape, actualBones);

        std::printf("  Vertices: %zu / %zu expected\n  Triangles: %zu / %zu expected\n",
                    actual.size(), defaults.size(), actualTris.size(), expected.tris.size());

        bool pass = true;
        if (actual.size() != defaults.size()) {
            std::printf("  Position check: FAIL (vertex count differs; index comparison skipped)\n");
            pass = false;
        } else {
            double sum = 0.0;
            float maximum = 0.0f;
            for (std::size_t i = 0; i < actual.size(); ++i) {
                const float d = actual[i].DistanceTo(defaults[i]);
                sum += d;
                maximum = std::max(maximum, d);
            }
            const double mean = actual.empty() ? 0.0 : sum / static_cast<double>(actual.size());
            constexpr float kPositionTolerance = 0.001f;
            const bool positionsOk = maximum <= kPositionTolerance;
            std::printf("  Default _%d positions: mean delta %.6f, max %.6f (tolerance %.3f): %s\n",
                        variant, mean, maximum, kPositionTolerance, positionsOk ? "PASS" : "FAIL");
            pass = pass && positionsOk;
        }

        if (!gotTriangles) {
            std::printf("  Triangle check: FAIL (NIF shape has no readable triangle list)\n");
            pass = false;
        } else {
            const auto expectedKeys = TriangleKeys(expected.tris);
            const auto actualKeys = TriangleKeys(actualTris);
            const bool trianglesOk = expectedKeys == actualKeys;
            std::printf("  Triangle topology: %s\n", trianglesOk ? "PASS (same indexed faces)" : "FAIL (face/index set differs)");
            pass = pass && trianglesOk;
        }

        std::unordered_set<std::string> actualBoneSet(actualBones.begin(), actualBones.end());
        std::vector<std::string> missingBones;
        for (const auto& bone : expected.bones)
            if (!actualBoneSet.contains(bone)) missingBones.push_back(bone);
        std::printf("  Bones: %zu actual / %zu expected; missing expected bones: %zu\n",
                    actualBones.size(), expected.bones.size(), missingBones.size());
        for (const auto& bone : missingBones) std::printf("    missing bone: %s\n", bone.c_str());
        pass = pass && missingBones.empty();

        if (actual.size() == defaults.size()) {
            const auto expectedWeights = ExpectedWeights(expected);
            const auto actualWeights = BuiltWeights(nif, shape, actualBones, actual.size());
            std::size_t expectedWeighted = 0, actualWeighted = 0, differingVertices = 0;
            std::size_t expectedEntries = 0, actualEntries = 0;
            float maximumWeightDelta = 0.0f;
            constexpr float kWeightTolerance = 0.0001f;
            for (std::size_t v = 0; v < actual.size(); ++v) {
                if (!expectedWeights[v].empty()) ++expectedWeighted;
                if (!actualWeights[v].empty()) ++actualWeighted;
                expectedEntries += expectedWeights[v].size();
                actualEntries += actualWeights[v].size();
                bool differs = false;
                for (const auto& [bone, weight] : expectedWeights[v]) {
                    const auto it = actualWeights[v].find(bone);
                    const float actualWeight = it == actualWeights[v].end() ? 0.0f : it->second;
                    const float delta = std::abs(weight - actualWeight);
                    maximumWeightDelta = std::max(maximumWeightDelta, delta);
                    differs = differs || delta > kWeightTolerance;
                }
                for (const auto& [bone, weight] : actualWeights[v]) {
                    if (expectedWeights[v].contains(bone)) continue;
                    maximumWeightDelta = std::max(maximumWeightDelta, std::abs(weight));
                    differs = differs || weight > kWeightTolerance;
                }
                if (differs) ++differingVertices;
            }
            const bool weightsOk = differingVertices == 0;
            std::printf("  Weights: expected %zu weighted vertices / %zu entries; built %zu / %zu\n"
                        "  Maximum per-bone weight delta: %.6f (tolerance %.4f); differing vertices: %zu: %s\n",
                        expectedWeighted, expectedEntries, actualWeighted, actualEntries,
                        maximumWeightDelta, kWeightTolerance, differingVertices, weightsOk ? "PASS" : "FAIL");
            pass = pass && weightsOk;
        } else {
            std::printf("  Weight check: SKIPPED (vertex count mismatch)\n");
            pass = false;
        }

        std::printf("  Shape result: %s\n", pass ? "PASS" : "FAIL");
        return pass;
    }

    bool InspectBuiltSet(const char* label, const fs::path& file,
                         const std::vector<const ubeconv::SliderBody*>& shapes, int variant) {
        std::printf("\n========== %s ==========\n", label);
        nifly::NifFile inventory;
        if (inventory.Load(file) != 0)
            throw std::runtime_error("cannot load built NIF: " + ubeconv::PathText(file));
        const auto actualShapes = inventory.GetShapes();
        std::printf("  NIF Shape inventory (%zu):", actualShapes.size());
        for (const auto* actualShape : actualShapes)
            std::printf(" %s", actualShape->name.get().c_str());
        std::printf("\n");
        bool pass = true;
        for (const auto* shape : shapes)
            pass = InspectBuiltShape(label, file, *shape, variant) && pass;
        std::printf("\n[%s result] %s (%zu target shapes checked)\n",
                    label, pass ? "PASS" : "FAIL", shapes.size());
        return pass;
    }

    bool CheckUbeBodyTopology(const std::vector<fs::path>& roots, const ubeconv::SoftbodyAssets& softbody) {
        std::printf("\n[UBE torso / GT Softbody subset-map compatibility]\n");
        try {
            const auto ube = ubeconv::LoadAssets(roots);
            const auto sameVertices = ube->torso.base.size() == softbody.body.base.size();
            const auto sameTriangles = TriangleKeys(ube->torso.tris) == TriangleKeys(softbody.body.tris);
            std::printf("  UBE torso: %zu vertices, %zu triangles\n",
                        ube->torso.base.size(), ube->torso.tris.size());
            std::printf("  GT Softbody: %zu vertices, %zu triangles\n",
                        softbody.body.base.size(), softbody.body.tris.size());
            std::printf("  Full vertex counts identical: %s (not required)\n", sameVertices ? "yes" : "no");
            std::printf("  Full indexed triangle topology identical: %s (not required)\n", sameTriangles ? "yes" : "no");

            const auto map = ubeconv::DeriveSoftbodyBodyKeepMap(
                ube->torso.base, ube->torso.tris, softbody.body.base, softbody.body.tris);
            const auto mapped = static_cast<std::size_t>(std::ranges::count_if(
                map, [](std::int32_t value) { return value >= 0; }));
            const auto targetOnly = map.size() - mapped;
            double distanceSum = 0.0;
            float maximumDistance = 0.0f;
            for (const auto& vertex : ube->torso.base) {
                const float distance = softbody.bodyIndex.NearestDistance(vertex);
                distanceSum += distance;
                maximumDistance = std::max(maximumDistance, distance);
            }
            const double meanDistance = ube->torso.base.empty()
                ? 0.0 : distanceSum / static_cast<double>(ube->torso.base.size());
            std::printf("  UBE vertices mapped uniquely into GT Softbody: %zu / %zu\n",
                        mapped, ube->torso.base.size());
            std::printf("  Vertex match distance: mean %.6f, max %.6f (limit 1.000000)\n",
                        meanDistance, maximumDistance);
            std::printf("  GT-only vertices retained: %zu\n", targetOnly);
            std::printf("  Body cut-map compatibility: PASS - UBE triangles are an exact vertex-subset of GT Softbody\n");
            return true;
        } catch (const std::exception& ex) {
            std::printf("  Body cut-map compatibility: FAIL - %s\n", ex.what());
            return false;
        }
    }

    void CompareBodyBases(const ubeconv::SliderBody& target, const ubeconv::SliderBody& reference) {
        std::printf("\n[Target body / reference-body comparison]\n");
        if (target.base.size() != reference.base.size()) {
            std::printf("  Topology differs: target %zu vertices, reference %zu vertices; index comparison skipped.\n",
                        target.base.size(), reference.base.size());
            return;
        }
        double sum = 0.0;
        float maximum = 0.0f;
        for (std::size_t i = 0; i < target.base.size(); ++i) {
            const float d = target.base[i].DistanceTo(reference.base[i]);
            sum += d;
            maximum = std::max(maximum, d);
        }
        const double mean = target.base.empty() ? 0.0 : sum / static_cast<double>(target.base.size());
        std::printf("  Same vertex count: yes\n  Mean same-index distance: %.6f\n  Max same-index distance: %.6f\n",
                    mean, maximum);
    }
}  // namespace

int SoftbodyAudit(int argc, char** argv) {
    std::vector<fs::path> roots;
    fs::path built0, built1, builtTri;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--root" && i + 1 < argc) {
            roots.emplace_back(argv[++i]);
        } else if (arg == "--built0" && i + 1 < argc) {
            built0 = argv[++i];
        } else if (arg == "--built1" && i + 1 < argc) {
            built1 = argv[++i];
        } else if (arg == "--builtTri" && i + 1 < argc) {
            builtTri = argv[++i];
        } else {
            throw std::invalid_argument("softbody-audit: unknown or incomplete option: " + arg);
        }
    }
    if (roots.empty()) {
        std::fprintf(stderr,
                     "usage: ubeconv-cli softbody-audit --root <BodySlide directory> [--root <additional BodySlide directory> ...] [--built0 <femalebody_tangent_0.nif>] [--built1 <femalebody_tangent_1.nif>] [--builtTri <femalebody_tangent.tri>]\n");
        return 2;
    }

    const auto refTemplate = ubeconv::Resolve(roots, kReferenceTemplate);
    tinyxml2::XMLDocument refDoc;
    if (refDoc.LoadFile(ubeconv::PathText(refTemplate).c_str()) != tinyxml2::XML_SUCCESS)
        throw std::runtime_error("cannot parse " + ubeconv::PathText(refTemplate));
    const auto* templateNode = refDoc.RootElement() ? refDoc.RootElement()->FirstChildElement("Template") : nullptr;
    if (!templateNode) throw std::runtime_error("SoftbodyUBE.xml has no Template entry");

    const char* templateSource = templateNode->Attribute("sourcefile");
    const char* templateSet = templateNode->Attribute("set");
    const char* templateName = templateNode->GetText();
    std::printf("[Reference template]\n  File: %s\n  Name: %s\n  Source: %s\n  Set: %s\n  loadAll: %s\n",
                ubeconv::PathText(refTemplate).c_str(), templateName ? templateName : "(unnamed)",
                templateSource ? templateSource : "(missing)", templateSet ? templateSet : "(missing)",
                templateNode->Attribute("loadAll") ? templateNode->Attribute("loadAll") : "(default)");

    const auto targetPath = ubeconv::Resolve(roots, kTargetOsp);
    const auto referencePath = ubeconv::Resolve(roots, kReferenceOsp);
    const auto targetSets = ubeconv::ReadOsp(targetPath);
    const auto referenceSets = ubeconv::ReadOsp(referencePath);
    const auto& targetSet = FindSet(targetSets, kTargetSet);
    const auto& referenceSet = FindSet(referenceSets, kReferenceSet);
    PrintSet("GT Softbody UBE-Necoco target", targetPath, targetSet);
    PrintSet("Softbody UBE-Necoco conversion reference", referencePath, referenceSet);

    if (templateSource && templateSet) {
        std::string normalized = templateSource;
        std::ranges::replace(normalized, '\\', '/');
        const auto expected = fs::path(kReferenceOsp).generic_string();
        if (normalized != expected || templateSet != std::string(kReferenceSet))
            throw std::runtime_error("SoftbodyUBE.xml does not point to the expected UBE-Necoco conversion reference");
    }

    const auto profile = ubeconv::LoadSoftbodyAssets(roots);
    const bool ubeBodyTopologyOk = CheckUbeBodyTopology(roots, *profile);
    PrintBody("Built body target shape", profile->body);
    PrintBody("Conversion-reference Softbody shape", profile->referenceBody);
    CompareBodyBases(profile->body, profile->referenceBody);

    std::printf("\n[Target auxiliary shapes]\n");
    for (const auto& [name, body] : profile->auxiliary) PrintBody(name.c_str(), body);

    std::printf("\n[Reference auxiliary shapes]\n");
    for (const auto& [name, body] : profile->referenceAuxiliary) PrintBody(name.c_str(), body);

    std::printf("\n[Conversion-only reference parts]\n");
    for (const auto& [name, body] : profile->referenceParts) PrintBody(name.c_str(), body);

    std::printf("\n[Morph surface profile]\n"
                "  Target surface: %zu vertices, %zu sliders\n"
                "  Reference surface: %zu vertices, %zu sliders\n"
                "  Reference-only sliders: %zu\n",
                profile->targetSurface.base.size(), profile->targetSurface.sliders.size(),
                profile->referenceSurface.base.size(), profile->referenceSurface.sliders.size(),
                profile->referenceOnlySliders.size());
    for (const auto& name : profile->referenceOnlySliders)
        std::printf("    reference-only: %s\n", name.c_str());
    for (const auto& name : profile->targetOnlySliders)
        std::printf("    target-only: %s (profile loader will reject this mismatch)\n", name.c_str());

    std::vector<const ubeconv::SliderBody*> targetShapes{&profile->body};
    for (const auto& [name, body] : profile->auxiliary) targetShapes.push_back(&body);
    bool builtOutputsOk = true;
    if (!built0.empty()) builtOutputsOk = InspectBuiltSet("Built weight 0", built0, targetShapes, 0) && builtOutputsOk;
    if (!built1.empty()) builtOutputsOk = InspectBuiltSet("Built weight 1", built1, targetShapes, 1) && builtOutputsOk;
    if (built0.empty() && built1.empty())
        std::printf("\n[Built output validation] No --built0/--built1 NIF supplied; output-shape validation not run.\n");

    bool builtTriOk = true;
    if (!builtTri.empty()) {
        try {
            const auto triShapes = ubeconv::ReadTri(builtTri);
            ubeconv::ValidateSoftbodyBodyTri(triShapes, *profile);
            std::size_t morphCount = 0;
            for (const auto& shape : triShapes) morphCount += shape.morphs.size();
            std::printf("\n[Built body TRI] PASS - %zu Shapes, %zu morphs validated: %s\n",
                        triShapes.size(), morphCount, ubeconv::PathText(builtTri).c_str());
        } catch (const std::exception& ex) {
            std::printf("\n[Built body TRI] FAIL - %s\n", ex.what());
            builtTriOk = false;
        }
    } else {
        std::printf("\n[Built body TRI] Not supplied; TRI validation not run.\n");
    }

    std::printf("\n[Audit complete]\n"
                "  This command inspects the UBE-Necoco asset set only. It does not convert or overwrite any meshes.\n"
                "  When built NIFs are supplied, it validates Softbody plus body_brs/body_butt/body_VaginaOut/body_rigid.\n"
                "  When --builtTri is supplied, it validates body TRI shape/morph indices and values before conversion.\n");
    return !builtOutputsOk ? 3 : (!builtTriOk ? 5 : (ubeBodyTopologyOk ? 0 : 4));
}
