#include "check.h"

#include "ubeconv.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>

using namespace ubeconv;

TEST(MorphsFor_BlendsAndDropsNegligible) {
    std::map<std::string, SparseDiff> sliders;
    sliders["Breasts"][0] = Vector3(0, 0, 1);
    sliders["Tiny"][0] = Vector3(0, 0, 1e-7f);
    // vertex 0 sits fully on body point 0, vertex 1 has no neighbour with an offset
    const std::vector<std::vector<PointIndex::Hit>> hits{{{0, 1.0f}}, {{5, 1.0f}}};
    const auto ts = MorphsFor("Cuirass", hits, sliders, [](const Vector3& v) { return v; });
    CHECK(ts.name == "Cuirass");
    CHECK(ts.morphs.size() == 1);
    CHECK(ts.morphs[0].name == "Breasts");
    CHECK(ts.morphs[0].diff.size() == 1);
    CHECK_NEAR(ts.morphs[0].diff.at(0).z, 1.0f, 1e-6f);
}

namespace {
    // BODYTRI values on `obj`.
    std::vector<std::string> BodyTris(nifly::NifFile& nif, nifly::NiObjectNET* obj) {
        std::vector<std::string> out;
        for (auto& ref : obj->extraDataRefs) {
            auto* e = nif.GetHeader().GetBlock<nifly::NiStringExtraData>(ref);
            if (e && e->name.get() == "BODYTRI") out.push_back(e->stringData.get());
        }
        return out;
    }
    std::vector<std::string> PhysicsXmls(nifly::NifFile& nif, nifly::NiObjectNET* obj) {
        std::vector<std::string> out;
        for (auto& ref : obj->extraDataRefs) {
            auto* e = nif.GetHeader().GetBlock<nifly::NiStringExtraData>(ref);
            if (e && e->name.get() == "HDT Skinned Mesh Physics Object")
                out.push_back(e->stringData.get());
        }
        return out;
    }
    void AddPhysicsXml(nifly::NifFile& nif, nifly::NiAVObject* obj, const std::string& path) {
        auto extra = std::make_unique<nifly::NiStringExtraData>();
        extra->name.get() = "HDT Skinned Mesh Physics Object";
        extra->stringData.get() = path;
        nif.AssignExtraData(obj, std::move(extra));
    }
    nifly::BSTriShape* AddShape(nifly::NifFile& nif, const std::string& name) {
        auto shape = std::make_unique<nifly::BSTriShape>();
        shape->name.get() = name;
        auto* s = shape.get();
        nif.GetRootNode()->childRefs.AddBlockRef(nif.GetHeader().AddBlock(std::move(shape)));
        return s;
    }
}  // namespace

TEST(SetBodyTri_OnTheFirstShapeReplacesAndRemoves) {
    nifly::NifFile nif;
    nif.Create(nifly::NiVersion::getSK());
    auto* first = AddShape(nif, "clothes");
    auto* base = AddShape(nif, "BaseShape");
    // The cloned UBE body shape brings its own, the root one an older converter wrote.
    for (auto* obj : std::initializer_list<nifly::NiAVObject*>{base, nif.GetRootNode()}) {
        auto stale = std::make_unique<nifly::NiStringExtraData>();
        stale->name.get() = "BODYTRI";
        stale->stringData.get() = R"(!UBE\Body\femalebody_tangent.tri)";
        nif.AssignExtraData(obj, std::move(stale));
    }
    SetBodyTri(nif, "a.tri");
    SetBodyTri(nif, "b.tri");
    CHECK(BodyTris(nif, first) == std::vector<std::string>{"b.tri"});
    CHECK(BodyTris(nif, base).empty());
    CHECK(BodyTris(nif, nif.GetRootNode()).empty());
    SetBodyTri(nif, "");
    CHECK(BodyTris(nif, first).empty());
}

TEST(LiftOffBody_EvenShellKeepsLayerOrder) {
    SliderBody body;
    for (int i = 0; i < 25; ++i) {
        body.base.emplace_back(static_cast<float>(i % 5), static_cast<float>(i / 5), 0.0f);
        body.normals.emplace_back(0.0f, 0.0f, 1.0f);
    }
    const PointIndex index(body.base);
    // A bra 0.5 inside under a shirt 0.1 above, a deep hidden point, a loose skirt far out, a point fading out.
    std::vector<std::vector<Vector3>> layers{{Vector3(2, 2, -0.5f), Vector3(2, 2, -kLiftDepth - 1.0f)},
                                             {Vector3(2, 2, 0.1f), Vector3(2, 2, kLiftReach + 1.0f), Vector3(1, 1, 1.5f)}};
    LiftOffBody(body, index, layers);
    CHECK_NEAR(layers[0][0].z, kLiftGap * std::exp(-0.5f / kLiftGap), 1e-5f);  // out, still under the shirt
    CHECK_NEAR(layers[1][0].z, 0.1f + kLiftGap, 1e-5f);                        // the shell
    CHECK(layers[0][0].z < layers[1][0].z);
    CHECK(layers[0][1].z == -kLiftDepth - 1.0f);                                // hidden, stays
    CHECK(layers[1][1].z == kLiftReach + 1.0f);                                 // beyond the reach
    CHECK_NEAR(layers[1][2].z, 1.5f + kLiftGap * 0.5f, 1e-5f);                  // half way through the fade
    CHECK(layers[0][0].x == 2.0f && layers[0][0].y == 2.0f);
}

TEST(LiftOffBody_OnlyShiftsArmorOverCutSkin) {
    // The same grid with the body cut away: a panty 0.5 inside moves with the shell, not out to the skin.
    SliderBody body;
    for (int i = 0; i < 25; ++i) {
        body.base.emplace_back(static_cast<float>(i % 5), static_cast<float>(i / 5), 0.0f);
        body.normals.emplace_back(0.0f, 0.0f, 1.0f);
    }
    const PointIndex index(body.base);
    std::vector<std::vector<Vector3>> layers{{Vector3(2, 2, -0.5f)}};
    LiftOffBody(body, index, layers, std::vector<bool>(body.base.size(), true));
    CHECK_NEAR(layers[0][0].z, -0.5f + kLiftGap, 1e-5f);
}

TEST(LiftOffBody_LeavesPointsBesideTheSkin) {
    // Above the neck seam: the point lies far beside the last skin vertex, its height there means nothing.
    SliderBody body;
    body.base = {Vector3(0, 0, 0)};
    body.normals = {Vector3(1, 0, 0)};
    const PointIndex index(body.base);
    std::vector<std::vector<Vector3>> layers{{Vector3(0.1f, 0, 3.0f)}};
    LiftOffBody(body, index, layers);
    CHECK(layers[0][0].x == 0.1f);
}

