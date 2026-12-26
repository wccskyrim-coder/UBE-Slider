#include "ubeconv.h"

#include <tinyxml2.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <ExtraData.hpp>
#include <limits>
#include <map>
#include <set>
#include <unordered_map>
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
    assets->bodyIndex = PointIndex(assets->body.base);
    return assets;
}

void ValidateSoftbodyBodyTri(const std::vector<TriShape>& shapes, const SoftbodyAssets& assets) {
    std::map<std::string, std::size_t> expectedVertexCounts;
    expectedVertexCounts.emplace("Softbody", assets.body.base.size());
    for (const auto& [name, body] : assets.auxiliary)
        expectedVertexCounts.emplace(name, body.base.size());

    std::set<std::string> seenShapes;
    std::size_t mainBodyCount = 0;
    for (const auto& shape : shapes) {
        if (shape.name.empty())
            throw std::runtime_error("GT Softbody body TRI contains an empty Shape name");
        if (shape.name == "BaseShape")
            throw std::runtime_error("GT Softbody body TRI must not contain a pre-renamed BaseShape entry");
        if (!seenShapes.insert(shape.name).second)
            throw std::runtime_error("duplicate shape in GT Softbody body TRI: " + shape.name);
        const auto expected = expectedVertexCounts.find(shape.name);
        if (shape.name == "Softbody" && !shape.morphs.empty()) ++mainBodyCount;

        const auto validateMorphs = [&](const std::vector<TriMorph>& morphs, const char* kind, bool uv) {
            std::set<std::string> seenMorphs;
            for (const auto& morph : morphs) {
                if (morph.name.empty())
                    throw std::runtime_error(std::string("GT Softbody body TRI contains an empty ") +
                                             kind + " morph name: " + shape.name);
                if (!seenMorphs.insert(morph.name).second)
                    throw std::runtime_error(std::string("duplicate ") + kind +
                                             " morph in GT Softbody body TRI shape '" +
                                             shape.name + "': " + morph.name);
                for (const auto& [vertex, delta] : morph.diff) {
                    if (expected != expectedVertexCounts.end() && vertex >= expected->second)
                        throw std::runtime_error(std::string("GT Softbody body TRI ") + kind +
                                                 " morph index exceeds target vertex count: " +
                                                 shape.name + " / " + morph.name);
                    if (!std::isfinite(delta.x) || !std::isfinite(delta.y) ||
                        !std::isfinite(delta.z) || (uv && delta.z != 0.0f))
                        throw std::runtime_error(std::string("GT Softbody body TRI contains an invalid ") +
                                                 kind + " morph delta: " + shape.name + " / " + morph.name);
                }
            }
        };
        validateMorphs(shape.morphs, "position", false);
        validateMorphs(shape.uvMorphs, "UV", true);
    }

    if (mainBodyCount != 1)
        throw std::runtime_error("GT Softbody BodySlide TRI must contain exactly one Softbody position-morph shape");

    for (const auto& expected : expectedVertexCounts) {
        const auto& name = expected.first;
        const auto found = std::ranges::find_if(shapes, [&](const TriShape& shape) {
            return shape.name == name && !shape.morphs.empty();
        });
        if (found == shapes.end())
            throw std::runtime_error("GT Softbody BodySlide TRI is missing required position-morph Shape: " + name);
    }
}


std::vector<std::int32_t> DeriveSoftbodyBodyKeepMap(
    const std::vector<Vector3>& existingVerts, const std::vector<nifly::Triangle>& existingTris,
    const std::vector<Vector3>& targetVerts, const std::vector<nifly::Triangle>& targetTris) {
    if (existingVerts.size() == targetVerts.size() && SameTriangleTopology(existingTris, targetTris)) {
        std::vector<std::int32_t> identity(targetVerts.size());
        for (std::size_t i = 0; i < identity.size(); ++i) identity[i] = static_cast<std::int32_t>(i);
        return identity;
    }

    // A standard UBE body may be a strict vertex/triangle subset of the denser GT Softbody mesh.
    // Reconstruct only a one-to-one spatial map and require exact mapped triangle topology.
    PointIndex targetIndex(targetVerts);
    std::vector<std::uint32_t> oldToTarget(existingVerts.size(), std::numeric_limits<std::uint32_t>::max());
    std::vector<bool> matched(targetVerts.size(), false);
    std::vector<std::int32_t> matchedBy(targetVerts.size(), -1);
    constexpr float kMaximumBodyVertexMatchDistance = 1.0f;
    for (std::size_t oldVertex = 0; oldVertex < existingVerts.size(); ++oldVertex) {
        const float distance = targetIndex.NearestDistance(existingVerts[oldVertex]);
        if (distance > kMaximumBodyVertexMatchDistance)
            throw std::runtime_error("UBE BaseShape vertex " + std::to_string(oldVertex) +
                                     " is " + std::to_string(distance) +
                                     " units from the nearest GT Softbody vertex (maximum 1.0)");
        const auto hits = targetIndex.Query(existingVerts[oldVertex], 1);
        if (hits.empty() || hits.front().index >= targetVerts.size())
            throw std::runtime_error("UBE BaseShape vertex has no GT Softbody correspondence");
        const auto targetVertex = hits.front().index;
        if (matched[targetVertex])
            throw std::runtime_error("UBE BaseShape vertices " + std::to_string(matchedBy[targetVertex]) +
                                     " and " + std::to_string(oldVertex) +
                                     " both select GT Softbody vertex " + std::to_string(targetVertex) +
                                     " as their nearest correspondence");
        matched[targetVertex] = true;
        matchedBy[targetVertex] = static_cast<std::int32_t>(oldVertex);
        oldToTarget[oldVertex] = targetVertex;
    }

    std::vector<std::int32_t> keepMap(targetVerts.size(), -1);
    std::int32_t next = 0;
    for (std::size_t targetVertex = 0; targetVertex < matched.size(); ++targetVertex)
        if (matched[targetVertex]) keepMap[targetVertex] = next++;

    using Key = std::array<std::uint32_t, 3>;
    const auto makeKeys = [](const std::vector<nifly::Triangle>& tris) {
        std::vector<Key> keys;
        keys.reserve(tris.size());
        for (const auto& tri : tris) {
            Key key{tri.p1, tri.p2, tri.p3};
            std::ranges::sort(key);
            keys.push_back(key);
        }
        std::ranges::sort(keys);
        return keys;
    };

    std::vector<Key> mappedExisting;
    mappedExisting.reserve(existingTris.size());
    for (const auto& tri : existingTris) {
        if (tri.p1 >= oldToTarget.size() || tri.p2 >= oldToTarget.size() || tri.p3 >= oldToTarget.size())
            throw std::runtime_error("UBE BaseShape triangle references an out-of-range vertex");
        Key key{oldToTarget[tri.p1], oldToTarget[tri.p2], oldToTarget[tri.p3]};
        std::ranges::sort(key);
        mappedExisting.push_back(key);
    }
    std::ranges::sort(mappedExisting);

    std::vector<Key> targetSurvivors;
    for (const auto& tri : targetTris) {
        if (tri.p1 >= keepMap.size() || tri.p2 >= keepMap.size() || tri.p3 >= keepMap.size())
            throw std::runtime_error("GT Softbody target triangle references an out-of-range vertex");
        if (keepMap[tri.p1] < 0 || keepMap[tri.p2] < 0 || keepMap[tri.p3] < 0) continue;
        Key key{tri.p1, tri.p2, tri.p3};
        std::ranges::sort(key);
        targetSurvivors.push_back(key);
    }
    std::ranges::sort(targetSurvivors);
    if (mappedExisting != targetSurvivors)
        throw std::runtime_error(
            "UBE BaseShape topology is not an exact vertex-subset of GT Softbody; refusing unsafe body replacement");
    return keepMap;
}


