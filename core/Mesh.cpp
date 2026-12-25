#include "ubeconv.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <map>
#include <stdexcept>
#include <unordered_map>

namespace ubeconv {

namespace {
    // Skin space -> global. Unskinned shapes have no such transform; their vertices are
    // treated as global (true for the body and armor meshes BodySlide produces).
    nifly::MatTransform SkinToGlobal(nifly::NifFile& nif, nifly::NiShape* shape) {
        nifly::MatTransform globalToSkin;
        if (nif.GetShapeTransformGlobalToSkin(shape, globalToSkin))
            return globalToSkin.InverseTransform();

        // A missing stored Global-to-Skin matrix is not an identity transform for skinned meshes.
        // Ask nifly to calculate it from the shape's Skin-to-Bone transforms and node hierarchy.
        if (shape && shape->HasSkinInstance()) {
            if (!nif.CalcShapeTransformGlobalToSkin(shape, globalToSkin))
                throw std::runtime_error("cannot calculate Global-to-Skin transform for skinned Shape: " +
                                         shape->name.get());
            return globalToSkin.InverseTransform();
        }

        // Unskinned geometry is already expressed in global/model space.
        return nifly::MatTransform();
    }
    Vector3 Linear(const nifly::MatTransform& t, const Vector3& v) {
        return t.ApplyTransform(v) - t.ApplyTransform(Vector3());
    }
    std::string Lower(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::replace(s.begin(), s.end(), '/', '\\');
        return s;
    }
}  // namespace

nifly::NiShape* FindShape(nifly::NifFile& nif, const std::string& name) {
    for (auto* s : nif.GetShapes()) {
        if (s->name.get() == name) return s;
    }
    return nullptr;
}

std::vector<Vector3> GlobalVerts(nifly::NifFile& nif, nifly::NiShape* shape) {
    std::vector<Vector3> out;
    const auto* verts = nif.GetVertsForShape(shape);
    if (!verts) return out;
    const auto t = SkinToGlobal(nif, shape);
    out.reserve(verts->size());
    for (const auto& v : *verts) out.push_back(t.ApplyTransform(v));
    return out;
}

void SetGlobalVerts(nifly::NifFile& nif, nifly::NiShape* shape, const std::vector<Vector3>& verts) {
    const auto t = SkinToGlobal(nif, shape).InverseTransform();
    std::vector<Vector3> local;
    local.reserve(verts.size());
    for (const auto& v : verts) local.push_back(t.ApplyTransform(v));
    nif.SetVertsForShape(shape, local);
}

Vector3 OffsetToGlobal(nifly::NifFile& nif, nifly::NiShape* shape, const Vector3& offset) {
    return Linear(SkinToGlobal(nif, shape), offset);
}

Vector3 OffsetToSkin(nifly::NifFile& nif, nifly::NiShape* shape, const Vector3& offset) {
    return Linear(SkinToGlobal(nif, shape).InverseTransform(), offset);
}

std::filesystem::path Resolve(const std::vector<std::filesystem::path>& roots, const std::filesystem::path& rel) {
    for (const auto& root : roots) {
        const auto p = root / rel;
        if (std::filesystem::exists(p)) return p;
    }
    throw std::runtime_error("not found in any BodySlide root: " + PathText(rel));
}

std::vector<std::uint32_t> TopSeam(const std::vector<Vector3>& verts, const std::vector<nifly::Triangle>& tris) {
    std::map<std::array<float, 3>, std::uint32_t> at;
    std::vector<std::uint32_t> weld(verts.size());
    for (std::uint32_t i = 0; i < verts.size(); ++i) weld[i] = at.try_emplace({verts[i].x, verts[i].y, verts[i].z}, i).first->second;
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> edges;
    for (const auto& t : tris) {
        if (t.p1 >= verts.size() || t.p2 >= verts.size() || t.p3 >= verts.size()) continue;
        for (auto [a, b] : {std::pair{t.p1, t.p2}, std::pair{t.p2, t.p3}, std::pair{t.p3, t.p1}}) {
            a = weld[a], b = weld[b];
            if (a != b) ++edges[std::minmax(a, b)];
        }
    }
    std::map<std::uint32_t, std::vector<std::uint32_t>> open;
    for (const auto& [e, count] : edges)
        if (count == 1) open[e.first].push_back(e.second), open[e.second].push_back(e.first);
    if (open.empty()) return {};
    auto start = open.begin()->first;
    for (const auto& [v, next] : open)
        if (verts[v].z > verts[start].z) start = v;
    std::vector<bool> loop(verts.size(), false);
    std::vector<std::uint32_t> todo{start};
    loop[start] = true;
    while (!todo.empty()) {
        const auto v = todo.back();
        todo.pop_back();
        for (const auto n : open[v])
            if (!loop[n]) loop[n] = true, todo.push_back(n);
    }
    std::vector<std::uint32_t> out;
    for (std::uint32_t i = 0; i < verts.size(); ++i)
        if (loop[weld[i]]) out.push_back(i);
    return out;
}

SliderBody LoadSliderBody(const std::vector<std::filesystem::path>& roots, const std::filesystem::path& ospRel,
                          const std::string& setName, const std::string& shapeName) {
    const auto sets = ReadOsp(Resolve(roots, ospRel));
    const auto set = std::find_if(sets.begin(), sets.end(), [&](const OspSet& s) { return s.name == setName; });
    if (set == sets.end()) throw std::runtime_error("slider set not found: " + setName);
    const auto shapeDef = std::find_if(set->shapes.begin(), set->shapes.end(),
                                       [&](const OspShape& s) { return s.name == shapeName; });
    const std::string shapeFolder = shapeDef != set->shapes.end() ? shapeDef->dataFolder : "";

    SliderBody body;
    body.shape = shapeName;
    body.nif = Resolve(roots, std::filesystem::path("ShapeData") / set->dataFolder / set->sourceFile);
    nifly::NifFile nif;
    if (nif.Load(body.nif) != 0) throw std::runtime_error("cannot load " + PathText(body.nif));
    auto* shape = FindShape(nif, shapeName);
    if (!shape) throw std::runtime_error("shape not found: " + shapeName + " in " + PathText(body.nif));
    body.base = GlobalVerts(nif, shape);
    body.normals = GlobalNormals(nif, shape);
    if (shape->GetTriangles(body.tris)) body.neck = TopSeam(body.base, body.tris);

    // Keep one (possibly empty) weight list per vertex. Some BodySlide conversion
    // references are intentionally unskinned: they provide geometry and OSD morphs,
    // but no rig. Do not ask nifly to calculate a skin transform for those shapes.
    body.weights.resize(body.base.size());
    if (shape->HasSkinInstance()) {
        std::vector<std::string> boneNames;
        if (nif.GetShapeBoneList(shape, boneNames) == 0 || boneNames.empty())
            throw std::runtime_error("skinned BodySlide Shape has no bones: " + shapeName);

        // Match SkinToGlobal(): prefer the stored matrix, and calculate it only when
        // the NIF does not store one. A failed calculation on a skinned shape is unsafe.
        nifly::MatTransform globalToSkin;
        if (!nif.GetShapeTransformGlobalToSkin(shape, globalToSkin) &&
            !nif.CalcShapeTransformGlobalToSkin(shape, globalToSkin))
            throw std::runtime_error("cannot calculate Global-to-Skin transform for skinned BodySlide Shape: " +
                                     shapeName);

        for (std::uint32_t b = 0; b < boneNames.size(); ++b) {
            nifly::MatTransform skinToBone;
            if (!nif.GetShapeTransformSkinToBone(shape, b, skinToBone))
                throw std::runtime_error("missing Skin-to-Bone transform for Shape '" + shapeName + "', bone '" + boneNames[b] + "'");
            body.bones.push_back(boneNames[b]);
            body.globalToBone.push_back(skinToBone.ComposeTransforms(globalToSkin));
            std::unordered_map<std::uint16_t, float> w;
            nif.GetShapeBoneWeights(shape, b, w);
            for (const auto& [v, x] : w)
                if (v < body.weights.size() && x > 0.0f) body.weights[v].emplace_back(static_cast<std::uint16_t>(b), x);
        }
    }

    std::map<std::filesystem::path, std::map<std::string, SparseDiff>> osdCache;
    for (const auto& slider : set->sliders) {
        if (slider.uv) continue;  // texture-coordinate morph, not a position offset
        for (const auto& data : slider.data) {
            if (data.target != shapeName || data.osdFile.empty()) continue;
            const std::string folder = data.local || shapeFolder.empty() ? set->dataFolder : shapeFolder;
            const auto osdPath = Resolve(roots, std::filesystem::path("ShapeData") / folder / data.osdFile);
            auto it = osdCache.find(osdPath);
            if (it == osdCache.end()) it = osdCache.emplace(osdPath, ReadOsd(osdPath)).first;
            auto& osd = it->second;
            const auto entry = osd.find(data.entry);
            if (entry == osd.end()) continue;
            auto& out = body.sliders[slider.name];
            for (const auto& [i, d] : entry->second) out[i] = OffsetToGlobal(nif, shape, d);
        }
        const auto value = [&](float v) { return slider.invert ? 1.0f - v / 100.0f : v / 100.0f; };
        const std::array<float, 2> d{value(slider.smallValue), value(slider.big)};
        if (body.sliders.contains(slider.name) && (d[0] != 0.0f || d[1] != 0.0f)) body.defaults[slider.name] = d;
    }
    return body;
}

std::vector<Vector3> DefaultShape(const SliderBody& body, int variant) {
    auto out = body.base;
    for (const auto& [name, value] : body.defaults) {
        const auto it = body.sliders.find(name);
        if (it == body.sliders.end()) continue;
        for (const auto& [i, d] : it->second)
            if (i < out.size()) out[i] += d * value[variant];
    }
    return out;
}

SliderBody MergeBodies(const std::vector<const SliderBody*>& bodies) {
    SliderBody merged;
    std::uint32_t offset = 0;
    float top = -std::numeric_limits<float>::max();
    for (const auto* b : bodies) {
        for (const auto& p : b->base) {
            if (p.z <= top) continue;
            top = p.z;
            merged.neck.clear();
            for (const auto v : b->neck) merged.neck.push_back(v + offset);
        }
        merged.base.insert(merged.base.end(), b->base.begin(), b->base.end());
        merged.normals.insert(merged.normals.end(), b->normals.begin(), b->normals.end());
        for (const auto& [name, diff] : b->sliders) {
            auto& out = merged.sliders[name];
            for (const auto& [i, d] : diff) out[i + offset] = d;
        }
        merged.defaults.insert(b->defaults.begin(), b->defaults.end());
        std::vector<std::uint16_t> remap(b->bones.size());
        for (std::size_t j = 0; j < b->bones.size(); ++j) {
            const auto it = std::find(merged.bones.begin(), merged.bones.end(), b->bones[j]);
            remap[j] = static_cast<std::uint16_t>(it - merged.bones.begin());
            if (it == merged.bones.end()) merged.bones.push_back(b->bones[j]), merged.globalToBone.push_back(b->globalToBone[j]);
        }
        merged.weights.resize(offset + b->base.size());
        for (std::size_t v = 0; v < b->weights.size() && v < b->base.size(); ++v)
            for (const auto& [bone, w] : b->weights[v]) merged.weights[offset + v].emplace_back(remap[bone], w);
        offset += static_cast<std::uint32_t>(b->base.size());
    }
    return merged;
}

std::vector<Vector3> GlobalNormals(nifly::NifFile& nif, nifly::NiShape* shape) {
    std::vector<Vector3> out;
    const auto* normals = nif.GetNormalsForShape(shape);
    if (!normals || normals->empty()) {
        // BodySlide ShapeData nifs ship without normals; derive them (in memory only).
        nif.CalcNormalsForShape(shape, true);
        normals = nif.GetNormalsForShape(shape);
        if (!normals || normals->size() != shape->GetNumVertices()) throw std::runtime_error("no normals for shape " + shape->name.get());
    }
    const auto t = SkinToGlobal(nif, shape);
    out.reserve(normals->size());
    for (const auto& n : *normals) {
        auto g = t.ApplyTransformToDiff(n);
        g.Normalize();
        out.push_back(g);
    }
    return out;
}

bool IsBodyTexture(std::string diffusePath) {
    const auto p = Lower(std::move(diffusePath));
    if (p.find("femalebody") == std::string::npos && p.find("femalehands") == std::string::npos) return false;
    // A clothing texture may carry the word too (clothes\blacksmith\f\blacksmithfemalebody.dds).
    const auto name = p.substr(p.find_last_of('\\') + 1);
    return name.starts_with("femalebody") || name.starts_with("femalehands") ||
           p.find("actors\\character\\") != std::string::npos || p.find("!ube\\") != std::string::npos;
}

PartKind ClassifyTexture(std::string diffusePath, float centroidZ) {
    const auto p = Lower(std::move(diffusePath));
    if (p.find("!ube\\") != std::string::npos) return PartKind::Armor;
    if (p.find("femalehands") != std::string::npos) return PartKind::Hands;
    if (p.find("actors\\character\\female\\femalebody") != std::string::npos) {
        return centroidZ < kFeetMaxZ ? PartKind::Feet : PartKind::Torso;
    }
    return PartKind::Armor;
}

PartKind ClassifyShape(nifly::NifFile& nif, nifly::NiShape* shape) {
    std::string tex;
    nif.GetTextureSlot(shape, tex, 0);
    const auto verts = GlobalVerts(nif, shape);
    float z = 0.0f;
    for (const auto& v : verts) z += v.z;
    if (!verts.empty()) z /= static_cast<float>(verts.size());
    return ClassifyTexture(tex, z);
}

std::vector<nifly::NiShape*> ShapesInTreeOrder(nifly::NifFile& nif) {
    std::vector<nifly::NiShape*> out;
    const auto& hdr = nif.GetHeader();
    const auto visit = [&](const auto& self, nifly::NiNode* node) -> void {
        for (const auto& ref : node->childRefs) {
            if (auto* s = hdr.GetBlock<nifly::NiShape>(ref.index)) out.push_back(s);
            else if (auto* n = hdr.GetBlock<nifly::NiNode>(ref.index)) self(self, n);
        }
    };
    if (auto* root = nif.GetRootNode()) visit(visit, root);
    return out;
}

}  // namespace ubeconv
