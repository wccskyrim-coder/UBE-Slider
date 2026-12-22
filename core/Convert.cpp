#include <fstream>
#include "ubeconv.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <unordered_map>
#include <stdexcept>

namespace ubeconv {

namespace {
    const std::filesystem::path kRefOsp = "RefTemplates/UBE 2.0 TBD and 3BA conversion sliders/3BA to UBE 2.0.osp";

    struct PartSpec {
        const char* osp;
        const char* set;
        const char* shape;
    };
    constexpr PartSpec kTorso{"SliderSets/UBE SE 2.0 Release Body.osp", "UBE SE 2.0 Release Body", "BaseShape"};
    constexpr PartSpec kHands{"SliderSets/UBE SE 2.0 Release Hands.osp", "UBE SE 2.0 Release Hands", "Hands"};
    constexpr PartSpec kFeet{"SliderSets/UBE SE 2.0 Release Feet.osp", "UBE SE 2.0 Release Feet", "Feet"};

    constexpr std::uint32_t kHidden = 1;  // NiAVObject flag: not drawn
    constexpr float kSeamBand = 3.0f;  // kept around a seam the outfit shows, so its triangles survive the cut

    SliderBody LoadPart(const std::vector<std::filesystem::path>& roots, const PartSpec& p) {
        return LoadSliderBody(roots, p.osp, p.set, p.shape);
    }

    // The vertices of a UBE part (at `pos`) cut away: farther than cutDistance from the converted 3BA body, beyond what
    // the full reference body (`refSurface`) is away. Armors carry other 3BA versions (BDO Reborn: up to 0.5 more
    // around the vulva); the plain distance cut the rim of the canal there. UBE's own geometry (farther than cutDistance
    // from the full reference) follows its surroundings (FollowCounterparts).
    std::vector<std::uint32_t> CutAway(const SliderBody& part, const std::vector<Vector3>& pos, std::vector<Vector3> cutCloud,
                                       const PointIndex& refSurface, float cutDistance) {
        const PointIndex cut(std::move(cutCloud));
        std::vector<bool> drop(pos.size(), false), only(pos.size(), false);
        const bool full = !refSurface.Points().empty();
        for (std::uint32_t i = 0; i < pos.size(); ++i) {
            const float ref = full ? refSurface.NearestDistance(pos[i]) : 0.0f;
            drop[i] = cut.NearestDistance(pos[i]) - ref > cutDistance;
            only[i] = ref > cutDistance;
        }
        FollowCounterparts(pos, only, drop);
        std::vector<std::uint32_t> dropped;
        for (std::uint32_t i = 0; i < pos.size(); ++i)
            if (drop[i]) dropped.push_back(i);
        // The top seam (neck, wrist) meets the head or the arm: when the outfit shows most of it, keep all of it and a
        // band below. The 3BA seam lies elsewhere than UBE's, so the plain cut frays it into gaps.
        if (!part.neck.empty()) {
            std::vector<bool> drop(pos.size(), false);
            for (const auto i : dropped) drop[i] = true;
            const auto shown = std::ranges::count_if(part.neck, [&](std::uint32_t v) { return v < pos.size() && !drop[v]; });
            if (static_cast<std::size_t>(shown) * 2 >= part.neck.size()) {
                std::vector<Vector3> seam;
                for (const auto v : part.neck)
                    if (v < pos.size()) seam.push_back(pos[v]);
                const PointIndex seamIndex(std::move(seam));
                std::erase_if(dropped, [&](std::uint32_t i) { return seamIndex.NearestDistance(pos[i]) <= kSeamBand; });
            }
        }
        return dropped;
    }

    // Hangs `shape` (just cloned, the root's last child) where `old` hangs and deletes `old`. Alternate textures (ARMA)
    // pick shapes by their 3D index, the place in the tree.
    void TakePlace(nifly::NifFile& nif, nifly::NiShape* shape, nifly::NiShape* old) {
        auto* root = nif.GetRootNode();
        auto* parent = nif.GetParentNode(old);
        if (root && parent) {
            const auto id = nif.GetBlockID(shape), oldId = nif.GetBlockID(old);
            for (std::uint32_t i = 0; i < root->childRefs.GetSize(); ++i)
                if (root->childRefs.GetBlockRef(i) == id) {
                    root->childRefs.RemoveBlockRef(i);
                    break;
                }
            for (std::uint32_t i = 0; i < parent->childRefs.GetSize(); ++i)
                if (parent->childRefs.GetBlockRef(i) == oldId) parent->childRefs.SetBlockRef(i, id);
        }
        nif.DeleteShape(old);
    }

    // `block` of `src` with its children added to `nif`; returns its block id.
    std::uint32_t CloneFrom(nifly::NifFile& nif, nifly::NifFile& src, const nifly::NiObject* block) {
        auto& hdr = nif.GetHeader();
        auto clone = block->Clone();
        auto* b = clone.get();
        const auto id = hdr.AddBlock(std::move(clone));
        nif.CloneChildren(b, &src);
        // Controllers point back at their target, which CloneChildren leaves at the block id in `src`.
        if (auto* net = dynamic_cast<nifly::NiObjectNET*>(b))
            for (auto* c = hdr.GetBlock(net->controllerRef); c; c = hdr.GetBlock(c->nextControllerRef)) c->targetRef.index = id;
        return id;
    }