namespace {
    constexpr std::uint32_t kHiddenFlag = 1;
    constexpr std::array<const char*, 7> kSoftbodyExtraShapes{
        "Box001", "Box002", "VirtualGround", "body_brs", "body_butt", "body_VaginaOut", "body_rigid"};

    nifly::NiShape* FindUniqueShape(nifly::NifFile& nif, const std::string& name, bool required = true) {
        nifly::NiShape* found = nullptr;
        for (auto* shape : nif.GetShapes()) {
            if (shape->name.get() != name) continue;
            if (found) throw std::runtime_error("NIF contains duplicate Shape name: " + name);
            found = shape;
        }
        if (!found && required) throw std::runtime_error("NIF is missing Shape: " + name);
        return found;
    }

    void TakePlace(nifly::NifFile& nif, nifly::NiShape* shape, nifly::NiShape* old) {
        auto* root = nif.GetRootNode();
        auto* parent = nif.GetParentNode(old);
        if (root && parent) {
            const auto id = nif.GetBlockID(shape), oldId = nif.GetBlockID(old);
            for (std::uint32_t i = 0; i < root->childRefs.GetSize(); ++i) {
                if (root->childRefs.GetBlockRef(i) == id) {
                    root->childRefs.RemoveBlockRef(i);
                    break;
                }
            }
            for (std::uint32_t i = 0; i < parent->childRefs.GetSize(); ++i) {
                if (parent->childRefs.GetBlockRef(i) == oldId) {
                    parent->childRefs.SetBlockRef(i, id);
                    break;
                }
            }
        }
        nif.DeleteShape(old);
    }

    void ReplaceShapeFromBody(nifly::NifFile& destination, nifly::NifFile& source,
                              const std::string& sourceName, const std::string& destinationName) {
        auto* from = FindUniqueShape(source, sourceName);
        auto* existing = FindUniqueShape(destination, destinationName, false);
        auto* cloned = destination.CloneShape(from, destinationName, &source);
        if (!cloned) throw std::runtime_error("failed to clone GT Softbody Shape: " + sourceName);
        if (existing) TakePlace(destination, cloned, existing);
    }

    struct BodySlots {
        std::vector<std::uint16_t> ids;
        std::uint16_t main = 32;
    };

    BodySlots ReadBodySlots(nifly::NifFile& nif, nifly::NiShape* shape) {
        BodySlots slots;
        if (!shape) return slots;
        nifly::NiVector<nifly::BSDismemberSkinInstance::PartitionInfo> info;
        std::vector<int> triParts;
        if (!nif.GetShapePartitions(shape, info, triParts) || info.size() == 0) return slots;
        std::vector<std::size_t> counts(info.size());
        for (const int part : triParts)
            if (part >= 0 && static_cast<std::size_t>(part) < counts.size())
                ++counts[static_cast<std::size_t>(part)];
        for (const auto& part : info) slots.ids.push_back(part.partID);
        if (!slots.ids.empty()) {
            const auto largest = std::ranges::max_element(counts);
            if (largest != counts.end())
                slots.main = slots.ids[static_cast<std::size_t>(largest - counts.begin())];
        }
        return slots;
    }

    void AdoptBodySlots(nifly::NifFile& nif, nifly::NiShape* shape, const BodySlots& bodySlots) {
        nifly::NiVector<nifly::BSDismemberSkinInstance::PartitionInfo> info;
        std::vector<int> triParts;
        if (!nif.GetShapePartitions(shape, info, triParts)) return;
        std::vector<std::uint16_t> slots;
        for (const auto& part : info) slots.push_back(part.partID);
        const auto adopted = AdoptPartitionSlots(slots, bodySlots.ids, bodySlots.main);
        if (adopted == slots) return;
        for (std::size_t i = 0; i < info.size(); ++i) info[i].partID = adopted[i];
        nif.SetShapePartitions(shape, info, triParts);
        nif.UpdateSkinPartitions(shape);
    }

    std::vector<std::int32_t> DeriveBodyKeepMapFromExisting(
        nifly::NifFile& destination, nifly::NiShape* existing,
        nifly::NifFile& source, nifly::NiShape* targetBody) {
        const auto targetVerts = GlobalVerts(source, targetBody);
        const auto existingVerts = GlobalVerts(destination, existing);
        std::vector<nifly::Triangle> targetTris, existingTris;
        targetBody->GetTriangles(targetTris);
        existing->GetTriangles(existingTris);
        return DeriveSoftbodyBodyKeepMap(existingVerts, existingTris, targetVerts, targetTris);
    }

    void ReplaceMainBodyFromBuilt(nifly::NifFile& destination, nifly::NifFile& source,
                                  nifly::NiShape* existing, const std::vector<std::int32_t>& requestedKeepMap) {
        if (!existing) throw std::invalid_argument("GT Softbody body replacement requires an existing BaseShape");
        auto* from = FindUniqueShape(source, "Softbody");
        const auto sourceVertices = from->GetNumVertices();
        auto keepMap = requestedKeepMap;

        if (keepMap.empty())
            keepMap = DeriveBodyKeepMapFromExisting(destination, existing, source, from);

        if (keepMap.size() != sourceVertices)
            throw std::runtime_error("Stage-1 BaseShape cut map does not match the GT Softbody vertex count");

        std::vector<std::uint16_t> dropped;
        std::int32_t next = 0;
        for (std::size_t i = 0; i < keepMap.size(); ++i) {
            if (keepMap[i] < 0) {
                dropped.push_back(static_cast<std::uint16_t>(i));
            } else {
                if (keepMap[i] != next++)
                    throw std::runtime_error("Stage-1 BaseShape cut map is not a contiguous old-to-new vertex map");
            }
        }
        if (static_cast<std::size_t>(next) != existing->GetNumVertices())
            throw std::runtime_error("Stage-1 BaseShape cut map does not match the current BaseShape vertex count");

        const auto slots = ReadBodySlots(destination, existing);
        auto* cloned = destination.CloneShape(from, "BaseShape", &source);
        if (!cloned) throw std::runtime_error("failed to clone GT Softbody main Shape");
        TakePlace(destination, cloned, existing);

        if (!dropped.empty() && destination.DeleteVertsForShape(cloned, dropped))
            throw std::runtime_error("Stage-1 body cut removed the entire GT Softbody body");
        if (cloned->GetNumVertices() != static_cast<std::uint32_t>(next))
            throw std::runtime_error("GT Softbody BaseShape vertex count changed unexpectedly after applying the cut");
        AdoptBodySlots(destination, cloned, slots);
    }

