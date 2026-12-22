#include "ubeconv.h"

#include <tinyxml2.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace ubeconv {

namespace {
    namespace fs = std::filesystem;

    constexpr const char* kReferenceTemplate = "RefTemplates/SoftbodyUBE.xml";
    constexpr const char* kTargetOsp = "SliderSets/GT_Softbody (UBE-Necoco).osp";
    constexpr const char* kTargetSet = "GT_Softbody (UBE-Necoco)";
    constexpr const char* kReferenceOsp = "SliderSets/Softbody Convert Reference (UBE-Necoco).osp";
    constexpr const char* kReferenceSet = "Softbody Convert Reference (UBE-Necoco)";
    constexpr std::array<const char*, 4> kAuxiliaryShapes{
        "body_brs", "body_butt", "body_VaginaOut", "body_rigid"};
    constexpr std::array<const char*, 3> kReferenceParts{
        "Convert Reference - Head", "Convert Reference - Hands", "Convert Reference - Feet"};

    const OspSet& FindSet(const std::vector<OspSet>& sets, const std::string& name) {
        const auto it = std::ranges::find(sets, name, &OspSet::name);
        if (it == sets.end()) throw std::runtime_error("BodySlide set not found: " + name);
        return *it;
    }

    void VerifyTemplate(const std::vector<fs::path>& roots) {
        const auto path = Resolve(roots, kReferenceTemplate);
        tinyxml2::XMLDocument doc;
        if (doc.LoadFile(PathText(path).c_str()) != tinyxml2::XML_SUCCESS)
            throw std::runtime_error("cannot parse Softbody reference template: " + PathText(path));
        const auto* root = doc.FirstChildElement("RefTemplates");
        const auto* node = root ? root->FirstChildElement("Template") : nullptr;
        if (!node) throw std::runtime_error("SoftbodyUBE.xml has no Template entry");

        const char* source = node->Attribute("sourcefile");
        const char* set = node->Attribute("set");
        const char* loadAll = node->Attribute("loadAll");
        std::string normalized = source ? source : "";
        std::ranges::replace(normalized, '\\', '/');
        if (normalized != kReferenceOsp || !set || std::string(set) != kReferenceSet ||
            !loadAll || std::string(loadAll) != "true")
            throw std::runtime_error("SoftbodyUBE.xml does not select the expected UBE-Necoco reference set with loadAll=true");
    }

    fs::path SourceNifPath(const std::vector<fs::path>& roots, const OspSet& set) {
        return Resolve(roots, fs::path("ShapeData") / set.dataFolder / set.sourceFile);
    }

    void VerifySetShapes(const fs::path& nifPath, const OspSet& set, const char* label) {
        nifly::NifFile nif;
        if (nif.Load(nifPath) != 0)
            throw std::runtime_error(std::string("cannot load ") + label + " NIF: " + PathText(nifPath));
        const auto shapes = nif.GetShapes();
        for (const auto& def : set.shapes) {
            const auto count = std::ranges::count_if(shapes, [&](const nifly::NiShape* shape) {
                return shape && shape->name.get() == def.name;
            });
            if (count != 1)
                throw std::runtime_error(std::string(label) + " NIF must contain exactly one Shape named '" +
                                         def.name + "' (found " + std::to_string(count) + ")");
        }
    }

    bool SameTriangleTopology(const std::vector<nifly::Triangle>& a, const std::vector<nifly::Triangle>& b) {
        if (a.size() != b.size()) return false;
        using Key = std::array<std::uint32_t, 3>;
        const auto keys = [](const std::vector<nifly::Triangle>& tris) {
            std::vector<Key> out;
            out.reserve(tris.size());
            for (const auto& t : tris) {
                Key key{t.p1, t.p2, t.p3};
                std::ranges::sort(key);
                out.push_back(key);
            }
            std::ranges::sort(out);
            return out;
        };
        return keys(a) == keys(b);
    }

    void VerifyMainBodyPair(const SliderBody& target, const SliderBody& reference) {
        if (target.base.size() != reference.base.size())
            throw std::runtime_error("GT Softbody target/reference vertex counts differ; refusing unsafe morph transfer");
        if (!SameTriangleTopology(target.tris, reference.tris))
            throw std::runtime_error("GT Softbody target/reference triangle topology differs; refusing unsafe morph transfer");

        float maximum = 0.0f;
        for (std::size_t i = 0; i < target.base.size(); ++i)
            maximum = std::max(maximum, target.base[i].DistanceTo(reference.base[i]));
        constexpr float kTolerance = 0.001f;
        if (maximum > kTolerance)
            throw std::runtime_error("GT Softbody target/reference base positions differ (max " +
                                     std::to_string(maximum) + "); refusing unsafe morph transfer");
    }

    std::vector<const SliderBody*> TargetShapePointers(const SoftbodyAssets& assets) {
        std::vector<const SliderBody*> out{&assets.body};
        for (const auto* name : kAuxiliaryShapes) out.push_back(&assets.auxiliary.at(name));
        return out;
    }

    std::vector<const SliderBody*> ReferenceShapePointers(const SoftbodyAssets& assets) {
        std::vector<const SliderBody*> out{&assets.referenceBody};
        for (const auto* name : kAuxiliaryShapes) out.push_back(&assets.referenceAuxiliary.at(name));
        for (const auto* name : kReferenceParts) out.push_back(&assets.referenceParts.at(name));
        return out;
    }
}  // namespace

