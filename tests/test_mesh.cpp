#include "check.h"

#include "ubeconv.h"

#include <algorithm>
#include <fstream>
#include <system_error>

using namespace ubeconv;

TEST(ClassifyTexture_BodyHandsFeetArmor) {
    CHECK(ClassifyTexture("textures\\actors\\character\\female\\femalebody_1.dds", 90.0f) == PartKind::Torso);
    CHECK(ClassifyTexture("Textures/Actors/Character/Female/FemaleBody_1.dds", 5.0f) == PartKind::Feet);
    CHECK(ClassifyTexture("textures\\actors\\character\\female\\femalehands_1.dds", 80.0f) == PartKind::Hands);
    CHECK(ClassifyTexture("textures\\armor\\shlh\\cuirass_d.dds", 90.0f) == PartKind::Armor);
    // Already UBE: never treated as a 3BA body.
    CHECK(ClassifyTexture("textures\\!UBE\\Body\\femalebody_1_d.dds", 90.0f) == PartKind::Armor);
}

TEST(MergeBodies_OffsetsIndicesAndUnionsSliders) {
    SliderBody a, b;
    a.base = {Vector3(0, 0, 0), Vector3(1, 0, 0)};
    a.sliders["Breasts"][1] = Vector3(0, 1, 0);
    b.base = {Vector3(5, 0, 0)};
    b.sliders["BiggerHands"][0] = Vector3(1, 0, 0);
    const auto m = MergeBodies({&a, &b});
    CHECK(m.base.size() == 3);
    CHECK(m.sliders.at("Breasts").count(1) == 1);
    CHECK(m.sliders.at("BiggerHands").count(2) == 1);
}

TEST(Resolve_FirstRootWins) {
    const auto r1 = std::filesystem::temp_directory_path() / "ubeconv_root1";
    const auto r2 = std::filesystem::temp_directory_path() / "ubeconv_root2";
    std::filesystem::remove_all(r1);
    std::filesystem::remove_all(r2);
    std::filesystem::create_directories(r1 / "SliderSets");
    std::filesystem::create_directories(r2 / "SliderSets");
    std::ofstream(r2 / "SliderSets" / "a.osp") << "x";
    CHECK(Resolve({r1, r2}, "SliderSets/a.osp") == r2 / "SliderSets" / "a.osp");
    std::ofstream(r1 / "SliderSets" / "a.osp") << "x";
    CHECK(Resolve({r1, r2}, "SliderSets/a.osp") == r1 / "SliderSets" / "a.osp");
    std::filesystem::remove_all(r1);
    std::filesystem::remove_all(r2);
}

TEST(LoadSliderBody_UnskinnedReferenceLoadsGeometryAndMorphs) {
    namespace fs = std::filesystem;
    struct TempTree {
        fs::path path;
        ~TempTree() { std::error_code ec; fs::remove_all(path, ec); }
    } temp{fs::temp_directory_path() / "ubeconv_unskinned_reference_test"};

    std::error_code ec;
    fs::remove_all(temp.path, ec);
    const auto setDir = temp.path / "SliderSets";
    const auto shapeDir = temp.path / "ShapeData" / "Reference";
    fs::create_directories(setDir);
    fs::create_directories(shapeDir);

    const auto nifPath = shapeDir / "Reference.nif";
    nifly::NifFile nif;
    // The converter targets Skyrim SE BSTriShape data. Its NIF library can add
    // missing normals when recalculating this shape type.
    nif.Create(nifly::NiVersion::getSSE());
    const std::vector<Vector3> verts{
        Vector3(0.0f, 0.0f, 0.0f),
        Vector3(1.0f, 0.0f, 0.0f),
        Vector3(0.0f, 1.0f, 0.0f),
    };
    const std::vector<nifly::Triangle> tris{nifly::Triangle(0, 1, 2)};
    const std::vector<Vector3> normals(verts.size(), Vector3(0.0f, 0.0f, 1.0f));
    auto* sourceShape = nif.CreateShapeFromData("3BA to UBE", &verts, &tris, nullptr, &normals);
    CHECK(sourceShape != nullptr);
    CHECK(sourceShape && sourceShape->HasNormals() && !sourceShape->HasSkinInstance());
    CHECK(nif.Save(nifPath) == 0);

    {
        std::ofstream osp(setDir / "Reference.osp");
        osp << R"(<?xml version="1.0" encoding="UTF-8"?>
<SliderSetInfo version="1">
    <SliderSet name="Reference">
        <DataFolder>Reference</DataFolder>
        <SourceFile>Reference.nif</SourceFile>
        <OutputPath>Meshes\Reference</OutputPath>
        <OutputFile>Reference</OutputFile>
        <Shape>3BA to UBE</Shape>
        <Slider name="3ba" small="0" big="100">
            <Data name="3BA to UBE3ba" target="3BA to UBE" local="true">Reference.osd\3BA to UBE3ba</Data>
        </Slider>
    </SliderSet>
</SliderSetInfo>)";
    }

    std::map<std::string, SparseDiff> osd;
    osd["3BA to UBE3ba"][0] = Vector3(0.0f, 0.0f, 0.25f);
    WriteOsd(shapeDir / "Reference.osd", osd);

    const auto body = LoadSliderBody({temp.path}, "SliderSets/Reference.osp", "Reference", "3BA to UBE");
    CHECK(body.base.size() == 3);
    CHECK(body.normals.size() == 3);
    CHECK(body.tris.size() == 1);
    CHECK(body.bones.empty());
    CHECK(body.globalToBone.empty());
    CHECK(body.weights.size() == body.base.size());
    CHECK(std::ranges::all_of(body.weights, [](const auto& weights) { return weights.empty(); }));
    CHECK(body.sliders.contains("3ba"));
    CHECK(body.sliders.at("3ba").contains(0));
    CHECK_NEAR(body.sliders.at("3ba").at(0).z, 0.25f, 1e-6f);
    CHECK(body.defaults.contains("3ba"));
    CHECK_NEAR(DefaultShape(body, 1)[0].z, 0.25f, 1e-6f);
}