namespace {
    // A flat skin facing +z: n x n vertices, `step` apart.
    SliderBody Grid(int n, float step) {
        SliderBody body;
        for (int i = 0; i < n * n; ++i) {
            body.base.emplace_back(static_cast<float>(i % n) * step, static_cast<float>(i / n) * step, 0.0f);
            body.normals.emplace_back(0.0f, 0.0f, 1.0f);
        }
        return body;
    }
}

TEST(ReshapeOffset_SpansACreaseButFollowsABulge) {
    const auto body = Grid(13, 0.5f);  // 6 x 6
    const PointIndex index(body.base);
    // The skin grows by 1 except along a crease at x = 3, which stays: fabric over the crease goes out too.
    SparseDiff crease, bulge;
    for (std::uint32_t i = 0; i < body.base.size(); ++i) {
        const bool inCrease = std::abs(body.base[i].x - 3.0f) < 0.3f;
        if (!inCrease) crease[i] = Vector3(0, 0, 1);
        if (inCrease && std::abs(body.base[i].y - 3.0f) < 0.3f) bulge[i] = Vector3(0, 0, 1);
    }
    CHECK(ReshapeOffset(body, index, crease, 1.0f, Vector3(3, 3, 0.2f), 8).z > 0.5f);
    // A bump right under the point: as far out as the skin there, not the flatter average around.
    const Vector3 at(3, 3, 0.2f);
    CHECK(ReshapeOffset(body, index, bulge, 1.0f, at, 8).z >= Blend(index.Query(at, 8), bulge).z - 1e-5f);
    CHECK(ReshapeOffset(body, index, bulge, -1.0f, Vector3(3, 3, 0.2f), 8).z < 0.0f);  // the sign flips it
}

TEST(LiftOffBody_InACreaseGoesOutNotSideways) {
    // A V-shaped crease along x = 3: the nearest wall's normal points across it, the skin around points out.
    auto body = Grid(13, 0.5f);
    for (std::size_t i = 0; i < body.base.size(); ++i) {
        const float x = body.base[i].x - 3.0f;
        body.base[i].z = 0.5f * std::abs(x);
        body.normals[i] = (x == 0.0f ? Vector3(0, 0, 1) : Vector3(x > 0 ? -0.5f : 0.5f, 0, 1));
        body.normals[i] = body.normals[i] / body.normals[i].length();
    }
    const PointIndex index(body.base);
    const Vector3 start(3.4f, 3.0f, 0.15f);  // just inside the right wall
    std::vector<std::vector<Vector3>> layers{{start}};
    LiftOffBody(body, index, layers);
    const auto moved = layers[0][0] - start;
    CHECK(moved.z > 0.1f);
    CHECK(std::abs(moved.x) < 0.2f * moved.z);
}

TEST(MorphsFor_CoverKeepsANippleTipUnder) {
    std::map<std::string, SparseDiff> sliders;
    sliders["NippleLength"][0] = Vector3(0, 0, 1.0f);  // the tip moves out
    sliders["Breasts"][0] = Vector3(0, 0, 1.0f);        // not a nipple slider: blended only
    const std::vector<std::vector<PointIndex::Hit>> hits{{{0, 0.25f}, {1, 0.75f}}};
    const std::vector<Cover> cover{{{0, 1}, Vector3(0, 0, 1)}};
    const auto ts = MorphsFor("clothes", hits, sliders, [](const Vector3& v) { return v; }, cover);
    CHECK(ts.morphs.size() == 2);
    for (const auto& m : ts.morphs) CHECK_NEAR(m.diff.at(0).z, m.name == "NippleLength" ? 1.0f : 0.25f, 1e-6f);
}

TEST(SignedDistances_PlaneInsideOutside) {
    std::vector<Vector3> body, normals;
    for (int i = 0; i < 25; ++i) {
        body.emplace_back(static_cast<float>(i % 5), static_cast<float>(i / 5), 0.0f);
        normals.emplace_back(0.0f, 0.0f, 1.0f);
    }
    const auto d = SignedDistances({Vector3(2, 2, 1.0f), Vector3(2, 2, -0.5f), Vector3(1, 3, 0.0f)}, body, normals);
    CHECK(d.size() == 3);
    CHECK_NEAR(d[0], 1.0f, 1e-5f);
    CHECK_NEAR(d[1], -0.5f, 1e-5f);
    CHECK_NEAR(d[2], 0.0f, 1e-5f);
    CHECK(SignedDistances({Vector3(0, 0, 0)}, {}, {}).empty());
}

TEST(MergeBodies_ConcatenatesNormals) {
    SliderBody a, b;
    a.base = {Vector3(0, 0, 0)};
    a.normals = {Vector3(0, 0, 1)};
    b.base = {Vector3(1, 0, 0), Vector3(2, 0, 0)};
    b.normals = {Vector3(1, 0, 0), Vector3(0, 1, 0)};
    const auto m = MergeBodies({&a, &b});
    CHECK(m.normals.size() == 3);
    CHECK_NEAR(m.normals[0].z, 1.0f, 1e-6f);
    CHECK_NEAR(m.normals[1].x, 1.0f, 1e-6f);
    CHECK_NEAR(m.normals[2].y, 1.0f, 1e-6f);
}


TEST(BuildFigureTable_MapsSourceMorphsIntoGTSoftbodyTarget) {
    SliderBody target, source, reference, standardUbe;
    target.shape = "Softbody";
    target.base = {Vector3(0, 0, 0)};
    target.sliders["SoftbodyBreasts"][0] = Vector3(0, 0, 1);

    source.shape = "3BA";
    source.base = {Vector3(0, 0, 0)};
    source.sliders["Breasts"][0] = Vector3(0, 0, 1);

    reference.shape = "Softbody";
    reference.base = {Vector3(0, 0, 0)};
    SparseDiff softToDefaultUbe;
    softToDefaultUbe[0] = Vector3(0.2f, 0, 0);

    // The hidden Soft To DefaultUBE mapping should point toward standard UBE space.
    standardUbe.base = {Vector3(0.2f, 0, 0)};
    const PointIndex standardUbeIndex(standardUbe.base);
    const float sign = DetectRefSign(reference.base, softToDefaultUbe, standardUbeIndex);
    CHECK_NEAR(sign, 1.0f, 1e-6f);

    FigureOptions options;
    options.regularization = 0.01f;
    options.lo = -2.0f;
    options.hi = 2.0f;
    options.k = 1;
    options.neckWeight = 1.0f;
    options.neckReach = 0.0f;
    const auto table = BuildFigureTable(target, source, reference, softToDefaultUbe, sign, options);
    const auto output = ConvertFigure(table, {{"Breasts", 1.0f}});
    CHECK(output.contains("SoftbodyBreasts"));
    CHECK(output.at("SoftbodyBreasts") > 0.9f);
    CHECK(output.at("SoftbodyBreasts") <= 1.0f);
}

