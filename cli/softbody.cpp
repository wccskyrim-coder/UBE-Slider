// Audit the GT Softbody UBE-Necoco BodySlide assets supplied by the user.
#include "ubeconv.h"

#include <tinyxml2.h>

#include <algorithm>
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

    void InspectBuiltBody(const char* label, const fs::path& file, const ubeconv::SliderBody& expected, int variant) {
        nifly::NifFile nif;
        if (nif.Load(file) != 0) throw std::runtime_error("cannot load built body: " + ubeconv::PathText(file));
        auto* shape = ubeconv::FindShape(nif, expected.shape);
        if (!shape) throw std::runtime_error("built body shape missing: " + expected.shape + " in " + ubeconv::PathText(file));
        const auto actual = ubeconv::GlobalVerts(nif, shape);
        const auto defaults = ubeconv::DefaultShape(expected, variant);
        std::printf("\n[%s]\n  File: %s\n  Shape: %s\n  Vertices: %zu\n",
                    label, ubeconv::PathText(file).c_str(), expected.shape.c_str(), actual.size());
        if (actual.size() != defaults.size()) {
            std::printf("  Topology mismatch: expected %zu vertices from the OSP target.\n", defaults.size());
            return;
        }
        double sum = 0.0;
        float maximum = 0.0f;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            const float d = actual[i].DistanceTo(defaults[i]);
            sum += d;
            maximum = std::max(maximum, d);
        }
        const double mean = actual.empty() ? 0.0 : sum / static_cast<double>(actual.size());
        std::vector<std::string> bones;
        nif.GetShapeBoneList(shape, bones);
        std::unordered_set<std::string> actualBones(bones.begin(), bones.end());
        std::vector<std::string> missing;
        for (const auto& bone : expected.bones)
            if (!actualBones.contains(bone)) missing.push_back(bone);
        std::printf("  Expected BodySlide default (_%d): mean vertex delta %.6f, max %.6f\n"
                    "  Bones: %zu (target reference has %zu), expected bones missing: %zu\n",
                    variant, mean, maximum, bones.size(), expected.bones.size(), missing.size());
        for (const auto& bone : missing) std::printf("    missing bone: %s\n", bone.c_str());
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
    fs::path built0, built1;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--root" && i + 1 < argc) {
            roots.emplace_back(argv[++i]);
        } else if (arg == "--built0" && i + 1 < argc) {
            built0 = argv[++i];
        } else if (arg == "--built1" && i + 1 < argc) {
            built1 = argv[++i];
        } else {
            throw std::invalid_argument("softbody-audit: unknown or incomplete option: " + arg);
        }
    }
    if (roots.empty()) {
        std::fprintf(stderr,
                     "usage: ubeconv-cli softbody-audit --root <BodySlide directory> [--root <additional BodySlide directory> ...] [--built0 <femalebody_tangent_0.nif>] [--built1 <femalebody_tangent_1.nif>]\n");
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

    const auto targetBody = ubeconv::LoadSliderBody(roots, kTargetOsp, kTargetSet, kBodyShape);
    const auto referenceBody = ubeconv::LoadSliderBody(roots, kReferenceOsp, kReferenceSet, kBodyShape);
    PrintBody("Built body target shape", targetBody);
    PrintBody("Conversion-reference Softbody shape", referenceBody);
    CompareBodyBases(targetBody, referenceBody);
    if (!built0.empty()) InspectBuiltBody("Built body weight 0", built0, targetBody, 0);
    if (!built1.empty()) InspectBuiltBody("Built body weight 1", built1, targetBody, 1);

    std::printf("\n[Target auxiliary shapes]\n");
    for (const char* name : {"body_brs", "body_butt", "body_VaginaOut", "body_rigid"}) {
        const auto it = std::ranges::find(targetSet.shapes, std::string(name), &ubeconv::OspShape::name);
        if (it == targetSet.shapes.end()) {
            std::printf("  missing: %s\n", name);
            continue;
        }
        const auto body = ubeconv::LoadSliderBody(roots, kTargetOsp, kTargetSet, name);
        PrintBody(name, body);
    }

    std::printf("\n[Conversion-reference auxiliary shapes]\n");
    for (const char* name : {"Convert Reference - Head", "Convert Reference - Hands", "Convert Reference - Feet"}) {
        const auto it = std::ranges::find(referenceSet.shapes, std::string(name), &ubeconv::OspShape::name);
        if (it == referenceSet.shapes.end()) {
            std::printf("  missing: %s\n", name);
            continue;
        }
        const auto body = ubeconv::LoadSliderBody(roots, kReferenceOsp, kReferenceSet, name);
        PrintBody(name, body);
    }

    std::printf("\n[Audit complete]\n"
                "  This command inspects the UBE-Necoco asset set only. It does not convert or overwrite any meshes.\n"
                "  Use the results to verify shape topology, OSD loading, and skeleton data before enabling runtime conversion.\n");
    return 0;
}