    void CopyPhysicsXmlReference(nifly::NifFile& destination, nifly::NifFile& source) {
        auto& dstHeader = destination.GetHeader();
        auto& srcHeader = source.GetHeader();

        std::vector<std::pair<nifly::NiObjectNET*, nifly::NiStringExtraData*>> references;
        for (std::uint32_t i = 0; i < srcHeader.GetNumBlocks(); ++i) {
            auto* owner = srcHeader.GetBlock<nifly::NiObjectNET>(i);
            if (!owner) continue;
            for (const auto& ref : owner->extraDataRefs) {
                auto* extra = srcHeader.GetBlock<nifly::NiStringExtraData>(ref);
                if (extra && extra->name.get() == "HDT Skinned Mesh Physics Object")
                    references.emplace_back(owner, extra);
            }
        }
        if (references.empty())
            throw std::runtime_error("built GT Softbody NIF has no 'HDT Skinned Mesh Physics Object' XML reference");

        // Preserve existing equipment-specific SMP links (hair, hands, TNG, genitals, etc.).
        // Only skip the GT reference when the same XML path is already present anywhere in the destination.
        for (const auto& [sourceOwner, extra] : references) {
            const auto& xmlPath = extra->stringData.get();
            bool alreadyPresent = false;
            for (std::uint32_t i = 0; i < dstHeader.GetNumBlocks() && !alreadyPresent; ++i) {
                auto* owner = dstHeader.GetBlock<nifly::NiObjectNET>(i);
                if (!owner) continue;
                for (const auto& ref : owner->extraDataRefs) {
                    auto* existing = dstHeader.GetBlock<nifly::NiStringExtraData>(ref);
                    if (existing && existing->name.get() == "HDT Skinned Mesh Physics Object" &&
                        existing->stringData.get() == xmlPath) {
                        alreadyPresent = true;
                        break;
                    }
                }
            }
            if (alreadyPresent) continue;

            nifly::NiAVObject* targetOwner = destination.GetRootNode();
            if (sourceOwner == source.GetRootNode()) {
                targetOwner = destination.GetRootNode();
            } else if (auto* sourceShape = dynamic_cast<nifly::NiShape*>(sourceOwner)) {
                const auto targetName = sourceShape->name.get() == "Softbody" ? "BaseShape" : sourceShape->name.get();
                targetOwner = FindUniqueShape(destination, targetName, false);
                if (!targetOwner) targetOwner = destination.GetRootNode();
            } else if (auto* sourceNode = dynamic_cast<nifly::NiNode*>(sourceOwner)) {
                targetOwner = destination.FindBlockByName<nifly::NiNode>(sourceNode->name.get());
                if (!targetOwner) targetOwner = destination.GetRootNode();
            }
            if (!targetOwner)
                throw std::runtime_error("destination NIF has no root node for Softbody physics XML");

            auto clonedObject = extra->Clone();
            auto cloned = std::unique_ptr<nifly::NiStringExtraData>(
                static_cast<nifly::NiStringExtraData*>(clonedObject.release()));
            destination.CloneChildren(cloned.get(), &source);
            destination.AssignExtraData(targetOwner, std::move(cloned));
        }
    }


    void ImportSoftbodySkeleton(nifly::NifFile& destination, nifly::NifFile& source) {
        auto* sourceShape = FindUniqueShape(source, "Softbody");
        // CloneShape brings the source shape's entire referenced bone-node hierarchy into the
        // destination. Deleting only the temporary geometry leaves those nodes attached to Scene Root.
        auto* temporary = destination.CloneShape(sourceShape, "__GT_Softbody_SkeletonImport", &source);
        if (!temporary)
            throw std::runtime_error("failed to import GT Softbody skeleton hierarchy into bodyless outfit");
        destination.DeleteShape(temporary);

        std::vector<std::string> sourceBones;
        if (source.GetShapeBoneList(sourceShape, sourceBones) == 0 || sourceBones.empty())
            throw std::runtime_error("GT Softbody main Shape has no usable skeleton bone list");

        for (const auto& bone : sourceBones) {
            if (!destination.FindBlockByName<nifly::NiNode>(bone))
                throw std::runtime_error("GT Softbody skeleton import is missing bone node: " + bone);
        }
    }

    bool IsSoftbodyBreastBone(const std::string& bone) {
        return IsBreastBone(bone) || bone.starts_with("Soft_L") || bone.starts_with("Soft_R") ||
               bone.starts_with("SmpBrsGravity");
    }

    std::vector<Vector3> SurfaceSamples(const std::vector<Vector3>& verts,
                                        const std::vector<nifly::Triangle>& tris) {
        std::vector<Vector3> out = verts;
        out.reserve(verts.size() + tris.size() * 4);
        for (const auto& tri : tris) {
            if (tri.p1 >= verts.size() || tri.p2 >= verts.size() || tri.p3 >= verts.size()) continue;
            const auto& a = verts[tri.p1];
            const auto& b = verts[tri.p2];
            const auto& c = verts[tri.p3];
            out.push_back((a + b) * 0.5f);
            out.push_back((b + c) * 0.5f);
            out.push_back((c + a) * 0.5f);
            out.push_back((a + b + c) / 3.0f);
        }
        return out;
    }

    BoneWeights FoldSoftbodyBreasts(const BoneWeights& input) {
        std::map<std::string, float> folded;
        float breast = 0.0f;
        for (const auto& [bone, weight] : input) {
            if (IsSoftbodyBreastBone(bone)) breast += weight;
            else folded[bone] += weight;
        }
        if (breast <= 0.0f) return input;
        folded[kBreastTarget] += breast;

        BoneWeights out;
        for (const auto& [bone, weight] : folded)
            if (weight > 1e-4f) out.emplace_back(bone, weight);
        std::ranges::stable_sort(out, [](const auto& a, const auto& b) { return a.second > b.second; });
        if (out.size() > 4) out.resize(4);
        float total = 0.0f;
        for (const auto& [bone, weight] : out) total += weight;
        if (total > 1e-6f)
            for (auto& [bone, weight] : out) weight /= total;
        return out;
    }