TEST(MergeMorphSurfaces_CombinesShapeIndicesAndMorphs) {
    SliderBody a, b;
    a.shape = "Softbody";
    a.base = {Vector3(0, 0, 0), Vector3(1, 0, 0)};
    a.normals = {Vector3(0, 0, 1), Vector3(0, 0, 1)};
    a.sliders["Breasts"][1] = Vector3(0, 0, 2);
    a.defaults["Breasts"] = {0.0f, 0.0f};

    b.shape = "body_brs";
    b.base = {Vector3(2, 0, 0)};
    b.normals = {Vector3(0, 0, 1)};
    b.sliders["Breasts"][0] = Vector3(0, 1, 0);
    b.sliders["Boobs Squeeze"][0] = Vector3(0, 0, 1);
    b.defaults["Breasts"] = {0.0f, 0.0f};

    const auto merged = MergeMorphSurfaces({&a, &b});
    CHECK(merged.shape == "MorphSurface");
    CHECK(merged.base.size() == 3);
    CHECK(merged.normals.size() == 3);
    CHECK_NEAR(merged.base[2].x, 2.0f, 1e-6f);
    CHECK_NEAR(merged.sliders.at("Breasts").at(1).z, 2.0f, 1e-6f);
    CHECK_NEAR(merged.sliders.at("Breasts").at(2).y, 1.0f, 1e-6f);
    CHECK_NEAR(merged.sliders.at("Boobs Squeeze").at(2).z, 1.0f, 1e-6f);
    CHECK(merged.weights.empty());
    CHECK(merged.bones.empty());
}

TEST(MergeMorphSurfaces_RejectsInconsistentShapeData) {
    SliderBody a, b;
    a.base = {Vector3(0, 0, 0)};
    a.normals = {Vector3(0, 0, 1)};
    b.base = {Vector3(1, 0, 0)};
    bool threw = false;
    try {
        (void)MergeMorphSurfaces({&a, &b});
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(DeriveSoftbodyBodyKeepMap_AcceptsDifferentTopologyWhenUbeIsExactSubset) {
    const std::vector<Vector3> existingVerts{
        Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0)};
    const std::vector<nifly::Triangle> existingTris{nifly::Triangle(0, 1, 2)};
    const std::vector<Vector3> targetVerts{
        Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0), Vector3(1, 1, 0)};
    const std::vector<nifly::Triangle> targetTris{
        nifly::Triangle(0, 1, 2), nifly::Triangle(1, 3, 2)};

    const auto keep = DeriveSoftbodyBodyKeepMap(existingVerts, existingTris, targetVerts, targetTris);
    CHECK(keep.size() == 4);
    CHECK(keep[0] == 0);
    CHECK(keep[1] == 1);
    CHECK(keep[2] == 2);
    CHECK(keep[3] == -1);
}

