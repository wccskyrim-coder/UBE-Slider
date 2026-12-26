#include "check.h"

#include "ubeconv.h"

#include <cstdio>
#include <fstream>
#include <limits>

using namespace ubeconv;

namespace {
    std::filesystem::path Temp(const char* name) { return std::filesystem::temp_directory_path() / name; }

    TriMorph MakeMorph(const std::string& name,
                       std::initializer_list<std::pair<std::uint32_t, Vector3>> deltas) {
        TriMorph morph;
        morph.name = name;
        for (const auto& [index, delta] : deltas) morph.diff.emplace(index, delta);
        return morph;
    }

    TriShape MakeShape(const std::string& name, std::initializer_list<TriMorph> morphs) {
        TriShape shape;
        shape.name = name;
        shape.morphs.assign(morphs.begin(), morphs.end());
        return shape;
    }

    void WriteRawOsd(const std::filesystem::path& file,
                     const std::vector<std::pair<std::string,
                         std::vector<std::pair<std::uint16_t, Vector3>>>>& entries) {
        std::ofstream out(file, std::ios::binary);
        const auto put = [&](auto value) {
            out.write(reinterpret_cast<const char*>(&value), sizeof(value));
        };
        const auto putName = [&](const std::string& name) {
            put(static_cast<std::uint8_t>(name.size()));
            out.write(name.data(), static_cast<std::streamsize>(name.size()));
        };
        put(std::uint32_t(0x4F534400));
        put(std::uint32_t(1));
        put(static_cast<std::uint32_t>(entries.size()));
        for (const auto& [name, diffs] : entries) {
            putName(name);
            put(static_cast<std::uint16_t>(diffs.size()));
            for (const auto& [index, delta] : diffs) {
                put(index);
                put(delta.x);
                put(delta.y);
                put(delta.z);
            }
        }
    }

    void WriteRawTri(const std::filesystem::path& file, float multiplier,
                     std::initializer_list<std::uint16_t> indices, std::uint16_t uvMorphCount = 0,
                     bool extraTrailingByte = false) {
        std::ofstream out(file, std::ios::binary);
        out.write("PIRT", 4);
        const auto put = [&](auto value) {
            out.write(reinterpret_cast<const char*>(&value), sizeof(value));
        };
        const auto putName = [&](const std::string& name) {
            put(static_cast<std::uint8_t>(name.size()));
            out.write(name.data(), static_cast<std::streamsize>(name.size()));
        };
        put(std::uint16_t(1));
        putName("Softbody");
        put(std::uint16_t(1));
        putName("Breasts");
        put(multiplier);
        put(static_cast<std::uint16_t>(indices.size()));
        for (const auto index : indices) {
            put(index);
            put(std::int16_t(32767));
            put(std::int16_t(0));
            put(std::int16_t(0));
        }
        put(uvMorphCount);
        if (extraTrailingByte) put(std::uint8_t(0xAA));
    }

    void WriteRawTriWithUv(const std::filesystem::path& file, float multiplier,
                           std::initializer_list<std::uint16_t> indices) {
        std::ofstream out(file, std::ios::binary);
        const auto put = [&](auto value) {
            out.write(reinterpret_cast<const char*>(&value), sizeof(value));
        };
        const auto putName = [&](const std::string& name) {
            put(static_cast<std::uint8_t>(name.size()));
            out.write(name.data(), static_cast<std::streamsize>(name.size()));
        };
        out.write("PIRT", 4);
        put(std::uint16_t(0));
        put(std::uint16_t(1));
        putName("Softbody");
        put(std::uint16_t(1));
        putName("UVTest");
        put(multiplier);
        put(static_cast<std::uint16_t>(indices.size()));
        for (const auto index : indices) {
            put(index);
            put(std::int16_t(32767));
            put(std::int16_t(-16384));
        }
    }

    void WriteRawTriWithNames(const std::filesystem::path& file,
                              const std::vector<std::pair<std::string, std::vector<std::string>>>& shapes) {
        std::ofstream out(file, std::ios::binary);
        const auto put = [&](auto value) {
            out.write(reinterpret_cast<const char*>(&value), sizeof(value));
        };
        const auto putName = [&](const std::string& name) {
            put(static_cast<std::uint8_t>(name.size()));
            out.write(name.data(), static_cast<std::streamsize>(name.size()));
        };
        out.write("PIRT", 4);
        put(static_cast<std::uint16_t>(shapes.size()));
        for (const auto& [shapeName, morphNames] : shapes) {
            putName(shapeName);
            put(static_cast<std::uint16_t>(morphNames.size()));
            for (const auto& morphName : morphNames) {
                putName(morphName);
                put(1.0f);
                put(std::uint16_t(0));
            }
        }
        put(std::uint16_t(0));
    }
}