    void FoldShapeSoftbodyBreasts(nifly::NifFile& nif, nifly::NiShape* shape) {
        if (!shape) throw std::invalid_argument("cannot fold breast weights on a null Shape");
        const auto shapeName = shape->name.get();
        std::vector<std::string> bones;
        if (nif.GetShapeBoneList(shape, bones) == 0 || bones.empty())
            throw std::runtime_error("GT Softbody body Shape has no skin bone list: " + shapeName);
        const auto targetIt = std::ranges::find(bones, std::string(kBreastTarget));
        if (targetIt == bones.end())
            throw std::runtime_error("GT Softbody body is missing rigid-breast target bone: " + std::string(kBreastTarget));

        const auto vertexCount = static_cast<std::size_t>(shape->GetNumVertices());
        std::vector<BoneWeights> perVertex(vertexCount);
        for (std::uint32_t b = 0; b < bones.size(); ++b) {
            std::unordered_map<std::uint16_t, float> weights;
            nif.GetShapeBoneWeights(shape, b, weights);
            for (const auto& [vertex, weight] : weights)
                if (vertex < perVertex.size() && weight > 0.0f)
                    perVertex[vertex].emplace_back(bones[b], weight);
        }

        std::vector<std::unordered_map<std::uint16_t, float>> perBone(bones.size());
        std::vector<std::vector<std::uint8_t>> ids(vertexCount);
        std::vector<std::vector<float>> values(vertexCount);
        for (std::size_t i = 0; i < vertexCount; ++i) {
            perVertex[i] = NormalizeSoftbodyBoneWeights(FoldSoftbodyBreasts(perVertex[i]));
            for (const auto& [bone, weight] : perVertex[i]) {
                const auto found = std::ranges::find(bones, bone);
                if (found == bones.end())
                    throw std::runtime_error("folded GT Softbody bone is absent from Shape bone list: " + bone);
                const auto boneId = static_cast<std::uint32_t>(found - bones.begin());
                ids[i].push_back(static_cast<std::uint8_t>(boneId));
                values[i].push_back(weight);
                perBone[boneId][static_cast<std::uint16_t>(i)] = weight;
            }
        }
        if (const auto error = ValidateSoftbodyBoneWeights(bones, perVertex); !error.empty())
            throw std::runtime_error("invalid folded GT Softbody body weights: " + error);

        // Keep NiSkinData in sync for BSTriShape too: UpdateSkinPartitions consumes these
        // per-bone arrays rather than the parallel vertex-side weights.
        for (std::uint32_t bone = 0; bone < bones.size(); ++bone)
            nif.SetShapeBoneWeights(shapeName, bone, perBone[bone]);

        if (shape->HasType<nifly::BSTriShape>()) {
            for (std::size_t i = 0; i < vertexCount; ++i)
                nif.SetShapeVertWeights(shapeName, static_cast<std::uint16_t>(i), ids[i], values[i]);
        }
        const auto* skinVertices = nif.GetVertsForShape(shape);
        if (!skinVertices || skinVertices->size() != vertexCount)
            throw std::runtime_error("cannot access skin-space vertices while folding GT Softbody body: " + shapeName);
        for (std::uint32_t b = 0; b < bones.size(); ++b) {
            nifly::MatTransform skinToBone;
            if (!nif.GetShapeTransformSkinToBone(shape, b, skinToBone))
                throw std::runtime_error("GT Softbody body is missing Skin-to-Bone transform: " + bones[b]);
            nifly::BoundingSphere bounds;
            if (!perBone[b].empty()) {
                for (const auto& [vertex, weight] : perBone[b])
                    bounds.center += skinToBone.ApplyTransform((*skinVertices)[vertex]);
                bounds.center /= static_cast<float>(perBone[b].size());
                for (const auto& [vertex, weight] : perBone[b])
                    bounds.radius = std::max(bounds.radius,
                        bounds.center.DistanceTo(skinToBone.ApplyTransform((*skinVertices)[vertex])));
            }
            nif.SetShapeBoneBounds(shapeName, b, bounds);
        }
        nif.UpdateSkinPartitions(shape);

        // A rigid-body fold changes both BSTriShape vertex weights and NiSkinData tables.
        // Read both back and reject a stale partition rather than saving a half-folded body.
        for (std::uint32_t bone = 0; bone < bones.size(); ++bone) {
            std::unordered_map<std::uint16_t, float> vertexWeights;
            nif.GetShapeBoneWeights(shape, bone, vertexWeights);
            if (vertexWeights.size() != perBone[bone].size())
                throw std::runtime_error("rigid-fold vertex weight count mismatch: " + shapeName + " / " + bones[bone]);
            for (const auto& [vertex, expectedWeight] : perBone[bone]) {
                const auto it = vertexWeights.find(vertex);
                if (it == vertexWeights.end() || std::abs(it->second - expectedWeight) > 0.001f)
                    throw std::runtime_error("rigid-fold vertex weight mismatch: " + shapeName + " / " + bones[bone]);
            }
        }

        auto* skinInst = nif.GetHeader().GetBlock<nifly::NiSkinInstance>(shape->SkinInstanceRef());
        auto* skinData = skinInst ? nif.GetHeader().GetBlock<nifly::NiSkinData>(skinInst->dataRef) : nullptr;
        auto* skinPartition = skinInst ? nif.GetHeader().GetBlock<nifly::NiSkinPartition>(skinInst->skinPartitionRef) : nullptr;
        if (!skinData || !skinPartition || skinData->numBones != bones.size() ||
            skinData->bones.size() != bones.size() ||
            skinPartition->numPartitions != skinPartition->partitions.size() ||
            skinPartition->partitions.empty())
            throw std::runtime_error("rigid-fold skin data or partition is incomplete: " + shapeName);

        for (std::size_t bone = 0; bone < bones.size(); ++bone) {
            std::unordered_map<std::uint16_t, float> stored;
            for (const auto& weight : skinData->bones[bone].vertexWeights) {
                if (weight.index >= vertexCount || !std::isfinite(weight.weight) || weight.weight < 1e-4f)
                    throw std::runtime_error("rigid-fold NiSkinData contains an invalid weight: " + shapeName);
                stored.emplace(weight.index, weight.weight);
            }
            if (skinData->bones[bone].numVertices != skinData->bones[bone].vertexWeights.size() ||
                stored.size() != perBone[bone].size())
                throw std::runtime_error("rigid-fold NiSkinData weight count mismatch: " + shapeName);
            for (const auto& [vertex, expectedWeight] : perBone[bone]) {
                const auto it = stored.find(vertex);
                if (it == stored.end() || std::abs(it->second - expectedWeight) > 0.001f)
                    throw std::runtime_error("rigid-fold NiSkinData weight mismatch: " + shapeName);
            }
        }

        for (const auto& part : skinPartition->partitions) {
            if (part.numBones != part.bones.size() || part.numBones > 80 ||
                part.numVertices != part.vertexMap.size() ||
                part.numVertices != part.boneIndices.size() ||
                part.numVertices != part.vertexWeights.size())
                throw std::runtime_error("rigid-fold partition counts are inconsistent: " + shapeName);
            for (const auto bone : part.bones)
                if (bone >= bones.size())
                    throw std::runtime_error("rigid-fold partition references an unknown bone: " + shapeName);
            for (std::size_t localVertex = 0; localVertex < part.vertexMap.size(); ++localVertex) {
                const auto vertex = part.vertexMap[localVertex];
                if (vertex >= vertexCount)
                    throw std::runtime_error("rigid-fold partition vertex map is out of range: " + shapeName);
                const auto& indices = part.boneIndices[localVertex];
                const auto& weights = part.vertexWeights[localVertex];
                const std::array<std::uint8_t, 4> localIds{indices.i1, indices.i2, indices.i3, indices.i4};
                const std::array<float, 4> localWeights{weights.w1, weights.w2, weights.w3, weights.w4};
                float sum = 0.0f;
                for (std::size_t slot = 0; slot < 4; ++slot) {
                    const float weight = localWeights[slot];
                    if (!std::isfinite(weight) || weight < 0.0f)
                        throw std::runtime_error("rigid-fold partition has invalid weights: " + shapeName);
                    if (weight <= 0.0f) continue;
                    if (localIds[slot] >= part.bones.size())
                        throw std::runtime_error("rigid-fold partition local bone index is invalid: " + shapeName);
                    const auto globalBone = part.bones[localIds[slot]];
                    if (globalBone >= bones.size())
                        throw std::runtime_error("rigid-fold partition bone index is out of range: " + shapeName);
                    const auto it = std::ranges::find(perVertex[vertex], bones[globalBone],
                                                      &std::pair<std::string, float>::first);
                    if (it == perVertex[vertex].end() || std::abs(it->second - weight) > 0.002f)
                        throw std::runtime_error("rigid-fold partition weight differs from expected vertex weight: " + shapeName);
                    sum += weight;
                }
                if (!perVertex[vertex].empty() && std::abs(sum - 1.0f) > 0.005f)
                    throw std::runtime_error("rigid-fold partition vertex weights are not normalized: " + shapeName);
            }
        }
    }

    std::set<std::string> DetectRigidArmorShapes(nifly::NifFile& nif, const SoftbodyAssets& assets) {
        std::vector<std::uint32_t> breastVertices;
        for (std::uint32_t i = 0; i < assets.body.weights.size() && i < assets.body.base.size(); ++i) {
            float breastWeight = 0.0f;
            for (const auto& [bone, weight] : assets.body.weights[i])
                if (bone < assets.body.bones.size() && IsSoftbodyBreastBone(assets.body.bones[bone]))
                    breastWeight += weight;
            if (breastWeight >= kBreastCore) breastVertices.push_back(i);
        }
        if (breastVertices.empty()) return {};

        std::vector<bool> covered(breastVertices.size(), false);
        std::set<std::string> candidates;
        for (auto* shape : nif.GetShapes()) {
            if (!shape || shape->GetNumVertices() == 0 || (shape->flags & kHiddenFlag) ||
                ClassifyShape(nif, shape) != PartKind::Armor)
                continue;

            std::vector<std::string> bones;
            std::string texture;
            if (nif.GetShapeBoneList(shape, bones) == 0 || bones.empty() ||
                nif.GetTextureSlot(shape, texture, 0) == false || texture.empty() ||
                std::ranges::any_of(bones, IsSoftbodyBreastBone))
                continue;

            const auto verts = GlobalVerts(nif, shape);
            std::vector<nifly::Triangle> tris;
            shape->GetTriangles(tris);
            const PointIndex plate(SurfaceSamples(verts, tris));
            std::size_t here = 0;
            for (std::size_t i = 0; i < breastVertices.size(); ++i) {
                const auto bodyVertex = breastVertices[i];
                if (bodyVertex < assets.body.base.size() &&
                    plate.NearestDistance(assets.body.base[bodyVertex]) <= kRigidCoverDistance) {
                    covered[i] = true;
                    ++here;
                }
            }
            if (here * 10 >= breastVertices.size())
                candidates.insert(shape->name.get());
        }

        const auto coverCount = static_cast<std::size_t>(std::ranges::count(covered, true));
        const float coverRatio = static_cast<float>(coverCount) / static_cast<float>(breastVertices.size());
        return coverRatio >= kRigidCoverShare ? candidates : std::set<std::string>{};
    }