    // `shape` takes the shader, texture set and alpha property of `from` (in `src`). False if either has no shader of
    // its own or the normal space differs (the converter writes the vertex normals of `shape`).
    bool CopyMaterial(nifly::NifFile& nif, nifly::NiShape* shape, nifly::NifFile& src, nifly::NiShape* from) {
        auto& hdr = nif.GetHeader();
        auto* shader = nif.GetShader(shape);
        auto* srcShader = src.GetShader(from);
        if (!shape->HasShaderProperty() || !from->HasShaderProperty() || !shader || !srcShader ||
            shader->IsModelSpace() != srcShader->IsModelSpace())
            return false;
        // Blocks another shape shares stay.
        const auto sole = [&](const nifly::NiRef& r) { return !r.IsEmpty() && hdr.GetBlockRefCount(r.index, false) == 1; };
        if (sole(*shape->ShaderPropertyRef())) {
            if (shader->HasTextureSet() && sole(*shader->TextureSetRef())) hdr.DeleteBlock(*shader->TextureSetRef());
            hdr.DeleteBlock(shader->controllerRef);
            hdr.DeleteBlock(*shape->ShaderPropertyRef());
        }
        shape->ShaderPropertyRef()->index = CloneFrom(nif, src, srcShader);
        if (shape->AlphaPropertyRef()) {
            if (sole(*shape->AlphaPropertyRef())) hdr.DeleteBlock(*shape->AlphaPropertyRef());
            shape->AlphaPropertyRef()->Clear();
            if (auto* alpha = src.GetAlphaProperty(from)) shape->AlphaPropertyRef()->index = CloneFrom(nif, src, alpha);
        }
        return true;
    }

    bool SameTriangleTopology(const std::vector<nifly::Triangle>& a, const std::vector<nifly::Triangle>& b) {
        if (a.size() != b.size()) return false;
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
        return makeKeys(a) == makeKeys(b);
    }

    // Splices a body part without the vertices hidden by armor. In GT Softbody mode the built NIF
    // is the actual target mesh, but its topology must match the UBE torso OSD index space exactly.
    TriShape SpliceBody(nifly::NifFile& nif, nifly::NiShape* old, const SliderBody& part,
                        const std::vector<std::uint32_t>& dropped, const std::filesystem::path& built,
                        const std::string& builtShapeName, std::vector<std::int32_t>* keepOut) {
        nifly::NifFile builtNif, dataNif;
        nifly::NifFile* src = &builtNif;
        nifly::NiShape* srcShape = nullptr;
        const bool requireBuilt = !builtShapeName.empty();
        if (!built.empty() && builtNif.Load(built) == 0) {
            srcShape = FindShape(builtNif, requireBuilt ? builtShapeName : part.shape);
            if (requireBuilt && !srcShape)
                throw std::runtime_error("GT Softbody built NIF is missing required Shape: " + builtShapeName);
            if (srcShape && srcShape->GetNumVertices() != part.base.size()) {
                if (requireBuilt)
                    throw std::runtime_error("GT Softbody Shape vertex count does not match the UBE torso cut index space");
                srcShape = nullptr;
            }
            if (srcShape && requireBuilt) {
                std::vector<nifly::Triangle> builtTris;
                srcShape->GetTriangles(builtTris);
                if (!SameTriangleTopology(part.tris, builtTris))
                    throw std::runtime_error("GT Softbody and UBE torso triangle topology differ; refusing index-based body cut");
            }
        } else if (requireBuilt) {
            throw std::runtime_error("cannot load required GT Softbody BodySlide NIF: " + PathText(built));
        }
        if (!srcShape) {
            src = &dataNif;
            if (dataNif.Load(part.nif) != 0) throw std::runtime_error("cannot load " + PathText(part.nif));
            srcShape = FindShape(dataNif, part.shape);
        }
        if (!srcShape) throw std::runtime_error("body shape missing: " + part.shape);

        // The replaced body's partition slots: the engine draws only the slots the armor's ARMA lists.
        std::vector<std::uint16_t> oldSlots;
        std::uint16_t mainSlot = 32;
        {
            nifly::NiVector<nifly::BSDismemberSkinInstance::PartitionInfo> info;
            std::vector<int> triParts;
            if (nif.GetShapePartitions(old, info, triParts) && info.size() > 0) {
                std::vector<std::size_t> count(info.size());
                for (const int p : triParts)
                    if (p >= 0 && static_cast<std::size_t>(p) < count.size()) ++count[static_cast<std::size_t>(p)];
                for (std::uint32_t i = 0; i < info.size(); ++i) oldSlots.push_back(info[i].partID);
                mainSlot = oldSlots[static_cast<std::size_t>(std::ranges::max_element(count) - count.begin())];
            }
        }
        auto* shape = nif.CloneShape(srcShape, part.shape, src);
        if (!shape) throw std::runtime_error("cloning body shape failed: " + part.shape);
        TakePlace(nif, shape, old);

        const auto keep = KeepMap(part.base.size(), dropped);
        if (keepOut) *keepOut = keep;
        if (!dropped.empty()) {
            std::vector<std::uint16_t> idx(dropped.begin(), dropped.end());
            if (nif.DeleteVertsForShape(shape, idx))
                throw std::runtime_error("cut removed the whole body shape: " + part.shape);
        }
        {
            nifly::NiVector<nifly::BSDismemberSkinInstance::PartitionInfo> info;
            std::vector<int> triParts;
            if (nif.GetShapePartitions(shape, info, triParts)) {
                std::vector<std::uint16_t> slots;
                for (std::uint32_t i = 0; i < info.size(); ++i) slots.push_back(info[i].partID);
                const auto adopted = AdoptPartitionSlots(slots, oldSlots, mainSlot);
                if (adopted != slots) {
                    for (std::uint32_t i = 0; i < info.size(); ++i) info[i].partID = adopted[i];
                    nif.SetShapePartitions(shape, info, triParts);
                    nif.UpdateSkinPartitions(shape);
                }
            }
        }

        TriShape ts{part.shape, {}};
        for (const auto& [name, diff] : part.sliders) {
            TriMorph m{name, {}};
            for (const auto& [i, d] : diff) {
                if (i < keep.size() && keep[i] >= 0)
                    m.diff[static_cast<std::uint32_t>(keep[i])] = OffsetToSkin(nif, shape, d);
            }
            if (!m.diff.empty()) ts.morphs.push_back(std::move(m));
        }
        return ts;
    }