TEST(Osd_RoundTrip) {
    std::map<std::string, SparseDiff> data;
    data["BaseShapeSkinny"][0] = Vector3(1.0f, 2.0f, 3.0f);
    data["BaseShapeSkinny"][65535] = Vector3(-0.5f, 0.0f, 0.25f);
    data["BaseShapeEmpty"];
    const auto file = Temp("ubeconv_test.osd");
    WriteOsd(file, data);
    const auto back = ReadOsd(file);
    CHECK(back.size() == 2);
    CHECK(back.at("BaseShapeSkinny").size() == 2);
    CHECK_NEAR(back.at("BaseShapeSkinny").at(65535).z, 0.25f, 1e-6f);
    CHECK(back.at("BaseShapeEmpty").empty());
}

TEST(Osd_RejectsDuplicateEntriesIndicesAndEmptyNames) {
    const auto duplicateEntryFile = Temp("ubeconv_bad_osd_duplicate_entry.osd");
    const auto duplicateIndexFile = Temp("ubeconv_bad_osd_duplicate_index.osd");
    const auto emptyNameFile = Temp("ubeconv_bad_osd_empty_name.osd");

    WriteRawOsd(duplicateEntryFile, {
        {"BaseShapeBreasts", {{0, Vector3(1, 0, 0)}}},
        {"BaseShapeBreasts", {}},
    });
    WriteRawOsd(duplicateIndexFile, {
        {"BaseShapeBreasts", {{0, Vector3(1, 0, 0)}, {0, Vector3(0, 1, 0)}}},
    });
    WriteRawOsd(emptyNameFile, {{"", {}}});

    for (const auto& file : {duplicateEntryFile, duplicateIndexFile, emptyNameFile}) {
        bool threw = false;
        try {
            (void)ReadOsd(file);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
        std::filesystem::remove(file);
    }
}

TEST(Osd_RejectsNonFiniteDeltasAndWriterPreservesDestination) {
    const auto nanFile = Temp("ubeconv_bad_osd_nan.osd");
    const auto writeFile = Temp("ubeconv_write_osd_infinite.osd");
    WriteRawOsd(nanFile, {
        {"BaseShapeBreasts", {{0, Vector3(std::numeric_limits<float>::quiet_NaN(), 0, 0)}}},
    });

    bool readThrew = false;
    try {
        (void)ReadOsd(nanFile);
    } catch (const std::runtime_error&) {
        readThrew = true;
    }
    CHECK(readThrew);

    std::filesystem::remove(writeFile);
    std::map<std::string, SparseDiff> invalid{
        {"BaseShapeBreasts", {{0, Vector3(0, std::numeric_limits<float>::infinity(), 0)}}},
    };
    bool writeThrew = false;
    try {
        WriteOsd(writeFile, invalid);
    } catch (const std::runtime_error&) {
        writeThrew = true;
    }
    CHECK(writeThrew);
    CHECK(!std::filesystem::exists(writeFile));
    std::filesystem::remove(nanFile);
}

TEST(Osd_RejectsWrongMagic) {
    const auto file = Temp("ubeconv_bad.osd");
    std::ofstream(file, std::ios::binary) << "NOPE";
    bool threw = false;
    try { ReadOsd(file); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
}

TEST(Osp_ParsesSetsShapesSlidersData) {
    const auto file = Temp("ubeconv_test.osp");
    std::ofstream(file) << R"(<?xml version="1.0" encoding="UTF-8"?>
<SliderSetInfo version="1">
    <SliderSet name="UBE SE 2.0 Release Body">
        <DataFolder>UBE SE 2.0 Release Body</DataFolder>
        <SourceFile>UBE SE 2.0 Release Body.nif</SourceFile>
        <OutputPath>Meshes\!UBE\Body</OutputPath>
        <OutputFile GenWeights="true">femalebody_tangent</OutputFile>
        <Shape target="BaseShape" DataFolder="UBE SE 2.0 Release Body">BaseShape</Shape>
        <Slider name="NeckSize__HEAD&gt;" invert="false" small="100" big="0">
            <Data name="BaseShapeNeckSize__HEAD&gt;" target="BaseShape" local="true">UBE SE 2.0 Release Body.osd\BaseShapeNeckSize__HEAD&gt;</Data>
        </Slider>
        <Slider name="UvSlider" uv="true" small="100" big="0"/>
    </SliderSet>
    <SliderSet name="Male">
        <DataFolder>X</DataFolder>
        <SourceFile>X.nif</SourceFile>
        <Shape target="BaseShape">BaseShape</Shape>
    </SliderSet>
</SliderSetInfo>)";
    const auto sets = ReadOsp(file);
    CHECK(sets.size() == 2);
    const auto& s = sets[0];
    CHECK(s.name == "UBE SE 2.0 Release Body");
    CHECK(s.outputPath == "Meshes\\!UBE\\Body");
    CHECK(s.outputFile == "femalebody_tangent");
    CHECK(s.shapes.size() == 1 && s.shapes[0].dataFolder == "UBE SE 2.0 Release Body");
    CHECK(s.sliders.size() == 2);
    CHECK(!s.sliders[0].uv && s.sliders[1].uv);
    CHECK(s.sliders[0].name == "NeckSize__HEAD>");
    CHECK_NEAR(s.sliders[0].smallValue, 100.0f, 1e-6f);
    const auto& d = s.sliders[0].data.at(0);
    CHECK(d.local && d.target == "BaseShape");
    CHECK(d.osdFile == "UBE SE 2.0 Release Body.osd");
    CHECK(d.entry == "BaseShapeNeckSize__HEAD>");
    CHECK(sets[1].shapes[0].dataFolder.empty());
}

TEST(Tri_RoundTripWithinQuantisation) {
    std::vector<TriShape> shapes(1);
    shapes[0].name = "Cuirass";
    shapes[0].morphs.push_back({"Breasts", {}});
    shapes[0].morphs[0].diff[3] = Vector3(0.5f, -1.0f, 0.0f);
    shapes[0].morphs[0].diff[7] = Vector3(0.0f, 0.0f, 2.0f);
    const auto file = Temp("ubeconv_test.tri");
    WriteTri(file, shapes);
    const auto back = ReadTri(file);
    CHECK(back.size() == 1 && back[0].name == "Cuirass");
    CHECK(back[0].morphs.size() == 1 && back[0].morphs[0].name == "Breasts");
    const float step = 2.0f / 32767.0f;  // largest component / int16 range
    CHECK_NEAR(back[0].morphs[0].diff.at(3).y, -1.0f, step);
    CHECK_NEAR(back[0].morphs[0].diff.at(7).z, 2.0f, step);
    // Header "PIRT", trailing uint16 0 (UV morph count) as BodySlide writes it.
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    const auto size = static_cast<std::size_t>(in.tellg());
    in.seekg(static_cast<std::streamoff>(size - 2));
    std::uint16_t tail = 1;
    in.read(reinterpret_cast<char*>(&tail), 2);
    CHECK(tail == 0);
}

TEST(Tri_RoundTripsUvMorphSections) {
    const std::vector<TriShape> shapes{
        {"Softbody",
         {MakeMorph("Breasts", {{0, Vector3(1, 0, 0)}})},
         {MakeMorph("UVShift", {{1, Vector3(0.25f, -0.5f, 0)}})}},
        {"body_VaginaOut", {},
         {MakeMorph("UVOnly", {{0, Vector3(-0.125f, 0.25f, 0)}})}},
    };
    const auto file = Temp("ubeconv_test_uv_morphs.tri");
    WriteTri(file, shapes);
    const auto back = ReadTri(file);
    CHECK(back.size() == 2);
    CHECK(back[0].morphs.size() == 1);
    CHECK(back[0].uvMorphs.size() == 1);
    CHECK(back[0].uvMorphs[0].name == "UVShift");
    constexpr float uvQuantizationTolerance = 0.5f / 32767.0f;
    CHECK_NEAR(back[0].uvMorphs[0].diff.at(1).x, 0.25f, uvQuantizationTolerance);
    CHECK_NEAR(back[0].uvMorphs[0].diff.at(1).y, -0.5f, uvQuantizationTolerance);
    CHECK(back[0].uvMorphs[0].diff.at(1).z == 0.0f);
    CHECK(back[1].morphs.empty());
    CHECK(back[1].uvMorphs.size() == 1);
    CHECK_NEAR(back[1].uvMorphs[0].diff.at(0).x, -0.125f, uvQuantizationTolerance);
    std::filesystem::remove(file);
}

TEST(Tri_RejectsMalformedUvMorphSections) {
    const auto zeroMultiplierFile = Temp("ubeconv_bad_tri_uv_zero_multiplier.tri");
    const auto duplicateIndexFile = Temp("ubeconv_bad_tri_uv_duplicate_index.tri");
    const auto truncatedFile = Temp("ubeconv_bad_tri_uv_truncated.tri");
    WriteRawTriWithUv(zeroMultiplierFile, 0.0f, {0});
    WriteRawTriWithUv(duplicateIndexFile, 1.0f, {0, 0});
    WriteRawTriWithUv(truncatedFile, 1.0f, {0});
    std::filesystem::resize_file(truncatedFile, std::filesystem::file_size(truncatedFile) - 1);

    for (const auto& file : {zeroMultiplierFile, duplicateIndexFile, truncatedFile}) {
        bool threw = false;
        try {
            (void)ReadTri(file);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
        std::filesystem::remove(file);
    }
}

TEST(Tri_RejectsInvalidMorphMultipliers) {
    const auto zeroFile = Temp("ubeconv_bad_tri_zero_multiplier.tri");
    const auto negativeFile = Temp("ubeconv_bad_tri_negative_multiplier.tri");
    const auto nanFile = Temp("ubeconv_bad_tri_nan_multiplier.tri");
    WriteRawTri(zeroFile, 0.0f, {0});
    WriteRawTri(negativeFile, -1.0f, {0});
    WriteRawTri(nanFile, std::numeric_limits<float>::quiet_NaN(), {0});

    for (const auto& file : {zeroFile, negativeFile, nanFile}) {
        bool threw = false;
        try {
            (void)ReadTri(file);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
        std::filesystem::remove(file);
    }
}

TEST(Tri_RejectsNonFiniteDecodedDeltasAndDuplicateVertexIndices) {
    const auto overflowFile = Temp("ubeconv_bad_tri_overflow_delta.tri");
    const auto duplicateFile = Temp("ubeconv_bad_tri_duplicate_index.tri");
    WriteRawTri(overflowFile, std::numeric_limits<float>::max(), {0});
    WriteRawTri(duplicateFile, 1.0f, {0, 0});

    bool overflowThrew = false;
    try {
        (void)ReadTri(overflowFile);
    } catch (const std::runtime_error&) {
        overflowThrew = true;
    }
    CHECK(overflowThrew);

    bool duplicateThrew = false;
    try {
        (void)ReadTri(duplicateFile);
    } catch (const std::runtime_error&) {
        duplicateThrew = true;
    }
    CHECK(duplicateThrew);
    std::filesystem::remove(overflowFile);
    std::filesystem::remove(duplicateFile);
}

TEST(Tri_RejectsDuplicateAndEmptyShapeOrMorphNames) {
    const auto duplicateShapeFile = Temp("ubeconv_bad_tri_duplicate_shape.tri");
    const auto duplicateMorphFile = Temp("ubeconv_bad_tri_duplicate_morph.tri");
    const auto emptyShapeFile = Temp("ubeconv_bad_tri_empty_shape.tri");
    const auto emptyMorphFile = Temp("ubeconv_bad_tri_empty_morph.tri");

    WriteRawTriWithNames(duplicateShapeFile, {{"Softbody", {}}, {"Softbody", {}}});
    WriteRawTriWithNames(duplicateMorphFile, {{"Softbody", {"Breasts", "Breasts"}}});
    WriteRawTriWithNames(emptyShapeFile, {{"", {}}});
    WriteRawTriWithNames(emptyMorphFile, {{"Softbody", {""}}});

    for (const auto& file : {duplicateShapeFile, duplicateMorphFile, emptyShapeFile, emptyMorphFile}) {
        bool threw = false;
        try {
            (void)ReadTri(file);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
        std::filesystem::remove(file);
    }
}

TEST(Tri_WriteRejectsNonFiniteMorphDeltasWithoutCreatingOutput) {
    const auto nanFile = Temp("ubeconv_write_tri_nan_delta.tri");
    const auto infiniteFile = Temp("ubeconv_write_tri_infinite_delta.tri");
    const std::vector<TriShape> nanShapes{
        {"Armor", {{"Breasts", {{0, Vector3(std::numeric_limits<float>::quiet_NaN(), 0, 0)}}}}},
    };
    const std::vector<TriShape> infiniteShapes{
        {"Armor", {{"Breasts", {{0, Vector3(0, std::numeric_limits<float>::infinity(), 0)}}}}},
    };

    for (const auto& [file, shapes] : {
             std::pair{nanFile, nanShapes}, std::pair{infiniteFile, infiniteShapes}}) {
        std::filesystem::remove(file);
        bool threw = false;
        try {
            WriteTri(file, shapes);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
        CHECK(!std::filesystem::exists(file));
    }
}

TEST(Tri_RoundTripsSubnormalMorphDeltas) {
    const auto file = Temp("ubeconv_test_tri_subnormal.tri");
    const float smallest = std::numeric_limits<float>::denorm_min();
    CHECK(smallest > 0.0f);

    const std::vector<TriShape> shapes{
        {"Armor", {{"Tiny", {{0, Vector3(smallest, -smallest, smallest)}}}}},
    };
    WriteTri(file, shapes);
    const auto back = ReadTri(file);
    CHECK(back.size() == 1);
    CHECK(back[0].morphs[0].diff.at(0).x == smallest);
    CHECK(back[0].morphs[0].diff.at(0).y == -smallest);
    CHECK(back[0].morphs[0].diff.at(0).z == smallest);
    std::filesystem::remove(file);
}

TEST(Tri_WriteRejectsDuplicateAndEmptyNames) {
    const auto file = Temp("ubeconv_write_tri_invalid_names.tri");
    const std::vector<std::vector<TriShape>> invalid{
        {{"", {}}},
        {{"Armor", {}}, {"Armor", {}}},
        {{"Armor", {{ "", {} }}}},
        {{"Armor", {{"Breasts", {}}, {"Breasts", {}}}}},
    };
    for (const auto& shapes : invalid) {
        std::filesystem::remove(file);
        bool threw = false;
        try {
            WriteTri(file, shapes);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
        CHECK(!std::filesystem::exists(file));
    }
}

TEST(Tri_RejectsUnsupportedUvMorphRecordsAndMalformedTrailer) {
    const auto uvMorphFile = Temp("ubeconv_bad_tri_uv_morphs.tri");
    const auto truncatedTrailerFile = Temp("ubeconv_bad_tri_truncated_trailer.tri");
    const auto extraTrailingFile = Temp("ubeconv_bad_tri_extra_trailing.tri");

    WriteRawTri(uvMorphFile, 1.0f, {0}, 1);
    WriteRawTri(truncatedTrailerFile, 1.0f, {0});
    WriteRawTri(extraTrailingFile, 1.0f, {0}, 0, true);
    std::filesystem::resize_file(truncatedTrailerFile,
                                 std::filesystem::file_size(truncatedTrailerFile) - 1);

    for (const auto& file : {uvMorphFile, truncatedTrailerFile, extraTrailingFile}) {
        bool threw = false;
        try {
            (void)ReadTri(file);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
        std::filesystem::remove(file);
    }
}

TEST(MergeTriShapes_ReplacesOverlappingMorphsAndPreservesOthers) {
    const std::vector<TriShape> base{
        MakeShape("Armor", {
            MakeMorph("Breasts", {{0, Vector3(1, 0, 0)}}),
            MakeMorph("OldOnly", {{1, Vector3(0, 1, 0)}}),
        }),
        MakeShape("BaseShape", {MakeMorph("Breasts", {{0, Vector3(9, 0, 0)}})}),
    };
    std::vector<TriShape> overlay{
        MakeShape("Armor", {
            MakeMorph("Breasts", {{0, Vector3(0, 2, 0)}}),
            MakeMorph("Boobs Squeeze", {{2, Vector3(0, 0, 3)}}),
        }),
        MakeShape("BaseShape", {MakeMorph("Breasts", {{0, Vector3(0, 0, 4)}})}),
    };
    auto mutableBase = base;
    mutableBase[0].uvMorphs.push_back(MakeMorph("UVBase", {{0, Vector3(0.1f, 0, 0)}}));
    mutableBase[1].uvMorphs.push_back(MakeMorph("OldUV", {{0, Vector3(0.2f, 0, 0)}}));
    overlay[0].uvMorphs.push_back(MakeMorph("UVOverlay", {{1, Vector3(0, 0.3f, 0)}}));
    overlay[1].uvMorphs.push_back(MakeMorph("NewUV", {{1, Vector3(0, 0.4f, 0)}}));
    const auto merged = MergeTriShapes(mutableBase, overlay, {"BaseShape"});
    CHECK(merged.size() == 2);
    CHECK(merged[0].morphs.size() == 3);
    CHECK_NEAR(merged[0].morphs[0].diff.at(0).y, 2.0f, 1e-6f);
    CHECK_NEAR(merged[0].morphs[1].diff.at(1).y, 1.0f, 1e-6f);
    CHECK_NEAR(merged[0].morphs[2].diff.at(2).z, 3.0f, 1e-6f);
    CHECK(merged[1].morphs.size() == 1);
    CHECK_NEAR(merged[1].morphs[0].diff.at(0).z, 4.0f, 1e-6f);
    CHECK(merged[0].uvMorphs.size() == 2);
    CHECK(merged[0].uvMorphs[0].name == "UVBase");
    CHECK(merged[0].uvMorphs[1].name == "UVOverlay");
    CHECK(merged[1].uvMorphs.size() == 1);
    CHECK(merged[1].uvMorphs[0].name == "NewUV");
}

TEST(MergeTriShapes_AppendsNewShapesAndRejectsDuplicateBaseShapes) {
    const std::vector<TriShape> base{MakeShape("Armor", {MakeMorph("A", {{0, Vector3(1, 0, 0)}})})};
    const std::vector<TriShape> overlay{MakeShape("Hands", {MakeMorph("B", {{0, Vector3(0, 1, 0)}})})};
    const auto merged = MergeTriShapes(base, overlay);
    CHECK(merged.size() == 2);
    CHECK(merged[1].name == "Hands");
    CHECK(merged[1].morphs.front().name == "B");

    bool threw = false;
    try {
        (void)MergeTriShapes({{"Armor", {}}, {"Armor", {}}}, {});
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(RemapTriShapeVertices_FiltersAndCompactsBodyMorphIndices) {
    const std::vector<TriShape> shapes{
        MakeShape("BaseShape", {
            MakeMorph("Breasts", {
                {0, Vector3(1, 0, 0)}, {2, Vector3(0, 1, 0)}, {3, Vector3(0, 0, 1)},
            }),
            MakeMorph("Belly", {{1, Vector3(0, 2, 0)}, {3, Vector3(0, 0, 2)}}),
        }),
        MakeShape("Armor", {MakeMorph("Breasts", {{0, Vector3(9, 0, 0)}})}),
    };
    auto shapesWithUv = shapes;
    shapesWithUv[0].uvMorphs.push_back(MakeMorph("UVMap", {
        {0, Vector3(0.1f, 0, 0)}, {2, Vector3(0, 0.2f, 0)}, {4, Vector3(0.3f, 0, 0)},
    }));
    const std::vector<std::int32_t> keep{0, -1, 1, 2, -1};
    const auto remapped = RemapTriShapeVertices(shapesWithUv, "BaseShape", keep);
    CHECK(remapped.size() == 2);
    CHECK(remapped[0].morphs[0].diff.size() == 3);
    CHECK_NEAR(remapped[0].morphs[0].diff.at(0).x, 1.0f, 1e-6f);
    CHECK_NEAR(remapped[0].morphs[0].diff.at(1).y, 1.0f, 1e-6f);
    CHECK_NEAR(remapped[0].morphs[0].diff.at(2).z, 1.0f, 1e-6f);
    CHECK(remapped[0].morphs[1].diff.size() == 1);
    CHECK_NEAR(remapped[0].morphs[1].diff.at(2).z, 2.0f, 1e-6f);
    CHECK(remapped[0].uvMorphs.size() == 1);
    CHECK(remapped[0].uvMorphs[0].diff.size() == 2);
    CHECK_NEAR(remapped[0].uvMorphs[0].diff.at(1).y, 0.2f, 1e-6f);
    CHECK_NEAR(remapped[1].morphs[0].diff.at(0).x, 9.0f, 1e-6f);
}

TEST(RemapTriShapeVertices_RejectsOutOfRangeAndMissingShapes) {
    const std::vector<TriShape> shapes{{"BaseShape", {{"Breasts", {{{3, Vector3(1, 0, 0)}}}}}}};
    bool outOfRange = false;
    try {
        (void)RemapTriShapeVertices(shapes, "BaseShape", {0, 1});
    } catch (const std::runtime_error&) {
        outOfRange = true;
    }
    CHECK(outOfRange);

    bool missing = false;
    try {
        (void)RemapTriShapeVertices(shapes, "Armor", {0, 1, 2, 3});
    } catch (const std::runtime_error&) {
        missing = true;
    }
    CHECK(missing);
}