    bool TransferSoftbodyWeights(nifly::NifFile& nif, nifly::NiShape* shape,
                                 const std::vector<Vector3>& verts, const SoftbodyAssets& assets,
                                 const SoftbodyConvertOptions& options, bool rigidBreasts) {
        const auto shapeName = shape ? shape->name.get() : std::string{};
        if (!shape || FindUniqueShape(nif, shapeName) != shape)
            throw std::runtime_error("Softbody weight transfer requires a unique Shape name: " + shapeName);

        std::vector<std::string> oldBones;
        if (nif.GetShapeBoneList(shape, oldBones) == 0 || oldBones.empty() ||
            shape->GetNumVertices() != verts.size() || shape->GetNumVertices() > 0xFFFF ||
            assets.body.bones.empty() || assets.body.weights.size() != assets.body.base.size())
            return false;

        std::vector<BoneWeights> own(verts.size());
        std::unordered_map<std::string, nifly::MatTransform> globalToBone;
        nifly::MatTransform globalToSkin;
        if (!nif.CalcShapeTransformGlobalToSkin(shape, globalToSkin))
            throw std::runtime_error("cannot calculate Global-to-Skin transform for Softbody garment: " + shapeName);

        std::set<std::string> usedBones;
        for (std::uint32_t b = 0; b < oldBones.size(); ++b) {
            std::unordered_map<std::uint16_t, float> weights;
            nif.GetShapeBoneWeights(shape, b, weights);
            if (weights.empty()) continue;

            nifly::MatTransform skinToBone;
            if (!nif.GetShapeTransformSkinToBone(shape, b, skinToBone))
                throw std::runtime_error("weighted source bone has no Skin-to-Bone transform: " +
                                         shapeName + " / " + oldBones[b]);
            globalToBone[oldBones[b]] = skinToBone.ComposeTransforms(globalToSkin);

            for (const auto& [vertex, weight] : weights)
                if (vertex < own.size() && weight > 0.0f)
                    own[vertex].emplace_back(oldBones[b], weight);
        }
        // `usedBones` is populated from the mixed output below; at this point only the
        // source per-vertex arrays exist. Checking usedBones here made every garment
        // return false before GT Softbody weights could be transferred.
        if (std::ranges::none_of(own, [](const BoneWeights& weights) { return !weights.empty(); }))
            return false;

        std::set<std::string> bodyBoneSet(options.sourceBodyBones.begin(), options.sourceBodyBones.end());
        bodyBoneSet.insert(assets.body.bones.begin(), assets.body.bones.end());
        const auto isBody = [&](const std::string& bone) { return bodyBoneSet.contains(bone); };

        std::vector<BoneWeights> mixed(verts.size());
        for (std::size_t i = 0; i < verts.size(); ++i) {
            const float distance = assets.bodyIndex.NearestDistance(verts[i]);
            if (distance > kWeightFollowFar) {
                mixed[i] = own[i];
            } else {
                std::map<std::string, float> blend;
                for (const auto& hit : assets.bodyIndex.Query(verts[i], options.k)) {
                    if (hit.index >= assets.body.weights.size()) continue;
                    for (const auto& [boneIndex, weight] : assets.body.weights[hit.index]) {
                        if (boneIndex < assets.body.bones.size())
                            blend[assets.body.bones[boneIndex]] += hit.weight * weight;
                    }
                }
                const float follow = std::clamp((kWeightFollowFar - distance) /
                                                    (kWeightFollowFar - kWeightFollowNear),
                                                0.0f, 1.0f);
                mixed[i] = MixWeights(own[i], BoneWeights(blend.begin(), blend.end()), follow, isBody);
            }
            if (rigidBreasts) mixed[i] = FoldSoftbodyBreasts(mixed[i]);
            mixed[i] = NormalizeSoftbodyBoneWeights(mixed[i]);
            for (const auto& [bone, weight] : mixed[i])
                if (weight >= 1e-4f) usedBones.insert(bone);
        }

        if (usedBones.size() > 256)
            throw std::runtime_error("Softbody garment requires more than 256 skin bones: " + shapeName);
        std::vector<std::string> newBones(usedBones.begin(), usedBones.end());
        std::map<std::string, std::uint16_t> boneIds;
        for (std::size_t i = 0; i < newBones.size(); ++i)
            boneIds.emplace(newBones[i], static_cast<std::uint16_t>(i));

        // Target body bones use GT Softbody bind transforms. Garment-only bones retain their original
        // Global-to-Bone transform and are converted back to this Shape's Skin coordinate system.
        std::vector<int> boneBlockIds;
        boneBlockIds.reserve(newBones.size());
        for (const auto& name : newBones) {
            auto* node = nif.FindBlockByName<nifly::NiNode>(name);
            if (!node)
                throw std::runtime_error("garment NIF is missing required target bone node: " + name);
            boneBlockIds.push_back(static_cast<int>(nif.GetBlockID(node)));
        }
        nif.SetShapeBoneIDList(shape, boneBlockIds);
        std::vector<nifly::MatTransform> expectedSkinToBone(newBones.size());
        for (std::uint32_t b = 0; b < newBones.size(); ++b) {
            const auto& name = newBones[b];
            nifly::MatTransform globalBind;
            const auto target = std::ranges::find(assets.body.bones, name);
            if (target != assets.body.bones.end()) {
                const auto index = static_cast<std::size_t>(target - assets.body.bones.begin());
                if (index >= assets.body.globalToBone.size())
                    throw std::runtime_error("GT Softbody body is missing a bind transform for bone: " + name);
                globalBind = assets.body.globalToBone[index];
            } else if (const auto it = globalToBone.find(name); it != globalToBone.end()) {
                globalBind = it->second;
            } else {
                throw std::runtime_error("no bind transform is available for garment bone: " + name);
            }
            const auto skinToBone = globalBind.ComposeTransforms(globalToSkin.InverseTransform());
            expectedSkinToBone[b] = skinToBone;
            nif.SetShapeTransformSkinToBone(shape, b, skinToBone);
        }

        const auto* skinVertices = nif.GetVertsForShape(shape);
        if (!skinVertices || skinVertices->size() != mixed.size())
            throw std::runtime_error("cannot access skin-space vertices after Softbody bone expansion: " + shapeName);

        if (const auto error = ValidateSoftbodyBoneWeights(newBones, mixed); !error.empty())
            throw std::runtime_error("invalid GT Softbody weights for " + shapeName + ": " + error);

        std::vector<std::unordered_map<std::uint16_t, float>> perBone(newBones.size());
        for (std::size_t i = 0; i < mixed.size(); ++i) {
            for (const auto& [bone, weight] : mixed[i]) {
                const auto found = boneIds.find(bone);
                if (found == boneIds.end())
                    throw std::runtime_error("normalized Softbody weight references an unindexed bone: " + bone);
                if (weight >= 1e-4f)
                    perBone[found->second][static_cast<std::uint16_t>(i)] = weight;
            }
        }

        // NiSkinData is the source used by nifly::UpdateSkinPartitions. BSTriShape also stores
        // per-vertex weights separately, so both representations must be kept in sync.
        for (std::uint32_t b = 0; b < newBones.size(); ++b)
            nif.SetShapeBoneWeights(shapeName, b, perBone[b]);

        if (shape->HasType<nifly::BSTriShape>()) {
            for (std::size_t i = 0; i < mixed.size(); ++i) {
                std::vector<std::uint8_t> ids;
                std::vector<float> values;
                ids.reserve(mixed[i].size());
                values.reserve(mixed[i].size());
                for (const auto& [bone, weight] : mixed[i]) {
                    const auto found = boneIds.find(bone);
                    if (found == boneIds.end())
                        throw std::runtime_error("normalized Softbody weight references an unindexed bone: " + bone);
                    ids.push_back(static_cast<std::uint8_t>(found->second));
                    values.push_back(weight);
                }
                nif.SetShapeVertWeights(shapeName, static_cast<std::uint16_t>(i), ids, values);
            }
        }

        for (std::uint32_t b = 0; b < newBones.size(); ++b) {
            nifly::MatTransform skinToBone;
            if (!nif.GetShapeTransformSkinToBone(shape, b, skinToBone))
                throw std::runtime_error("rewritten bone has no Skin-to-Bone transform: " + shapeName + " / " + newBones[b]);
            if (!skinToBone.IsNearlyEqualTo(expectedSkinToBone[b]))
                throw std::runtime_error("Skin-to-Bone transform changed unexpectedly while writing " +
                                         shapeName + " / " + newBones[b]);

            nifly::BoundingSphere bounds;
            if (!perBone[b].empty()) {
                for (const auto& [vertex, weight] : perBone[b])
                    bounds.center += skinToBone.ApplyTransform((*skinVertices)[vertex]);
                bounds.center /= static_cast<float>(perBone[b].size());
                for (const auto& [vertex, weight] : perBone[b])
                    bounds.radius = std::max(bounds.radius,
                        bounds.center.DistanceTo(skinToBone.ApplyTransform((*skinVertices)[vertex])));
            }
            nif.SetShapeBoneBounds(shapeName, b, bounds);
        }

        // Read the skin palette back after nifly mutates the NIF. This catches stale IDs, duplicate
        // names, and bind-pose changes before a broken mesh can be saved to disk.
        std::vector<std::string> readBackBones;
        std::vector<int> readBackBoneIds;
        if (nif.GetShapeBoneList(shape, readBackBones) != newBones.size() || readBackBones != newBones ||
            nif.GetShapeBoneIDList(shape, readBackBoneIds) != boneBlockIds.size() ||
            readBackBoneIds != boneBlockIds)
            throw std::runtime_error("GT Softbody bone palette did not round-trip for Shape: " + shapeName);

        nifly::MatTransform readBackGlobalToSkin;
        if (!nif.GetShapeTransformGlobalToSkin(shape, readBackGlobalToSkin) ||
            !readBackGlobalToSkin.IsNearlyEqualTo(globalToSkin))
            throw std::runtime_error("Global-to-Skin transform changed while rewriting GT Softbody weights: " + shapeName);

        std::vector<BoneWeights> readBackWeights(mixed.size());
        for (std::uint32_t b = 0; b < readBackBones.size(); ++b) {
            std::unordered_map<std::uint16_t, float> weights;
            nif.GetShapeBoneWeights(shape, b, weights);
            for (const auto& [vertex, weight] : weights)
                if (vertex < readBackWeights.size() && weight >= 1e-4f)
                    readBackWeights[vertex].emplace_back(readBackBones[b], weight);
        }
        for (auto& weights : readBackWeights)
            weights = NormalizeSoftbodyBoneWeights(weights);
        if (const auto error = ValidateSoftbodyBoneWeights(readBackBones, readBackWeights); !error.empty())
            throw std::runtime_error("GT Softbody weights failed read-back validation for " + shapeName + ": " + error);
        for (std::size_t vertex = 0; vertex < mixed.size(); ++vertex) {
            if (readBackWeights[vertex].size() != mixed[vertex].size())
                throw std::runtime_error("vertex-side skin influence count changed during write: " + shapeName);
            for (const auto& [bone, expectedWeight] : mixed[vertex]) {
                const auto actual = std::ranges::find(readBackWeights[vertex], bone,
                                                      &std::pair<std::string, float>::first);
                if (actual == readBackWeights[vertex].end() || std::abs(actual->second - expectedWeight) > 0.001f)
                    throw std::runtime_error("vertex-side skin weight changed during write: " + shapeName + " / " + bone);
            }
        }

        nif.UpdateSkinPartitions(shape);

        // Validate the actual NiSkinData tables used by the Skyrim partition builder, not only
        // BSTriShape's parallel per-vertex weight stream.
        auto* skinInst = nif.GetHeader().GetBlock<nifly::NiSkinInstance>(shape->SkinInstanceRef());
        if (!skinInst)
            throw std::runtime_error("Softbody garment lost its NiSkinInstance: " + shapeName);
        auto* skinData = nif.GetHeader().GetBlock<nifly::NiSkinData>(skinInst->dataRef);
        if (!skinData || skinData->numBones != newBones.size() ||
            skinData->bones.size() != newBones.size())
            throw std::runtime_error("Softbody garment NiSkinData bone count does not match its palette: " + shapeName);

        std::vector<BoneWeights> skinDataWeights(mixed.size());
        for (std::size_t b = 0; b < skinData->bones.size(); ++b) {
            const auto& boneData = skinData->bones[b];
            if (!boneData.boneTransform.IsNearlyEqualTo(expectedSkinToBone[b]))
                throw std::runtime_error("NiSkinData Skin-to-Bone matrix mismatch: " + shapeName + " / " + newBones[b]);
            if (boneData.numVertices != boneData.vertexWeights.size())
                throw std::runtime_error("NiSkinData vertex-weight count is inconsistent: " + shapeName + " / " + newBones[b]);
            for (const auto& weight : boneData.vertexWeights) {
                if (weight.index >= skinDataWeights.size() || !std::isfinite(weight.weight) ||
                    weight.weight <= 0.0f || weight.weight < 1e-4f)
                    throw std::runtime_error("NiSkinData contains an invalid vertex weight: " + shapeName + " / " + newBones[b]);
                skinDataWeights[weight.index].emplace_back(newBones[b], weight.weight);
            }
        }
        if (const auto error = ValidateSoftbodyBoneWeights(newBones, skinDataWeights); !error.empty())
            throw std::runtime_error("NiSkinData failed GT Softbody validation for " + shapeName + ": " + error);

        // The per-bone NiSkinData arrays and the vertex-side data must describe the same weights.
        for (std::size_t vertex = 0; vertex < mixed.size(); ++vertex) {
            if (mixed[vertex].size() != skinDataWeights[vertex].size())
                throw std::runtime_error("NiSkinData influence count differs from vertex data: " + shapeName);
            for (const auto& [bone, expectedWeight] : mixed[vertex]) {
                const auto it = std::ranges::find(skinDataWeights[vertex], bone, &std::pair<std::string, float>::first);
                if (it == skinDataWeights[vertex].end() || std::abs(it->second - expectedWeight) > 0.001f)
                    throw std::runtime_error("NiSkinData weight differs from vertex data: " + shapeName + " / " + bone);
            }
        }

        auto* skinPartition = nif.GetHeader().GetBlock<nifly::NiSkinPartition>(skinInst->skinPartitionRef);
        if (!skinPartition || skinPartition->numPartitions != skinPartition->partitions.size() ||
            skinPartition->partitions.empty())
            throw std::runtime_error("Softbody garment has no valid rebuilt NiSkinPartition: " + shapeName);

        for (std::size_t partIndex = 0; partIndex < skinPartition->partitions.size(); ++partIndex) {
            const auto& part = skinPartition->partitions[partIndex];
            if (part.numBones != part.bones.size() || part.numBones > 80 ||
                part.numVertices != part.vertexMap.size() ||
                part.numVertices != part.boneIndices.size() ||
                part.numVertices != part.vertexWeights.size())
                throw std::runtime_error("Softbody garment partition has inconsistent counts: " +
                                         shapeName + " / partition " + std::to_string(partIndex));
            for (const auto globalBone : part.bones)
                if (globalBone >= newBones.size())
                    throw std::runtime_error("Softbody garment partition references a bone outside its palette: " + shapeName);
            for (std::size_t localVertex = 0; localVertex < part.vertexMap.size(); ++localVertex) {
                const auto globalVertex = part.vertexMap[localVertex];
                if (globalVertex >= mixed.size())
                    throw std::runtime_error("Softbody garment partition vertex map is out of range: " + shapeName);
                const auto& ids = part.boneIndices[localVertex];
                const auto& weights = part.vertexWeights[localVertex];
                const std::array<std::uint8_t, 4> localIds{ids.i1, ids.i2, ids.i3, ids.i4};
                const std::array<float, 4> localWeights{weights.w1, weights.w2, weights.w3, weights.w4};
                float sum = 0.0f;
                for (std::size_t influence = 0; influence < 4; ++influence) {
                    const float weight = localWeights[influence];
                    if (!std::isfinite(weight) || weight < 0.0f)
                        throw std::runtime_error("Softbody garment partition has a non-finite/negative weight: " + shapeName);
                    if (weight <= 0.0f) continue;
                    if (localIds[influence] >= part.bones.size())
                        throw std::runtime_error("Softbody garment partition has an invalid local bone index: " + shapeName);
                    const auto globalBone = part.bones[localIds[influence]];
                    if (globalBone >= newBones.size())
                        throw std::runtime_error("Softbody garment partition bone index is out of range: " + shapeName);
                    sum += weight;
                    const auto it = std::ranges::find(skinDataWeights[globalVertex],
                                                      newBones[globalBone],
                                                      &std::pair<std::string, float>::first);
                    if (it == skinDataWeights[globalVertex].end() || std::abs(it->second - weight) > 0.002f)
                        throw std::runtime_error("Softbody garment partition weight differs from NiSkinData: " + shapeName);
                }
                if (!mixed[globalVertex].empty() && std::abs(sum - 1.0f) > 0.005f)
                    throw std::runtime_error("Softbody garment partition weights are not normalized: " + shapeName);
            }
        }

        std::vector<int> trianglePartitions;
        nifly::NiVector<nifly::BSDismemberSkinInstance::PartitionInfo> partitionInfo;
        if (!nif.GetShapePartitions(shape, partitionInfo, trianglePartitions))
            throw std::runtime_error("Softbody garment partition mapping cannot be read back: " + shapeName);
        std::vector<nifly::Triangle> shapeTriangles;
        if (!shape->GetTriangles(shapeTriangles) || trianglePartitions.size() != shapeTriangles.size())
            throw std::runtime_error("Softbody garment triangle-to-partition mapping is incomplete: " + shapeName);
        for (const int part : trianglePartitions)
            if (part < 0 || static_cast<std::size_t>(part) >= skinPartition->partitions.size())
                throw std::runtime_error("Softbody garment triangle references an invalid partition: " + shapeName);
        return true;
    }