    // Per vertex the weights of a skinned shape by bone name, with its bone list. False if the shape is not skinned
    // or its name is not unique (nifly addresses weights by name).
    bool ReadWeights(nifly::NifFile& nif, nifly::NiShape* shape, std::vector<std::string>& bones, std::vector<BoneWeights>& out) {
        std::vector<int> ids;
        const std::string name = shape->name.get();
        if (nif.GetShapeBoneList(shape, bones) == 0 || nif.GetShapeBoneIDList(shape, ids) != bones.size() ||
            shape->GetNumVertices() > 0xFFFF ||
            std::ranges::count_if(nif.GetShapes(), [&](nifly::NiShape* s) { return s->name.get() == name; }) != 1)
            return false;
        out.assign(shape->GetNumVertices(), {});
        for (std::uint32_t b = 0; b < bones.size(); ++b) {
            std::unordered_map<std::uint16_t, float> w;
            nif.GetShapeBoneWeights(shape, b, w);
            for (const auto& [v, x] : w)
                if (v < out.size() && x > 0.0f) out[v].emplace_back(bones[b], x);
        }
        return true;
    }

    // Writes per-vertex weights (bones by name, all in `bones`, the shape's list) with fresh bone bounds and partitions.
    bool WriteWeights(nifly::NifFile& nif, nifly::NiShape* shape, const std::vector<std::string>& bones,
                      const std::vector<BoneWeights>& weights) {
        const std::string name = shape->name.get();
        const auto* skinVerts = nif.GetVertsForShape(shape);
        if (!skinVerts || skinVerts->size() != weights.size()) return false;
        std::map<std::string, std::uint16_t> index;
        for (std::size_t b = 0; b < bones.size(); ++b) index[bones[b]] = static_cast<std::uint16_t>(b);
        std::vector<nifly::MatTransform> skinToBone(bones.size());
        for (std::uint32_t b = 0; b < bones.size(); ++b) nif.GetShapeTransformSkinToBone(shape, b, skinToBone[b]);
        std::vector<std::unordered_map<std::uint16_t, float>> perBone(bones.size());
        for (std::size_t i = 0; i < weights.size(); ++i)
            for (const auto& [bone, w] : weights[i]) perBone[index.at(bone)][static_cast<std::uint16_t>(i)] = w;
        for (std::uint32_t b = 0; b < bones.size(); ++b) {
            nif.SetShapeTransformSkinToBone(shape, b, skinToBone[b]);
            nif.SetShapeBoneWeights(name, b, perBone[b]);
            nifly::BoundingSphere bounds;
            if (!perBone[b].empty()) {
                for (const auto& [v, w] : perBone[b]) bounds.center += skinToBone[b].ApplyTransform((*skinVerts)[v]);
                bounds.center /= static_cast<float>(perBone[b].size());
                for (const auto& [v, w] : perBone[b])
                    bounds.radius = std::max(bounds.radius, bounds.center.DistanceTo(skinToBone[b].ApplyTransform((*skinVerts)[v])));
            }
            nif.SetShapeBoneBounds(name, b, bounds);
        }
        nif.ClearShapeVertWeights(name);
        for (std::size_t i = 0; i < weights.size(); ++i) {
            std::vector<std::uint8_t> boneIds;
            std::vector<float> w;
            for (const auto& [bone, x] : weights[i]) boneIds.push_back(static_cast<std::uint8_t>(index.at(bone))), w.push_back(x);
            nif.SetShapeVertWeights(name, static_cast<std::uint16_t>(i), boneIds, w);
        }
        nif.UpdateSkinPartitions(shape);
        return true;
    }
}  // namespace

std::unique_ptr<Assets> LoadAssets(const std::vector<std::filesystem::path>& roots) {
    auto a = std::make_unique<Assets>();
    a->ref = LoadSliderBody(roots, kRefOsp, "3BA to UBE 2.0", "3BA to UBE");
    if (!a->ref.sliders.contains(a->refSlider)) throw std::runtime_error("reference slider '3ba' missing");
    a->torso = LoadPart(roots, kTorso);
    a->hands = LoadPart(roots, kHands);
    a->feet = LoadPart(roots, kFeet);
    a->ube = MergeBodies({&a->torso, &a->hands, &a->feet});
    a->refIndex = PointIndex(a->ref.base);
    a->ubeIndex = PointIndex(a->ube.base);
    a->refSign = DetectRefSign(a->ref.base, a->ref.sliders.at(a->refSlider), a->ubeIndex);
    // As Convert step 1 moves an armor's 3BA body (default k).
    auto moved = a->ref.base;
    for (auto& v : moved) v += ReshapeOffset(a->ref, a->refIndex, a->ref.sliders.at(a->refSlider), a->refSign, v, ConvertOptions{}.k);
    a->refSurface = PointIndex(SurfaceSamples(moved, a->ref.tris));
    return a;
}

std::vector<std::uint16_t> AdoptPartitionSlots(const std::vector<std::uint16_t>& ube, const std::vector<std::uint16_t>& old,
                                               std::uint16_t main) {
    std::vector<std::uint16_t> out;
    for (const auto slot : ube) out.push_back(std::ranges::find(old, slot) != old.end() ? slot : main);
    return out;
}

void FollowCounterparts(const std::vector<Vector3>& pos, const std::vector<bool>& only, std::vector<bool>& drop) {
    std::vector<Vector3> anchors;
    std::vector<std::uint32_t> ids;
    for (std::uint32_t i = 0; i < pos.size() && i < only.size(); ++i)
        if (!only[i]) anchors.push_back(pos[i]), ids.push_back(i);
    if (anchors.empty() || ids.size() == pos.size()) return;
    const PointIndex index(std::move(anchors));
    for (std::uint32_t i = 0; i < pos.size() && i < only.size() && i < drop.size(); ++i)
        if (only[i]) drop[i] = drop[ids[index.Nearest(pos[i], 1).front()]];
}

std::vector<Vector3> SurfaceSamples(const std::vector<Vector3>& verts, const std::vector<nifly::Triangle>& tris) {
    std::vector<Vector3> out = verts;
    for (const auto& t : tris) {
        if (t.p1 >= verts.size() || t.p2 >= verts.size() || t.p3 >= verts.size()) continue;
        const auto &a = verts[t.p1], &b = verts[t.p2], &c = verts[t.p3];
        out.push_back((a + b) * 0.5f), out.push_back((b + c) * 0.5f), out.push_back((c + a) * 0.5f);
        out.push_back((a + b + c) / 3.0f);
    }
    return out;
}

BoneWeights MixWeights(const BoneWeights& own, const BoneWeights& body, float follow,
                       const std::function<bool(const std::string&)>& isBody) {
    float total = 0.0f, share = 0.0f, bodyTotal = 0.0f;
    for (const auto& [b, w] : own) total += w, share += isBody(b) ? w : 0.0f;
    for (const auto& [b, w] : body) bodyTotal += w;
    if (share <= 0.0f || bodyTotal <= 0.0f) return own;
    std::map<std::string, float> mixed;
    for (const auto& [b, w] : own) mixed[b] += (isBody(b) ? 1.0f - follow : 1.0f) * w / total;
    for (const auto& [b, w] : body) mixed[b] += follow * share / total * w / bodyTotal;
    BoneWeights out;
    for (const auto& [b, w] : mixed)
        if (w > 1e-4f) out.emplace_back(b, w);
    std::ranges::stable_sort(out, [](const auto& x, const auto& y) { return x.second > y.second; });
    if (out.size() > 4) out.resize(4);
    float sum = 0.0f;
    for (const auto& [b, w] : out) sum += w;
    for (auto& [b, w] : out) w /= sum;
    return out;
}

bool TransferWeights(nifly::NifFile& nif, nifly::NiShape* shape, const std::vector<Vector3>& verts, const Assets& a,
                     std::size_t k) {
    const auto& body = a.ube;
    std::vector<std::string> bones;
    std::vector<BoneWeights> own;
    if (body.bones.empty() || body.weights.size() != body.base.size() || verts.size() != shape->GetNumVertices() ||
        !ReadWeights(nif, shape, bones, own))
        return false;

    std::set<std::string> bodyBones(body.bones.begin(), body.bones.end());
    bodyBones.insert(a.ref.bones.begin(), a.ref.bones.end());
    const auto isBody = [&](const std::string& b) { return bodyBones.contains(b); };

    // Only the bones the shape already has: a plate its author kept off the breast and belly bones stays rigid, and no
    // head or genital bone of the UBE body reaches the clothes.
    const std::set<std::string> index(bones.begin(), bones.end());
    std::vector<BoneWeights> mixed(verts.size());
    for (std::size_t i = 0; i < verts.size(); ++i) {
        std::map<std::string, float> blend;
        for (const auto& hit : a.ubeIndex.Query(verts[i], k))
            for (const auto& [bone, w] : body.weights[hit.index])
                if (index.contains(body.bones[bone])) blend[body.bones[bone]] += hit.weight * w;
        const float d = a.ubeIndex.NearestDistance(verts[i]);
        const float follow = std::clamp((kWeightFollowFar - d) / (kWeightFollowFar - kWeightFollowNear), 0.0f, 1.0f);
        mixed[i] = MixWeights(own[i], BoneWeights(blend.begin(), blend.end()), follow, isBody);
    }
    return WriteWeights(nif, shape, bones, mixed);
}

bool IsBreastBone(const std::string& bone) { return bone.find("Breast") != std::string::npos; }

BoneWeights FoldBreasts(const BoneWeights& w, const std::string& target, bool hasTarget) {
    float breast = 0.0f, rest = 0.0f;
    for (const auto& [b, x] : w) (IsBreastBone(b) ? breast : rest) += x;
    if (breast <= 0.0f || (!hasTarget && rest <= 0.0f)) return w;
    std::map<std::string, float> folded;
    for (const auto& [b, x] : w)
        if (!IsBreastBone(b)) folded[b] += x;
    if (hasTarget) folded[target] += breast;
    BoneWeights out(folded.begin(), folded.end());
    std::ranges::stable_sort(out, [](const auto& x, const auto& y) { return x.second > y.second; });
    float sum = 0.0f;
    for (const auto& [b, x] : out) sum += x;
    for (auto& [b, x] : out) x /= sum;
    return out;
}

bool FoldBreastWeights(nifly::NifFile& nif, nifly::NiShape* shape) {
    std::vector<std::string> bones;
    std::vector<BoneWeights> weights;
    if (!ReadWeights(nif, shape, bones, weights) || std::ranges::none_of(bones, IsBreastBone)) return false;
    const bool hasTarget = std::ranges::find(bones, kBreastTarget) != bones.end();
    bool changed = false;
    for (auto& w : weights) {
        auto f = FoldBreasts(w, kBreastTarget, hasTarget);
        changed |= f != w;
        w = std::move(f);
    }
    return changed && WriteWeights(nif, shape, bones, weights);
}

TriShape MorphsFor(const std::string& shapeName, const std::vector<std::vector<PointIndex::Hit>>& hits,
                   const std::map<std::string, SparseDiff>& sliders, const std::function<Vector3(const Vector3&)>& toSkin,
                   const std::vector<Cover>& cover) {
    TriShape ts{shapeName, {}};
    for (const auto& [name, diff] : sliders) {
        TriMorph m{name, {}};
        // shortcut: covers positive values only (the UBE presets'); set negative, the armor sinks a little more than
        // the nipple there. Upgrade: a second morph per sign, if SKEE ever allows that.
        const bool sharp = !cover.empty() && (name.find("Nip") != std::string::npos || name.find("Areola") != std::string::npos);
        for (std::uint32_t i = 0; i < hits.size(); ++i) {
            auto d = Blend(hits[i], diff);
            if (sharp) {
                const auto& c = cover[i];
                float most = 0.0f;
                for (const auto u : c.under)
                    if (const auto it = diff.find(u); it != diff.end()) most = std::max(most, it->second.dot(c.normal));
                if (const float out = d.dot(c.normal); most > out) d += c.normal * (most - out);
            }
            if (d.length() > 1e-5f) m.diff[i] = toSkin(d);
        }
        if (!m.diff.empty()) ts.morphs.push_back(std::move(m));
    }
    return ts;
}

ConvertReport Convert(const Assets& a, const std::filesystem::path& inNif, const std::filesystem::path& outNif,
                      const std::filesystem::path& outTri, const ConvertOptions& opt) {
    nifly::NifFile nif;
    if (nif.Load(inNif) != 0) throw std::runtime_error("cannot load " + PathText(inNif));

    ConvertReport report;
    report.refSign = a.refSign;
    std::vector<TriShape> tri;
    std::array<std::vector<nifly::NiShape*>, 4> bodyShapes;  // indexed by PartKind
    std::array<std::vector<Vector3>, 4> cutClouds;
    std::vector<std::pair<nifly::NiShape*, std::vector<Vector3>>> armor;  // weights follow once the body is spliced
    const auto& refOffsets = a.ref.sliders.at(a.refSlider);

    std::vector<nifly::NiShape*> armorShapes;
    std::vector<std::vector<Vector3>> armorVerts;
    std::vector<bool> armorRigid;  // shown, textured (no SMP collision mesh) and without breast bones in the original
    // A list that names none of the armor shapes belongs to another mesh: ignored rather than dropping everything.
    const auto listed = [&](nifly::NiShape* s) { return std::ranges::find(opt.armorShapes, s->name.get()) != opt.armorShapes.end(); };
    const bool filter = std::ranges::any_of(nif.GetShapes(), [&](nifly::NiShape* s) { return ClassifyShape(nif, s) == PartKind::Armor && listed(s); });
    nifly::NifFile material;
    const bool hasMaterial = !opt.materialSource.empty() && material.Load(opt.materialSource) == 0;
    // The armor shape of that name in the game mesh, when it is the only one.
    const auto materialOf = [&](const std::string& name) -> nifly::NiShape* {
        if (!hasMaterial) return nullptr;
        nifly::NiShape* hit = nullptr;
        for (auto* s : material.GetShapes()) {
            if (s->name.get() != name) continue;
            if (hit) return nullptr;
            hit = s;
        }
        return hit && ClassifyShape(material, hit) == PartKind::Armor ? hit : nullptr;
    };
    for (auto* shape : nif.GetShapes()) {
        const auto kind = ClassifyShape(nif, shape);
        if (kind == PartKind::Armor && filter && !listed(shape)) {
            report.left.push_back(shape->name.get());
            nif.DeleteShape(shape);
            continue;
        }
        auto verts = GlobalVerts(nif, shape);
        // Step 1: move from 3BA shape to UBE shape.
        for (auto& v : verts) v += ReshapeOffset(a.ref, a.refIndex, refOffsets, a.refSign, v, opt.k);

        if (kind != PartKind::Armor) {
            const auto k = static_cast<std::size_t>(kind);
            bodyShapes[k].push_back(shape);
            std::vector<nifly::Triangle> tris;
            shape->GetTriangles(tris);
            const auto samples = SurfaceSamples(verts, tris);
            cutClouds[k].insert(cutClouds[k].end(), samples.begin(), samples.end());
            continue;
        }
        if (auto* from = materialOf(shape->name.get()); from && CopyMaterial(nif, shape, material, from))
            report.material.push_back(shape->name.get());
        armorShapes.push_back(shape);
        armorVerts.push_back(std::move(verts));
        std::vector<std::string> bones;
        std::string tex;
        nif.GetShapeBoneList(shape, bones);
        nif.GetTextureSlot(shape, tex, 0);
        armorRigid.push_back(!(shape->flags & kHidden) && !tex.empty() && !bones.empty() &&
                             std::ranges::none_of(bones, IsBreastBone));
    }

    // The body the armor sits on: the user's built torso when it fits, else the ShapeData bodies. The built one carries
    // the project defaults (NipplesShowUp), its nipples stand further out.
    SliderBody skin;  // base and normals only
    skin.base = a.ube.base;
    skin.normals = a.ube.normals;
    {
        nifly::NifFile built;
        nifly::NiShape* s = nullptr;
        if (!opt.builtTorso.empty() && built.Load(opt.builtTorso) == 0)
            s = FindShape(built, opt.builtTorsoShape.empty() ? a.torso.shape : opt.builtTorsoShape);
        if (!opt.builtTorsoShape.empty() && !s)
            throw std::runtime_error("built target body is missing Shape: " + opt.builtTorsoShape);
        if (s && s->GetNumVertices() == a.torso.base.size()) {
            const auto v = GlobalVerts(built, s);
            const auto n = GlobalNormals(built, s);
            std::ranges::copy(v, skin.base.begin());  // torso occupies the first part of a.ube
            std::ranges::copy(n, skin.normals.begin());
        } else if (!opt.builtTorsoShape.empty()) {
            throw std::runtime_error("GT Softbody main Shape vertex count does not match the UBE torso");
        }
    }
    const PointIndex skinIndex(skin.base);

    // What of each replaced UBE part is cut away like the 3BA original (spliced in step 3). a.ube is torso, hands, feet.
    const std::array<std::pair<PartKind, const SliderBody*>, 3> parts{
        {{PartKind::Torso, &a.torso}, {PartKind::Hands, &a.hands}, {PartKind::Feet, &a.feet}}};
    std::array<std::vector<std::uint32_t>, 4> dropped;
    std::vector<bool> gone(skin.base.size(), false);
    {
        std::size_t offset = 0;
        for (const auto& [kind, part] : parts) {
            const auto k = static_cast<std::size_t>(kind);
            if (!bodyShapes[k].empty()) {
                // The UBE reference, where the cut cloud lies: the same for both weight variants. On the built torso of
                // each weight the cuts differed, and the engine blending _0 and _1 by index tore the skin.
                const std::vector<Vector3> pos(a.ube.base.begin() + offset, a.ube.base.begin() + offset + part->base.size());
                dropped[k] = CutAway(*part, pos, std::move(cutClouds[k]), a.refSurface, opt.cutDistance);
                for (const auto i : dropped[k]) gone[offset + i] = true;
            }
            offset += part->base.size();
        }
    }

    // Step 1b: an even shell off the UBE body, all layers together so they keep their order. Over skin that is cut
    // away (under a cuirass) points inside only shift: pulled out they made the armor stand off.
    LiftOffBody(skin, skinIndex, armorVerts, gone);

    // Rigid armor (kRigidCoverShare): how many breast vertices the body copy keeps that lie under rigid shapes.
    bool rigid = false;
    if (opt.rigidBreasts && !bodyShapes[static_cast<std::size_t>(PartKind::Torso)].empty()) {
        std::vector<std::uint32_t> breast;
        for (std::uint32_t i = 0; i < a.torso.base.size() && i < a.ube.weights.size(); ++i) {
            float w = 0.0f;
            for (const auto& [b, x] : a.ube.weights[i])
                if (IsBreastBone(a.ube.bones[b])) w += x;
            if (w >= kBreastCore && !gone[i]) breast.push_back(i);
        }
        std::vector<bool> covered(breast.size(), false);
        for (std::size_t s = 0; s < armorShapes.size(); ++s) {
            if (!armorRigid[s]) continue;
            std::vector<nifly::Triangle> tris;
            armorShapes[s]->GetTriangles(tris);
            const PointIndex plate(SurfaceSamples(armorVerts[s], tris));
            std::size_t here = 0;
            for (std::size_t j = 0; j < breast.size(); ++j)
                if (plate.NearestDistance(skin.base[breast[j]]) <= kRigidCoverDistance) covered[j] = true, ++here;
            if (here * 10 >= breast.size() && !breast.empty()) report.rigid.push_back(armorShapes[s]->name.get());
        }
        if (!breast.empty())
            report.breastCover = static_cast<float>(std::ranges::count(covered, true)) / static_cast<float>(breast.size());
        rigid = report.breastCover >= kRigidCoverShare;
        if (!rigid) report.rigid.clear();
    }

    for (std::size_t s = 0; s < armorShapes.size(); ++s) {
        auto* shape = armorShapes[s];
        auto& verts = armorVerts[s];
        SetGlobalVerts(nif, shape, verts);
        nif.CalcNormalsForShape(shape);
        nif.CalcTangentsForShape(shape);

        // Step 2: carry the UBE body sliders over as morphs.
        std::vector<std::vector<PointIndex::Hit>> hits(verts.size());
        std::vector<Cover> cover(verts.size());
        for (std::size_t i = 0; i < verts.size(); ++i) {
            hits[i] = a.ubeIndex.Query(verts[i], opt.k);
            const auto n = skinIndex.Nearest(verts[i], 1).front();
            const auto& normal = skin.normals[n];
            const float h = (verts[i] - skin.base[n]).dot(normal);
            if (h < -kLiftDepth || h > kLiftGap + kLiftFade) continue;  // far off the body: the blend is smooth enough
            const auto foot = verts[i] - normal * h;
            cover[i].normal = normal;
            cover[i].under = skinIndex.Nearest(foot, 16);
            std::erase_if(cover[i].under, [&](std::uint32_t m) { return (skin.base[m] - foot).length() > kCoverRadius; });
        }
        auto ts = MorphsFor(shape->name.get(), hits, a.ube.sliders,
                            [&](const Vector3& d) { return OffsetToSkin(nif, shape, d); }, cover);
        if (!ts.morphs.empty()) tri.push_back(std::move(ts));
        report.converted.push_back(shape->name.get());
        armor.emplace_back(shape, std::move(verts));
    }

    // Step 3: replace built-in 3BA body parts with the UBE ones, cut like the originals. The UBE part takes the place
    // of the first 3BA one; further ones (3BA_Vagina) stay hidden, so the shapes after them keep their 3D index.
    for (const auto& [kind, part] : parts) {
        const auto k = static_cast<std::size_t>(kind);
        if (bodyShapes[k].empty()) continue;
        for (auto* s : bodyShapes[k]) report.replacedBody.push_back(s->name.get());
        for (std::size_t i = 1; i < bodyShapes[k].size(); ++i) bodyShapes[k][i]->flags |= kHidden;
        tri.push_back(SpliceBody(nif, bodyShapes[k].front(), *part, dropped[k],
                                 kind == PartKind::Torso ? opt.builtTorso : std::filesystem::path(),
                                 kind == PartKind::Torso ? opt.builtTorsoShape : std::string{},
                                 kind == PartKind::Torso ? &report.bodyKeepMap : nullptr));
    }

    // Step 3b: the armor's body bones move like the UBE body's.
    if (opt.weights) {
        for (const auto& [shape, verts] : armor)
            if (TransferWeights(nif, shape, verts, a, opt.k)) report.weighted.push_back(shape->name.get());
    }

    // Step 3c: under a rigid armor the breasts stop swinging, those of the body copy and of every shape over them.
    if (rigid && opt.foldBreasts)
        for (auto* shape : nif.GetShapes())
            if (FoldBreastWeights(nif, shape)) report.folded.push_back(shape->name.get());

    // Step 4: point RaceMenu/OBody at the morphs.
    SetBodyTri(nif, opt.bodyTriPath);

    for (const auto& p : {outTri, outNif}) {
        if (!p.parent_path().empty()) std::filesystem::create_directories(p.parent_path());
    }
    WriteTri(outTri, tri);
    std::ofstream f(outNif, std::ios::binary);
    if (!f || nif.Save(f) != 0) throw std::runtime_error("cannot save " + PathText(outNif));
    f.close();
    if (!f) throw std::runtime_error("write failed: " + PathText(outNif));
    return report;
}

Vector3 ReshapeOffset(const SliderBody& ref, const PointIndex& index, const SparseDiff& offsets, float sign,
                      const Vector3& v, std::size_t k) {
    const auto local = Blend(index.Query(v, k), offsets) * sign;
    std::vector<PointIndex::Hit> hits;
    float sum = 0.0f;
    Vector3 normal;
    for (const auto i : index.Nearest(v, kReshapeAround)) {
        const float t = (ref.base[i] - v).length() / kReshapeRadius;
        if (t >= 1.0f) continue;
        const float w = (1.0f - t * t) * (1.0f - t * t);
        hits.push_back({i, w});
        sum += w;
        normal += ref.normals[i] * w;
    }
    if (sum <= 1e-6f || normal.length() < 1e-3f) return local;  // far off the body
    for (auto& h : hits) h.weight /= sum;
    const auto smooth = Blend(hits, offsets) * sign;
    // Averaged: in a crease the nearest vertex's normal flips between the walls, and stacked layers crossed.
    normal = normal / normal.length();
    // Outward at least as far as the skin right here grows: fabric spans a crease but never sinks into a bulge.
    return smooth + normal * std::max(0.0f, local.dot(normal) - smooth.dot(normal));
}

void LiftOffBody(const SliderBody& body, const PointIndex& index, std::vector<std::vector<Vector3>>& layers,
                 const std::vector<bool>& cut) {
    const auto fade = [](float x) { return std::clamp(kLiftReach - x, 0.0f, 1.0f); };
    for (auto& verts : layers)
        for (auto& v : verts) {
            const auto n = index.Nearest(v, 1).front();
            const float wall = (v - body.base[n]).dot(body.normals[n]);
            if (wall < -kLiftDepth) continue;
            const auto foot = v - body.normals[n] * wall;
            // Beside the skin's edge (above the neck seam) the height along the edge normal means nothing.
            const float w = fade((foot - body.base[n]).length());
            if (w <= 0.0f) continue;
            // Outward as the skin around: in a crease the nearest wall's normal pushed fabric into the crease.
            Vector3 dir;
            for (const auto m : index.Nearest(foot, 128))
                if ((body.base[m] - foot).length() < kLiftDirRadius) dir += body.normals[m];
            if (dir.length() < 1e-3f) continue;
            dir = dir / dir.length();
            // The height along that same direction: measured along a wall's normal, stacked layers over a crease
            // got their heights from opposite walls and crossed.
            const float h = (v - body.base[n]).dot(dir);
            const bool over = n < cut.size() && cut[n];
            const float target = h >= 0.0f || over ? h + kLiftGap * fade(h) : kLiftGap * std::exp(h / kLiftGap);
            v += dir * ((target - h) * w);
        }
}

void SetBodyTri(nifly::NifFile& nif, const std::string& path) {
    // Every BODYTRI goes, also the one a cloned UBE body shape brings along: SKEE takes the first it finds.
    auto& hdr = nif.GetHeader();
    bool cleared = false;
    for (std::uint32_t i = 0; i < hdr.GetNumBlocks(); ++i) {
        auto* obj = hdr.GetBlock<nifly::NiObjectNET>(i);
        if (!obj) continue;
        for (auto& ref : obj->extraDataRefs) {
            auto* e = hdr.GetBlock<nifly::NiStringExtraData>(ref);
            if (e && e->name.get() == "BODYTRI") ref.Clear(), cleared = true;
        }
    }
    if (cleared) nif.DeleteUnreferencedBlocks<nifly::NiStringExtraData>();
    if (path.empty()) return;
    // On a shape like BodySlide does, not the root: the game drops the root's extra data when it attaches armor.
    const auto shapes = nif.GetShapes();
    if (shapes.empty()) throw std::runtime_error("nif has no shape for BODYTRI");
    const auto shown = std::ranges::find_if(shapes, [](const nifly::NiShape* s) { return !(s->flags & kHidden); });
    auto extra = std::make_unique<nifly::NiStringExtraData>();
    extra->name.get() = "BODYTRI";
    extra->stringData.get() = path;
    nif.AssignExtraData(shown != shapes.end() ? *shown : shapes.front(), std::move(extra));
}

}  // namespace ubeconv