TEST(DeriveSoftbodyBodyKeepMap_RejectsNonSubsetTriangleTopology) {
    const std::vector<Vector3> existingVerts{
        Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0)};
    const std::vector<nifly::Triangle> existingTris{nifly::Triangle(0, 1, 2)};
    const std::vector<Vector3> targetVerts{
        Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0), Vector3(1, 1, 0)};
    const std::vector<nifly::Triangle> targetTris{
        nifly::Triangle(0, 1, 3), nifly::Triangle(1, 3, 2)};

    bool threw = false;
    try {
        (void)DeriveSoftbodyBodyKeepMap(existingVerts, existingTris, targetVerts, targetTris);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(DeriveSoftbodyBodyKeepMap_RejectsVerticesOutsideMatchTolerance) {
    const std::vector<Vector3> existingVerts{Vector3(0, 0, 0)};
    const std::vector<nifly::Triangle> existingTris;
    const std::vector<Vector3> targetVerts{Vector3(2, 0, 0), Vector3(3, 0, 0)};
    const std::vector<nifly::Triangle> targetTris;

    bool threw = false;
    try {
        (void)DeriveSoftbodyBodyKeepMap(existingVerts, existingTris, targetVerts, targetTris);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(DeriveSoftbodyBodyKeepMap_RejectsManyToOneVertexMatches) {
    const std::vector<Vector3> existingVerts{
        Vector3(0, 0, 0), Vector3(0.1f, 0, 0)};
    const std::vector<nifly::Triangle> existingTris;
    const std::vector<Vector3> targetVerts{
        Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0)};
    const std::vector<nifly::Triangle> targetTris;

    bool threw = false;
    try {
        (void)DeriveSoftbodyBodyKeepMap(existingVerts, existingTris, targetVerts, targetTris);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(ValidateSoftbodyBodyTri_AcceptsInRangeMainAndAuxMorphs) {
    SoftbodyAssets assets;
    assets.body.base = {Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0)};
    assets.auxiliary["body_brs"].base = {Vector3(0, 0, 0), Vector3(1, 0, 0)};

    const std::vector<TriShape> shapes{
        {"Softbody", {{"Breasts", {{2, Vector3(0, 0, 1)}}}}},
        {"body_brs", {{"Breasts", {{1, Vector3(0, 1, 0)}}}}},
    };
    ValidateSoftbodyBodyTri(shapes, assets);
}

TEST(ValidateSoftbodyBodyTri_RejectsOutOfRangeAuxiliaryMorphIndex) {
    SoftbodyAssets assets;
    assets.body.base = {Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0)};
    assets.auxiliary["body_brs"].base = {Vector3(0, 0, 0), Vector3(1, 0, 0)};

    const std::vector<TriShape> shapes{
        {"Softbody", {}},
        {"body_brs", {{"Breasts", {{2, Vector3(0, 1, 0)}}}}},
    };
    bool threw = false;
    try {
        ValidateSoftbodyBodyTri(shapes, assets);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(ValidateSoftbodyBodyTri_RejectsDuplicateMorphsAndNonFiniteDeltas) {
    SoftbodyAssets assets;
    assets.body.base = {Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0)};

    const std::vector<TriShape> duplicateMorphs{
        {"Softbody", {
            {"Breasts", {{0, Vector3(0, 0, 1)}}},
            {"Breasts", {{1, Vector3(0, 0, 1)}}},
        }},
    };
    bool duplicateThrew = false;
    try {
        ValidateSoftbodyBodyTri(duplicateMorphs, assets);
    } catch (const std::runtime_error&) {
        duplicateThrew = true;
    }
    CHECK(duplicateThrew);

    const std::vector<TriShape> nonFinite{
        {"Softbody", {{"Breasts", {{0, Vector3(std::numeric_limits<float>::quiet_NaN(), 0, 0)}}}}},
    };
    bool nonFiniteThrew = false;
    try {
        ValidateSoftbodyBodyTri(nonFinite, assets);
    } catch (const std::runtime_error&) {
        nonFiniteThrew = true;
    }
    CHECK(nonFiniteThrew);
}

TEST(ValidateSoftbodyBodyTri_RejectsDuplicateShapesAndMissingMainBody) {
    SoftbodyAssets assets;
    assets.body.base = {Vector3(0, 0, 0)};

    const std::vector<TriShape> duplicateShapes{
        {"Softbody", {}},
        {"Softbody", {}},
    };
    bool duplicateThrew = false;
    try {
        ValidateSoftbodyBodyTri(duplicateShapes, assets);
    } catch (const std::runtime_error&) {
        duplicateThrew = true;
    }
    CHECK(duplicateThrew);

    bool missingThrew = false;
    try {
        ValidateSoftbodyBodyTri({}, assets);
    } catch (const std::runtime_error&) {
        missingThrew = true;
    }
    CHECK(missingThrew);
}

TEST(ValidateSoftbodyBodyTri_RejectsMissingAuxiliaryShape) {
    SoftbodyAssets assets;
    assets.body.base = {Vector3(0, 0, 0)};
    assets.auxiliary["body_brs"].base = {Vector3(1, 0, 0)};
    assets.auxiliary["body_butt"].base = {Vector3(2, 0, 0)};

    const std::vector<TriShape> shapes{
        {"Softbody", {}},
        {"body_brs", {}},
    };
    bool threw = false;
    try {
        ValidateSoftbodyBodyTri(shapes, assets);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(ValidateSoftbodyBodyTri_RejectsPreRenamedBaseShapeAlias) {
    SoftbodyAssets assets;
    assets.body.base = {Vector3(0, 0, 0)};

    const std::vector<TriShape> shapes{
        {"Softbody", {}},
        {"BaseShape", {}},
    };
    bool threw = false;
    try {
        ValidateSoftbodyBodyTri(shapes, assets);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(MergeBodies_MergesBonesByName) {
    SliderBody a, b;
    a.base = {Vector3(0, 0, 0)};
    a.bones = {"Spine", "Pelvis"};
    a.globalToBone.resize(2);
    a.weights = {{{1, 1.0f}}};
    b.base = {Vector3(1, 0, 0)};
    b.bones = {"Pelvis", "Hand"};
    b.globalToBone.resize(2);
    b.weights = {{{0, 0.25f}, {1, 0.75f}}};
    const auto m = MergeBodies({&a, &b});
    CHECK((m.bones == std::vector<std::string>{"Spine", "Pelvis", "Hand"}));
    CHECK(m.weights.size() == 2);
    CHECK(m.weights[0].size() == 1 && m.weights[0][0].first == 1);
    CHECK(m.weights[1].size() == 2 && m.weights[1][0].first == 1 && m.weights[1][1].first == 2);
    CHECK_NEAR(m.weights[1][1].second, 0.75f, 1e-6f);
}

TEST(DefaultShape_AddsProjectDefaults) {
    SliderBody b;
    b.base = {Vector3(0, 0, 0), Vector3(1, 0, 0)};
    b.sliders["Skinny"][1] = Vector3(0, 0, 2);
    b.defaults["Skinny"] = {1.0f, 0.0f};
    CHECK_NEAR(DefaultShape(b, 0)[1].z, 2.0f, 1e-6f);
    CHECK_NEAR(DefaultShape(b, 1)[1].z, 0.0f, 1e-6f);
    CHECK_NEAR(DefaultShape(b, 0)[0].z, 0.0f, 1e-6f);
}

TEST(SurfaceSamples_CoverATrianglesMiddle) {
    // A 3BA leg triangle with edges of 3: its center is 1.73 from every corner, past the cut distance of 1.
    const std::vector<Vector3> v{Vector3(0, 0, 0), Vector3(3, 0, 0), Vector3(1.5f, 2.598f, 0)};
    const auto s = SurfaceSamples(v, {nifly::Triangle(0, 1, 2), nifly::Triangle(0, 1, 9)});  // the second is invalid
    CHECK(s.size() == 3 + 4);
    const Vector3 center(1.5f, 0.866f, 0);
    CHECK(PointIndex(v).NearestDistance(center) > 1.0f);
    CHECK(PointIndex(s).NearestDistance(center) < 1.0f);
}

TEST(FollowCounterparts_CanalFollowsTheSkinAroundIt) {
    // Skin at x 0 and x 10, a canal (UBE's own) next to each. The armor keeps the skin at 0 and cuts the one at 10; the
    // distance cut dropped both canals.
    const std::vector<Vector3> pos{Vector3(0, 0, 0), Vector3(0, 0, -4), Vector3(10, 0, 0), Vector3(10, 0, -4)};
    const std::vector<bool> only{false, true, false, true};
    std::vector<bool> drop{false, true, true, true};
    FollowCounterparts(pos, only, drop);
    CHECK(!drop[0] && !drop[1]);
    CHECK(drop[2] && drop[3]);
    // Without any vertex that has a counterpart nothing changes.
    std::vector<bool> all{true, false};
    FollowCounterparts({Vector3(0, 0, 0), Vector3(1, 0, 0)}, {true, true}, all);
    CHECK(all[0] && !all[1]);
}

TEST(MixWeights_ReplacesBodyBonesKeepsOwn) {
    const auto isBody = [](const std::string& b) { return b.starts_with("NPC"); };
    auto find = [](const BoneWeights& w, const std::string& b) {
        for (const auto& [n, x] : w)
            if (n == b) return x;
        return 0.0f;
    };
    // Half skirt, half 3BA spine: the spine half goes to the UBE body's split, the skirt half stays.
    const auto m = MixWeights({{"Skirt", 0.5f}, {"NPC Spine", 0.5f}}, {{"NPC Pelvis", 3.0f}, {"NPC Spine", 1.0f}}, 1.0f, isBody);
    CHECK_NEAR(find(m, "Skirt"), 0.5f, 1e-5f);
    CHECK_NEAR(find(m, "NPC Pelvis"), 0.375f, 1e-5f);
    CHECK_NEAR(find(m, "NPC Spine"), 0.125f, 1e-5f);
    CHECK(m.front().first == "Skirt");  // largest first
    // follow 0: unchanged; only own bones: unchanged.
    const auto kept = MixWeights({{"NPC Spine", 1.0f}}, {{"NPC Pelvis", 1.0f}}, 0.0f, isBody);
    CHECK_NEAR(find(kept, "NPC Spine"), 1.0f, 1e-5f);
    CHECK(MixWeights({{"Skirt", 1.0f}}, {{"NPC Pelvis", 1.0f}}, 1.0f, isBody).size() == 1);
    // At most 4 bones, normalized.
    const auto four = MixWeights({{"NPC A", 1.0f}}, {{"NPC B", 1}, {"NPC C", 1}, {"NPC D", 1}, {"NPC E", 1}, {"NPC F", 2}}, 1.0f, isBody);
    CHECK(four.size() == 4);
    float sum = 0.0f;
    for (const auto& [n, x] : four) sum += x;
    CHECK_NEAR(sum, 1.0f, 1e-5f);
    CHECK(four.front().first == "NPC F");
}

TEST(FoldBreasts_MovesBreastWeightsToTheTarget) {
    auto find = [](const BoneWeights& w, const std::string& b) {
        for (const auto& [n, x] : w)
            if (n == b) return x;
        return 0.0f;
    };
    CHECK(IsBreastBone("L Breast01") && IsBreastBone("R Breast03") && IsBreastBone("NPC L Breast"));
    CHECK(!IsBreastBone("NPC Spine2 [Spn2]") && !IsBreastBone("NPC Belly"));
    const std::string spine = kBreastTarget;
    // Breast share onto the spine, which the vertex had already.
    const auto m = FoldBreasts({{"L Breast01", 0.3f}, {"L Breast02", 0.2f}, {spine, 0.4f}, {"NPC L Clavicle [LClv]", 0.1f}}, spine, true);
    CHECK(m.size() == 2);
    CHECK_NEAR(find(m, spine), 0.9f, 1e-5f);
    CHECK_NEAR(find(m, "NPC L Clavicle [LClv]"), 0.1f, 1e-5f);
    CHECK(m.front().first == spine);
    // A vertex on the breast only goes to the spine whole.
    const auto only = FoldBreasts({{"R Breast03", 1.0f}}, spine, true);
    CHECK(only.size() == 1 && only.front().first == spine);
    // Without the target: spread over the other bones; with none left: unchanged.
    const auto spread = FoldBreasts({{"L Breast01", 0.5f}, {"NPC Spine1 [Spn1]", 0.5f}}, spine, false);
    CHECK(spread.size() == 1 && std::abs(find(spread, "NPC Spine1 [Spn1]") - 1.0f) < 1e-5f);
    const auto kept = FoldBreasts({{"L Breast01", 1.0f}}, spine, false);
    CHECK(kept.size() == 1 && kept.front().first == "L Breast01");
    // No breast bone: unchanged.
    CHECK(FoldBreasts({{spine, 1.0f}}, spine, true).size() == 1);
}

TEST(TopSeam_FindsTheOpenLoopAtTheTop) {
    // An open tube from z 0 to z 2 in rings of four; the top ring has a split vertex (a UV seam) at the same position.
    std::vector<Vector3> v;
    for (int z = 0; z <= 2; ++z)
        for (const auto& [x, y] : {std::pair{1, 0}, std::pair{0, 1}, std::pair{-1, 0}, std::pair{0, -1}})
            v.emplace_back(float(x), float(y), float(z) + 0.1f * x);  // slanted rings
    v.push_back(v[8]);  // index 12: the split copy of vertex 8
    std::vector<nifly::Triangle> tris;
    for (std::uint16_t r = 0; r < 2; ++r)
        for (std::uint16_t k = 0; k < 4; ++k) {
            const std::uint16_t a = r * 4 + k, b = r * 4 + (k + 1) % 4;
            const std::uint16_t c = a + 4, d = (r == 1 && b == 4) ? 12 : b + 4;
            tris.push_back({a, b, d});
            tris.push_back({a, d, c});
        }
    const auto seam = TopSeam(v, tris);
    CHECK(seam == std::vector<std::uint32_t>({8, 9, 10, 11, 12}));
    CHECK(TopSeam(v, {}).empty());
}

TEST(MergeBodies_KeepsTheNeckOfTheHighestBody) {
    SliderBody low, high;
    low.base = {Vector3(0, 0, 0), Vector3(0, 0, 1)};
    low.neck = {1};
    high.base = {Vector3(0, 0, 5)};
    high.neck = {0};
    CHECK(MergeBodies({&low, &high}).neck == std::vector<std::uint32_t>({2}));
    CHECK(MergeBodies({&high, &low}).neck == std::vector<std::uint32_t>({0}));
}

TEST(IsBodyTexture_IncludesUbe) {
    CHECK(IsBodyTexture("textures\\actors\\character\\female\\femalebody_1.dds"));
    CHECK(IsBodyTexture("Textures/!UBE/Body/FemaleBody_1_d.dds"));
    CHECK(IsBodyTexture("textures\\!ube\\body\\femalehands_1_d.dds"));
    CHECK(!IsBodyTexture("textures\\armor\\shlh\\cuirass_d.dds"));
    CHECK(IsBodyTexture("textures\\actors\\character\\argonianfemale\\argonianfemalebody.dds"));
    CHECK(IsBodyTexture("textures\\Eidolon\\Skins\\Liska\\FemaleBody_1_D.dds"));
    // Clothing named after the body it covers (STATUS.md item 27).
    CHECK(!IsBodyTexture("textures\\clothes\\blacksmith\\f\\BlacksmithFemaleBody.dds"));
}

TEST(FaceTri_ReadsInFileOrderAndWritesBack) {
    // FRTRI003 with 3 vertices, 1 triangle, no UVs, 1 morph and a tail byte.
    std::string bytes = "FRTRI003";
    const auto put = [&](auto v) { bytes.append(reinterpret_cast<const char*>(&v), sizeof v); };
    for (std::int32_t h : {3, 1, 0, 0, 0, 0, 0, 1, 0, 0}) put(h);
    bytes.append(16, '\0');
    for (float f : {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f}) put(f);
    for (std::int32_t i : {0, 1, 2}) put(i);
    put(std::int32_t(6));
    bytes.append("Mood1", 6);
    put(0.5f);
    for (std::int16_t d : {1, 2, 3, 0, 0, 0, -4, 0, 2}) put(d);
    bytes.push_back('T');
    const auto file = std::filesystem::temp_directory_path() / "ubeconv_facetri.tri";
    std::ofstream(file, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));

    auto tri = ReadFaceTri(file);
    CHECK(tri.verts.size() == 3);
    CHECK_NEAR(tri.verts[0].x, 1.0f, 0.0f);
    CHECK_NEAR(tri.verts[0].z, 3.0f, 0.0f);
    CHECK_NEAR(tri.verts[2].x, 7.0f, 0.0f);
    CHECK(tri.tris.size() == 1 && tri.tris[0].p2 == 1);
    CHECK(tri.morphs.size() == 1 && tri.morphs[0].name == "Mood1");
    CHECK_NEAR(tri.morphs[0].deltas[0].x, 0.5f, 1e-6f);
    CHECK_NEAR(tri.morphs[0].deltas[2].x, -2.0f, 1e-6f);

    tri.morphs[0].deltas[1] = Vector3(0, 1, 0);
    WriteFaceTri(file, tri);
    const auto back = ReadFaceTri(file);
    CHECK(back.tail == "T");
    CHECK_NEAR(back.morphs[0].deltas[1].y, 1.0f, 1e-4f);
    CHECK_NEAR(back.morphs[0].deltas[2].x, -2.0f, 1e-4f);
    std::filesystem::remove(file);
}

TEST(DistanceOf_ByIndexAndNearest) {
    const std::vector<Vector3> a{Vector3(0, 0, 0), Vector3(1, 0, 0)};
    const std::vector<Vector3> same{Vector3(0, 0, 1), Vector3(1, 0, 3)};
    const auto r = DistanceOf("S", a, same);
    CHECK(r.byIndex);
    CHECK_NEAR(r.mean, 2.0f, 1e-5f);
    CHECK_NEAR(r.max, 3.0f, 1e-5f);
    const std::vector<Vector3> other{Vector3(0, 0, 0.5f), Vector3(5, 5, 5), Vector3(9, 9, 9)};
    const auto n = DistanceOf("S", a, other);
    CHECK(!n.byIndex);
    CHECK_NEAR(n.max, 1.118034f, 1e-4f);  // (1,0,0) -> (0,0,0.5)
}

// Runs only where the (non-redistributable) test data is unpacked; see docs/TESTING-pending.md (test-data layout).
TEST(Integration_CuirassKeepsClearance) {
    const char* root = std::getenv("UBECOMP_TESTDATA");
    if (!root) {
        std::printf("  skipped: UBECOMP_TESTDATA not set\n");
        return;
    }
    const std::filesystem::path d(root);
    const std::vector<std::filesystem::path> roots{d / "ube/0base/CalienteTools/Bodyslide", d / "refs/CalienteTools/Bodyslide"};
    const auto src = d / "shlh3ba/Sav'Har Life Hunter 2K/CalienteTools/BodySlide/ShapeData/[Zen] - SHLH Cuirass v2/[Zen] - SHLH Cuirass v2.nif";
    const auto out = std::filesystem::temp_directory_path() / "ubeconv_it_cuirass.nif";
    const auto assets = LoadAssets(roots);
    const auto outTri = std::filesystem::path(out).replace_extension(".tri");
    ConvertOptions opt;
    opt.bodyTriPath = "armor\\test\\cuirass.tri";    const auto r = Convert(*assets, src, out, outTri, opt);
    CHECK(!r.replacedBody.empty());
    {
        const auto tri = ReadTri(outTri);
        for (const char* name : {"BaseShape", "Cuirass"}) {
            const TriShape* t = nullptr;
            for (const auto& ts : tri) if (ts.name == name) t = &ts;
            CHECK(t && !t->morphs.empty());
        }
        nifly::NifFile nif;
        CHECK(nif.Load(out) == 0);
        const auto* base = nif.FindBlockByName<nifly::NiShape>("BaseShape");
        CHECK(base && base->GetNumVertices() > 0 && base->GetNumVertices() < assets->torso.base.size());
        std::string bodyTri;
        auto* first = nif.GetShapes().front();  // SetBodyTri puts it on the first shape
        if (first) {
            for (auto& ref : first->extraDataRefs) {
                auto* e = nif.GetHeader().GetBlock<nifly::NiStringExtraData>(ref);
                if (e && e->name.get() == "BODYTRI") bodyTri = e->stringData.get();
            }
        }
        CHECK(bodyTri == opt.bodyTriPath);
        // TransferWeights gives weights only to the bones the armor shape already had.
        nifly::NifFile in;
        CHECK(in.Load(src) == 0);
        std::vector<std::string> before, after;
        auto* cs = in.FindBlockByName<nifly::NiShape>("Cuirass");
        auto* co = nif.FindBlockByName<nifly::NiShape>("Cuirass");
        CHECK(cs && co && in.GetShapeBoneList(cs, before) > 0 && nif.GetShapeBoneList(co, after) == before.size());
        // Alternate textures (ARMA) pick shapes by their 3D index, the place in the tree: the armor keeps it.
        const auto order = [](nifly::NifFile& f) {
            std::vector<std::string> names;
            for (const auto* s : ShapesInTreeOrder(f)) names.push_back(s->name.get());
            return names;
        };
        const auto was = order(in), is = order(nif);
        CHECK(was.size() == is.size());
        for (const auto& name : r.converted) {
            const auto a = std::ranges::find(was, name) - was.begin(), b = std::ranges::find(is, name) - is.begin();
            CHECK(a == b);
        }
    }
    const auto before = Clearance(src, assets->ref);
    const auto after = Clearance(out, assets->ube);
    const auto find = [](const std::vector<ShapeClearance>& v) -> const ShapeClearance* {
        for (const auto& c : v) if (c.shape == "Cuirass") return &c;
        return nullptr;
    };
    const auto* a = find(before);
    const auto* b = find(after);
    CHECK(a && b && a->distances.size() == b->distances.size() && !a->distances.empty());
    if (!a || !b || a->distances.size() != b->distances.size()) return;
    std::size_t insideA = 0, insideB = 0;
    double change = 0.0;
    for (std::size_t i = 0; i < a->distances.size(); ++i) {
        insideA += a->distances[i] < -kInsideTolerance;
        insideB += b->distances[i] < -kInsideTolerance;
        change += std::abs(a->distances[i] - b->distances[i]);
    }
    const std::size_t slack = std::max<std::size_t>(5, a->distances.size() / 100);
    CHECK(insideB <= insideA + slack);
    CHECK(change / static_cast<double>(a->distances.size()) < 0.4);  // LiftOffBody keeps kLiftGap: 0.26 measured
    std::error_code ec;
    std::filesystem::remove(out, ec);
    std::filesystem::remove(outTri, ec);
}

// ConvertOptions::materialSource: armor shapes take the game mesh's material (PGPatcher patches the game mesh, never
// the ShapeData). Same test data as above.
TEST(Integration_MaterialFromGameMesh) {
    const char* root = std::getenv("UBECOMP_TESTDATA");
    if (!root) {
        std::printf("  skipped: UBECOMP_TESTDATA not set\n");
        return;
    }
    const std::filesystem::path d(root);
    const std::vector<std::filesystem::path> roots{d / "ube/0base/CalienteTools/Bodyslide", d / "refs/CalienteTools/Bodyslide"};
    const auto src = d / "shlh3ba/Sav'Har Life Hunter 2K/CalienteTools/BodySlide/ShapeData/[Zen] - SHLH Cuirass v2/[Zen] - SHLH Cuirass v2.nif";
    const auto tmp = std::filesystem::temp_directory_path();
    const auto game = tmp / "ubeconv_it_material_game.nif";
    const auto out = tmp / "ubeconv_it_material.nif";
    const auto outTri = tmp / "ubeconv_it_material.tri";
    // The "patched" game mesh: another diffuse, an alpha property and a shader flag on the cuirass.
    std::string pbr = "textures\\pbr\\armor\\test\\cuirass.dds";
    std::uint32_t flags = 0;
    {
        nifly::NifFile g;
        CHECK(g.Load(src) == 0);
        auto* c = g.FindBlockByName<nifly::NiShape>("Cuirass");
        CHECK(c && g.GetShader(c));
        if (!c || !g.GetShader(c)) return;
        g.SetTextureSlot(c, pbr, 0);
        g.AssignAlphaProperty(c, std::make_unique<nifly::NiAlphaProperty>());
        auto* sh = dynamic_cast<nifly::BSLightingShaderProperty*>(g.GetShader(c));
        CHECK(sh);
        if (!sh) return;
        sh->shaderFlags2 ^= 1u << 31;
        flags = sh->shaderFlags2;
        std::ofstream f(game, std::ios::binary);
        CHECK(g.Save(f) == 0);
    }
    const auto assets = LoadAssets(roots);
    ConvertOptions opt;
    opt.bodyTriPath = "armor\\test\\cuirass.tri";
    opt.materialSource = game;
    const auto r = Convert(*assets, src, out, outTri, opt);
    CHECK(std::ranges::find(r.material, "Cuirass") != r.material.end());
    CHECK(r.material.size() <= r.converted.size());
    {
        nifly::NifFile nif, in;
        CHECK(nif.Load(out) == 0 && in.Load(src) == 0);
        auto* c = nif.FindBlockByName<nifly::NiShape>("Cuirass");
        auto* cs = in.FindBlockByName<nifly::NiShape>("Cuirass");
        CHECK(c && cs && c->GetNumVertices() == cs->GetNumVertices());  // geometry still from the ShapeData
        if (c) {
            std::string tex;
            nif.GetTextureSlot(c, tex, 0);
            CHECK(tex == pbr);
            CHECK(nif.GetAlphaProperty(c) != nullptr);
            auto* sh = dynamic_cast<nifly::BSLightingShaderProperty*>(nif.GetShader(c));
            CHECK(sh && sh->shaderFlags2 == flags);
        }
        // The body copy keeps its own skin material.
        auto* base = nif.FindBlockByName<nifly::NiShape>("BaseShape");
        std::string skin;
        if (base) nif.GetTextureSlot(base, skin, 0);
        CHECK(IsBodyTexture(skin));
    }
    std::error_code ec;
    for (const auto& p : {game, out, outTri}) std::filesystem::remove(p, ec);
}

TEST(AdoptPartitionSlots_ForeignSlotsTakeTheReplacedBodysMain) {
    // UBE's pelvis partition 53: the armor's ARMA lists only 32, the engine would hide those triangles.
    CHECK((AdoptPartitionSlots({32, 53}, {32}, 32) == std::vector<std::uint16_t>{32, 32}));
    // Slots the replaced body had stay.
    CHECK((AdoptPartitionSlots({32, 52}, {32, 52}, 32) == std::vector<std::uint16_t>{32, 52}));
    // Another main slot (a body split into 32 and 49 by the armor author).
    CHECK((AdoptPartitionSlots({32, 53}, {49}, 49) == std::vector<std::uint16_t>{49, 49}));
}


TEST(FoldSoftbodyBreastWeights_RigidArmorOnlyFoldsDynamicRig) {
    const BoneWeights input{
        {"NPC L Breast", 0.30f},
        {"Soft_LBreast", 0.20f},
        {"SmpBrsGravity00", 0.10f},
        {"NPC Spine2 [Spn2]", 0.10f},
        {"NPC Pelvis [Pelv]", 0.30f},
    };
    const auto folded = FoldSoftbodyBreastWeights(input);
    CHECK(folded.size() == 2);
    CHECK_NEAR(folded[0].second, 0.70f, 1e-5f);
    CHECK(folded[0].first == "NPC Spine2 [Spn2]");
    CHECK(folded[1].first == "NPC Pelvis [Pelv]");
    CHECK_NEAR(folded[1].second, 0.30f, 1e-5f);
}

TEST(FoldSoftbodyBreastWeights_LeavesNonBreastWeightsUntouched) {
    const BoneWeights input{
        {"NPC Pelvis [Pelv]", 0.65f},
        {"NPC Spine2 [Spn2]", 0.35f},
    };
    const auto folded = FoldSoftbodyBreastWeights(input);
    CHECK(folded == input);
}


TEST(NormalizeSoftbodyBoneWeights_PrunesTinyMergesAndCapsFourInfluences) {
    const auto normalized = NormalizeSoftbodyBoneWeights({
        {"NPC Spine2 [Spn2]", 0.40f},
        {"Soft_L101", 0.30f},
        {"Soft_L101", 0.10f},
        {"NPC Pelvis [Pelv]", 0.20f},
        {"Soft_R101", 0.15f},
        {"Skirt", 0.10f},
        {"Tiny", 0.00001f},
    });
    CHECK(normalized.size() == 4);
    auto weightOf = [&](const std::string& bone) {
        for (const auto& [name, weight] : normalized)
            if (name == bone) return weight;
        return 0.0f;
    };
    CHECK_NEAR(weightOf("NPC Spine2 [Spn2]"), 0.40f / 1.15f, 1e-5f);
    CHECK_NEAR(weightOf("Soft_L101"), 0.40f / 1.15f, 1e-5f);
    CHECK_NEAR(weightOf("NPC Pelvis [Pelv]"), 0.20f / 1.15f, 1e-5f);
    CHECK_NEAR(weightOf("Soft_R101"), 0.15f / 1.15f, 1e-5f);
    CHECK_NEAR(weightOf("Skirt"), 0.0f, 1e-6f);
    CHECK_NEAR(weightOf("Tiny"), 0.0f, 1e-6f);
    float sum = 0.0f;
    for (const auto& [name, weight] : normalized) sum += weight;
    CHECK_NEAR(sum, 1.0f, 1e-5f);
}

TEST(ValidateSoftbodyBoneWeights_AcceptsValidFourInfluenceData) {
    const std::vector<std::string> bones{"NPC Spine2 [Spn2]", "Soft_L101", "NPC Pelvis [Pelv]", "Skirt"};
    const std::vector<BoneWeights> weights{
        {{"NPC Spine2 [Spn2]", 0.40f}, {"Soft_L101", 0.30f},
         {"NPC Pelvis [Pelv]", 0.20f}, {"Skirt", 0.10f}},
        {},
    };
    CHECK(ValidateSoftbodyBoneWeights(bones, weights).empty());
}

TEST(ValidateSoftbodyBoneWeights_RejectsUnknownDuplicateAndUnnormalizedInfluences) {
    const std::vector<std::string> bones{"NPC Spine2 [Spn2]", "Soft_L101"};
    CHECK(!ValidateSoftbodyBoneWeights(bones, {{{"MissingBone", 1.0f}}}).empty());
    CHECK(!ValidateSoftbodyBoneWeights(bones, {{{"Soft_L101", 0.4f}, {"Soft_L101", 0.6f}}}).empty());
    CHECK(!ValidateSoftbodyBoneWeights(bones, {{{"Soft_L101", 0.4f}}}).empty());
}

TEST(NormalizeSoftbodyBoneWeights_RejectsInvalidNumbers) {
    bool negative = false, notFinite = false;
    try { (void)NormalizeSoftbodyBoneWeights({{"Soft_L101", -0.1f}}); }
    catch (const std::invalid_argument&) { negative = true; }
    try { (void)NormalizeSoftbodyBoneWeights({{"Soft_L101", std::numeric_limits<float>::quiet_NaN()}}); }
    catch (const std::invalid_argument&) { notFinite = true; }
    CHECK(negative);
    CHECK(notFinite);
}

TEST(SoftbodyRigidFoldPolicy_IsScopedToDetectedArmorShapes) {
    const std::vector<std::string> rigidShapes{"RigidBreastplate", "HardCorset"};
    CHECK(SoftbodyShapeUsesRigidBreastWeights(rigidShapes, "RigidBreastplate"));
    CHECK(SoftbodyShapeUsesRigidBreastWeights(rigidShapes, "HardCorset"));
    CHECK(!SoftbodyShapeUsesRigidBreastWeights(rigidShapes, "LooseShirt"));
    CHECK(!SoftbodyShapeUsesRigidBreastWeights(rigidShapes, "SMPCloth"));
    CHECK(!SoftbodyShapeUsesRigidBreastWeights(rigidShapes, "Skirt"));
}

TEST(SoftbodyRigidFoldPolicy_NormalGarmentsKeepDynamicBreastWeights) {
    const std::vector<std::string> rigidShapes{"RigidBreastplate"};
    const BoneWeights source{
        {"NPC L Breast", 0.30f},
        {"Soft_LBreast", 0.20f},
        {"SmpBrsGravity00", 0.10f},
        {"NPC Pelvis [Pelv]", 0.40f},
    };
    const auto convertFor = [&](const std::string& shape) {
        auto weights = source;
        if (SoftbodyShapeUsesRigidBreastWeights(rigidShapes, shape))
            weights = FoldSoftbodyBreastWeights(weights);
        return NormalizeSoftbodyBoneWeights(weights);
    };
    const auto shirt = convertFor("LooseShirt");
    const auto breastplate = convertFor("RigidBreastplate");
    const auto weightOf = [](const BoneWeights& weights, const std::string& name) {
        const auto it = std::ranges::find(weights, name, &std::pair<std::string, float>::first);
        return it == weights.end() ? 0.0f : it->second;
    };

    CHECK_NEAR(weightOf(shirt, "Soft_LBreast"), 0.20f, 1e-5f);
    CHECK_NEAR(weightOf(shirt, "SmpBrsGravity00"), 0.10f, 1e-5f);
    CHECK_NEAR(weightOf(shirt, "NPC L Breast"), 0.30f, 1e-5f);
    CHECK_NEAR(weightOf(breastplate, "Soft_LBreast"), 0.0f, 1e-6f);
    CHECK_NEAR(weightOf(breastplate, "SmpBrsGravity00"), 0.0f, 1e-6f);
    CHECK_NEAR(weightOf(breastplate, "NPC L Breast"), 0.0f, 1e-6f);
    CHECK_NEAR(weightOf(breastplate, "NPC Spine2 [Spn2]"), 0.60f, 1e-5f);
    CHECK_NEAR(weightOf(breastplate, "NPC Pelvis [Pelv]"), 0.40f, 1e-5f);
}

TEST(CopySoftbodyPhysicsReferences_PreservesOutfitSmpOnBodylessNif) {
    nifly::NifFile outfit, builtBody;
    outfit.Create(nifly::NiVersion::getSK());
    builtBody.Create(nifly::NiVersion::getSK());

    // BodySlide may zap BaseShape from an outfit; the converter must link GT Softbody XML at the root instead.
    auto* cuirass = AddShape(outfit, "Cuirass");
    auto* softbody = AddShape(builtBody, "Softbody");
    (void)cuirass;
    AddPhysicsXml(outfit, outfit.GetRootNode(), "meshes\\armor\\sample\\cuirass_smp.xml");
    AddPhysicsXml(builtBody, softbody, "meshes\\actors\\character\\character assets\\softbodyFix.xml");

    CopySoftbodyPhysicsReferences(outfit, builtBody);
    auto rootLinks = PhysicsXmls(outfit, outfit.GetRootNode());
    CHECK(std::ranges::count(rootLinks, "meshes\\armor\\sample\\cuirass_smp.xml") == 1);
    CHECK(std::ranges::count(rootLinks, "meshes\\actors\\character\\character assets\\softbodyFix.xml") == 1);

    // A second pass is idempotent: it must not add duplicate XML links.
    CopySoftbodyPhysicsReferences(outfit, builtBody);
    rootLinks = PhysicsXmls(outfit, outfit.GetRootNode());
    CHECK(std::ranges::count(rootLinks, "meshes\\armor\\sample\\cuirass_smp.xml") == 1);
    CHECK(std::ranges::count(rootLinks, "meshes\\actors\\character\\character assets\\softbodyFix.xml") == 1);
}