    TriShape SoftbodyMorphsFor(nifly::NifFile& nif, nifly::NiShape* shape,
                               const SoftbodyAssets& assets, const SoftbodyConvertOptions& options) {
        const auto verts = GlobalVerts(nif, shape);
        std::vector<std::vector<PointIndex::Hit>> hits(verts.size());
        for (std::size_t i = 0; i < verts.size(); ++i) {
            if (assets.referenceIndex.NearestDistance(verts[i]) <= options.maxMorphDistance)
                hits[i] = assets.referenceIndex.Query(verts[i], options.k);
        }

        TriShape out{shape->name.get(), {}};
        for (const auto& [name, diff] : assets.referenceSurface.sliders) {
            // This hidden reference slider maps the Softbody template into standard UBE space for FigureTable
            // construction. It is not a garment morph and must never be emitted into an armor TRI.
            if (name == "Soft To DefaultUBE") continue;
            TriMorph morph{name, {}};
            for (std::uint32_t i = 0; i < hits.size(); ++i) {
                if (hits[i].empty()) continue;
                const auto delta = Blend(hits[i], diff);
                if (delta.length() > 1e-5f)
                    morph.diff[i] = OffsetToSkin(nif, shape, delta);
            }
            if (!morph.diff.empty()) out.morphs.push_back(std::move(morph));
        }
        return out;
    }