SliderBody MergeMorphSurfaces(const std::vector<const SliderBody*>& bodies) {
    if (bodies.empty()) throw std::invalid_argument("cannot merge an empty morph-surface list");

    SliderBody merged;
    merged.shape = "MorphSurface";
    std::uint64_t offset = 0;
    for (const auto* body : bodies) {
        if (!body) throw std::invalid_argument("morph-surface list contains a null Shape");
        if (body->base.size() != body->normals.size())
            throw std::runtime_error("morph surface has mismatched vertex and normal counts: " + body->shape);
        if (offset + body->base.size() > std::numeric_limits<std::uint32_t>::max())
            throw std::length_error("merged morph surface exceeds 32-bit vertex indexing");

        merged.base.insert(merged.base.end(), body->base.begin(), body->base.end());
        merged.normals.insert(merged.normals.end(), body->normals.begin(), body->normals.end());

        for (const auto& [name, diff] : body->sliders) {
            auto& dest = merged.sliders[name];
            for (const auto& [vertex, delta] : diff) {
                if (vertex >= body->base.size())
                    throw std::runtime_error("morph index is outside Shape '" + body->shape + "': " + name);
                dest[static_cast<std::uint32_t>(offset + vertex)] = delta;
            }
        }

        for (const auto& [name, values] : body->defaults) {
            const auto [it, inserted] = merged.defaults.emplace(name, values);
            if (!inserted && (std::abs(it->second[0] - values[0]) > 1e-5f ||
                              std::abs(it->second[1] - values[1]) > 1e-5f))
                throw std::runtime_error("BodySlide default differs between morph surfaces for slider: " + name);
        }
        offset += body->base.size();
    }
    // Do not merge bones/weights/transforms: these came from different NIF Shapes and are not one skinning rig.
    return merged;
}

std::unique_ptr<SoftbodyAssets> LoadSoftbodyAssets(const std::vector<fs::path>& roots) {
    if (roots.empty()) throw std::invalid_argument("LoadSoftbodyAssets requires at least one BodySlide root");
    VerifyTemplate(roots);

    const auto targetOspPath = Resolve(roots, kTargetOsp);
    const auto referenceOspPath = Resolve(roots, kReferenceOsp);
    const auto targetSets = ReadOsp(targetOspPath);
    const auto referenceSets = ReadOsp(referenceOspPath);
    const auto& targetSet = FindSet(targetSets, kTargetSet);
    const auto& referenceSet = FindSet(referenceSets, kReferenceSet);

    if (targetSet.sourceFile != "GT_Softbody (UBE-Necoco).nif" ||
        targetSet.dataFolder != "GT_Softbody (UBE-Necoco)")
        throw std::runtime_error("GT Softbody target OSP does not match the selected UBE-Necoco asset profile");
    if (referenceSet.sourceFile != "Softbody Convert Reference (UBE-Necoco).nif" ||
        referenceSet.dataFolder != "Softbody Convert Reference (UBE-Necoco)")
        throw std::runtime_error("Softbody reference OSP does not match the selected UBE-Necoco asset profile");

    const auto targetNif = SourceNifPath(roots, targetSet);
    const auto referenceNif = SourceNifPath(roots, referenceSet);
    VerifySetShapes(targetNif, targetSet, "GT Softbody target");
    VerifySetShapes(referenceNif, referenceSet, "Softbody conversion-reference");

    auto assets = std::make_unique<SoftbodyAssets>();
    assets->body = LoadSliderBody(roots, kTargetOsp, kTargetSet, "Softbody");
    assets->referenceBody = LoadSliderBody(roots, kReferenceOsp, kReferenceSet, "Softbody");

    for (const auto* name : kAuxiliaryShapes) {
        const auto targetDef = std::ranges::find(targetSet.shapes, std::string(name), &OspShape::name);
        const auto referenceDef = std::ranges::find(referenceSet.shapes, std::string(name), &OspShape::name);
        if (targetDef == targetSet.shapes.end())
            throw std::runtime_error(std::string("GT Softbody target OSP is missing Shape: ") + name);
        if (referenceDef == referenceSet.shapes.end())
            throw std::runtime_error(std::string("Softbody reference OSP is missing Shape: ") + name);
        assets->auxiliary.emplace(name, LoadSliderBody(roots, kTargetOsp, kTargetSet, name));
        assets->referenceAuxiliary.emplace(name, LoadSliderBody(roots, kReferenceOsp, kReferenceSet, name));
    }

    for (const auto* name : kReferenceParts) {
        const auto def = std::ranges::find(referenceSet.shapes, std::string(name), &OspShape::name);
        if (def == referenceSet.shapes.end())
            throw std::runtime_error(std::string("Softbody reference OSP is missing Shape: ") + name);
        assets->referenceParts.emplace(name, LoadSliderBody(roots, kReferenceOsp, kReferenceSet, name));
    }

    VerifyMainBodyPair(assets->body, assets->referenceBody);

    assets->targetSurface = MergeMorphSurfaces(TargetShapePointers(*assets));
    assets->referenceSurface = MergeMorphSurfaces(ReferenceShapePointers(*assets));

    for (const auto& [name, diff] : assets->targetSurface.sliders)
        if (!assets->referenceSurface.sliders.contains(name))
            assets->targetOnlySliders.push_back(name);
    for (const auto& [name, diff] : assets->referenceSurface.sliders)
        if (!assets->targetSurface.sliders.contains(name))
            assets->referenceOnlySliders.push_back(name);

    if (!assets->targetOnlySliders.empty()) {
        std::string names;
        for (const auto& name : assets->targetOnlySliders) {
            if (!names.empty()) names += ", ";
            names += name;
        }
        throw std::runtime_error("Softbody reference surfaces are missing target morphs: " + names);
    }

    assets->targetIndex = PointIndex(assets->targetSurface.base);
    assets->referenceIndex = PointIndex(assets->referenceSurface.base);
    return assets;
}

}  // namespace ubeconv