    std::vector<TriShape> ReadBuiltBodyMorphs(const std::filesystem::path& path, bool bodyPresent,
                                                   const std::vector<std::int32_t>& bodyKeepMap,
                                                   const SoftbodyAssets& assets) {
        if (!bodyPresent) return {};
        auto shapes = ReadTri(path);
        ValidateSoftbodyBodyTri(shapes, assets);
        for (auto& shape : shapes)
            if (shape.name == "Softbody") shape.name = "BaseShape";
        return RemapTriShapeVertices(shapes, "BaseShape", bodyKeepMap);
    }
}  // namespace


BoneWeights FoldSoftbodyBreastWeights(const BoneWeights& weights) {
    return FoldSoftbodyBreasts(weights);
}

bool SoftbodyShapeUsesRigidBreastWeights(const std::vector<std::string>& rigidArmorShapes,
                                         const std::string& shapeName) {
    return std::ranges::find(rigidArmorShapes, shapeName) != rigidArmorShapes.end();
}

void CopySoftbodyPhysicsReferences(nifly::NifFile& destination, nifly::NifFile& builtBody) {
    CopyPhysicsXmlReference(destination, builtBody);
}

BoneWeights NormalizeSoftbodyBoneWeights(const BoneWeights& weights) {
    std::map<std::string, float> merged;
    for (const auto& [bone, weight] : weights) {
        if (bone.empty()) throw std::invalid_argument("Softbody vertex weight has an empty bone name");
        if (!std::isfinite(weight) || weight < 0.0f)
            throw std::invalid_argument("Softbody vertex weight is negative or non-finite: " + bone);
        if (weight >= 1e-4f) merged[bone] += weight;
    }

    BoneWeights out;
    out.reserve(merged.size());
    for (const auto& [bone, weight] : merged)
        if (std::isfinite(weight) && weight >= 1e-4f) out.emplace_back(bone, weight);
    std::ranges::stable_sort(out, [](const auto& a, const auto& b) { return a.second > b.second; });
    if (out.size() > 4) out.resize(4);

    float sum = 0.0f;
    for (const auto& [bone, weight] : out) sum += weight;
    if (!out.empty()) {
        if (!std::isfinite(sum) || sum <= 1e-6f)
            throw std::invalid_argument("Softbody vertex has no finite positive skin-weight sum");
        for (auto& [bone, weight] : out) weight /= sum;
    }
    return out;
}

std::string ValidateSoftbodyBoneWeights(const std::vector<std::string>& bones,
                                        const std::vector<BoneWeights>& perVertex,
                                        float sumTolerance) {
    if (bones.empty()) return "Softbody skin has no bones";
    if (bones.size() > 256) return "Softbody skin exceeds the 8-bit bone-index limit";
    if (!std::isfinite(sumTolerance) || sumTolerance < 0.0f)
        return "Softbody weight validation tolerance is invalid";

    std::set<std::string> boneSet;
    for (const auto& bone : bones) {
        if (bone.empty()) return "Softbody skin contains an empty bone name";
        if (!boneSet.insert(bone).second) return "Softbody skin contains duplicate bone names: " + bone;
    }

    for (std::size_t vertex = 0; vertex < perVertex.size(); ++vertex) {
        const auto& weights = perVertex[vertex];
        if (weights.size() > 4)
            return "Softbody vertex " + std::to_string(vertex) + " exceeds four bone influences";
        std::set<std::string> seen;
        float sum = 0.0f;
        for (const auto& [bone, weight] : weights) {
            if (!boneSet.contains(bone))
                return "Softbody vertex " + std::to_string(vertex) + " references unknown bone: " + bone;
            if (!seen.insert(bone).second)
                return "Softbody vertex " + std::to_string(vertex) + " repeats bone: " + bone;
            if (!std::isfinite(weight) || weight <= 0.0f)
                return "Softbody vertex " + std::to_string(vertex) + " has a non-positive or non-finite weight";
            sum += weight;
        }
        if (!weights.empty() && std::abs(sum - 1.0f) > sumTolerance)
            return "Softbody vertex " + std::to_string(vertex) + " has a non-normalized weight sum";
    }
    return {};
}


SoftbodyConvertReport ConvertSoftbody(const SoftbodyAssets& assets,
                                      const std::filesystem::path& inNif,
                                      const std::filesystem::path& inTri,
                                      const std::filesystem::path& outNif,
                                      const std::filesystem::path& outTri,
                                      const SoftbodyConvertOptions& options) {
    if (options.builtBody.empty() || options.builtBodyTri.empty() || options.bodyTriPath.empty())
        throw std::invalid_argument("Softbody conversion requires builtBody, builtBodyTri, and bodyTriPath");

    nifly::NifFile nif, builtBody;
    if (nif.Load(inNif) != 0) throw std::runtime_error("cannot load UBE-converted NIF: " + PathText(inNif));
    if (builtBody.Load(options.builtBody) != 0)
        throw std::runtime_error("cannot load built GT Softbody body: " + PathText(options.builtBody));

    auto* builtMainBody = FindUniqueShape(builtBody, "Softbody");
    std::vector<nifly::Triangle> builtMainTriangles;
    builtMainBody->GetTriangles(builtMainTriangles);
    if (builtMainBody->GetNumVertices() != assets.body.base.size() ||
        !SameTriangleTopology(builtMainTriangles, assets.body.tris))
        throw std::runtime_error("built GT Softbody main Shape topology does not match the selected UBE-Necoco OSP/OSD profile");

    auto* oldBody = FindUniqueShape(nif, "BaseShape", false);
    const bool bodyPresent = oldBody != nullptr;
    if (!bodyPresent) ImportSoftbodySkeleton(nif, builtBody);

    SoftbodyConvertReport report;
    report.referenceOnlyMorphs = assets.referenceOnlySliders.size();
    const auto rigidShapes = options.rigidArmorDetectionComplete
        ? std::set<std::string>(options.rigidArmorShapes.begin(), options.rigidArmorShapes.end())
        : DetectRigidArmorShapes(nif, assets);
    report.rigidShapes.assign(rigidShapes.begin(), rigidShapes.end());

    std::vector<std::int32_t> bodyKeepMap;
    if (bodyPresent) {
        // Stage 1 leaves a standard UBE BaseShape. Derive its correspondence against the
        // canonical GT Softbody ShapeData, not the _0/_1 built coordinates: BodySlide defaults
        // can move those positions differently by weight variant while vertex identities stay fixed.
        const auto existingVerts = GlobalVerts(nif, oldBody);
        std::vector<nifly::Triangle> existingTriangles;
        oldBody->GetTriangles(existingTriangles);
        const auto derivedBodyKeepMap = DeriveSoftbodyBodyKeepMap(
            existingVerts, existingTriangles, assets.body.base, assets.body.tris);
        if (!options.bodyKeepMap.empty() && options.bodyKeepMap != derivedBodyKeepMap)
            throw std::runtime_error(
                "provided GT Softbody bodyKeepMap does not match the canonical correspondence "
                "derived from the surviving UBE BaseShape");
        bodyKeepMap = derivedBodyKeepMap;
        // All built weight variants must preserve the canonical target index and triangle layout,
        // so the canonical map can safely filter each variant's body geometry and TRI.
        for (const auto* name : kAuxiliaryShapes) {
            const auto& expected = assets.auxiliary.at(name);
            auto* builtShape = FindUniqueShape(builtBody, name);
            std::vector<nifly::Triangle> builtTriangles;
            builtShape->GetTriangles(builtTriangles);
            if (builtShape->GetNumVertices() != expected.base.size() ||
                !SameTriangleTopology(builtTriangles, expected.tris))
                throw std::runtime_error(std::string("built GT Softbody Shape topology does not match the selected OSP/OSD profile: ") + name);
        }
        ReplaceMainBodyFromBuilt(nif, builtBody, oldBody, bodyKeepMap);
        auto* targetBody = FindUniqueShape(nif, "BaseShape");
        if (!rigidShapes.empty()) FoldShapeSoftbodyBreasts(nif, targetBody);
        report.replacedBody.push_back("BaseShape (GT Softbody geometry)");

        for (const auto* sourceName : kSoftbodyExtraShapes) {
            // Keep every auxiliary Shape's GT Softbody skin-instance class and exact partition layout.
            // In particular, SetShapePartitions may upgrade a plain NiSkinInstance to BSDismemberSkinInstance.
            ReplaceShapeFromBody(nif, builtBody, sourceName, sourceName);
            report.addedBodyShapes.push_back(sourceName);
        }
    }

    // The physics XML must also be linked by bodyless outfits: their armor Shapes can still carry
    // Softbody dynamic-bone weights even when BodySlide zapped the BaseShape entirely.
    CopyPhysicsXmlReference(nif, builtBody);

    // Clothing and the retained UBE Hands/Feet surfaces receive GT Softbody's complete reference morph set.
    std::vector<TriShape> transferred;
    for (auto* shape : nif.GetShapes()) {
        const auto name = shape->name.get();
        if (name == "BaseShape") continue;  // body TRI is copied from GT Softbody and filtered with bodyKeepMap
        if (std::ranges::find(kSoftbodyExtraShapes, name) != kSoftbodyExtraShapes.end())
            continue;
        const auto kind = ClassifyShape(nif, shape);
        if (kind != PartKind::Armor && kind != PartKind::Hands && kind != PartKind::Feet) continue;
        if (shape->GetNumVertices() == 0 || (shape->flags & kHiddenFlag)) continue;
        if (kind == PartKind::Armor && TransferSoftbodyWeights(
                nif, shape, GlobalVerts(nif, shape), assets, options,
                SoftbodyShapeUsesRigidBreastWeights(report.rigidShapes, name))) {
            report.weightedShapes.push_back(name);
        }
        auto morphs = SoftbodyMorphsFor(nif, shape, assets, options);
        if (!morphs.morphs.empty()) {
            report.morphedShapes.push_back(name);
            transferred.push_back(std::move(morphs));
        }
    }

    auto existingTri = ReadTri(inTri);
    auto bodyMorphs = ReadBuiltBodyMorphs(options.builtBodyTri, bodyPresent, bodyKeepMap, assets);
    std::vector<std::string> replaceShapes;
    if (bodyPresent) {
        replaceShapes = {"BaseShape", "body_brs", "body_butt", "body_VaginaOut", "body_rigid"};
    }
    auto mergedTri = MergeTriShapes(existingTri, bodyMorphs, replaceShapes);
    mergedTri = MergeTriShapes(mergedTri, transferred);
    SetBodyTri(nif, options.bodyTriPath);

    if (!outNif.parent_path().empty()) std::filesystem::create_directories(outNif.parent_path());
    if (!outTri.parent_path().empty()) std::filesystem::create_directories(outTri.parent_path());
    WriteTri(outTri, mergedTri);
    std::ofstream stream(outNif, std::ios::binary);
    if (!stream || nif.Save(stream) != 0)
        throw std::runtime_error("cannot save Softbody-converted NIF: " + PathText(outNif));
    stream.close();
    if (!stream) throw std::runtime_error("write failed: " + PathText(outNif));
    return report;
}

}  // namespace ubeconv
