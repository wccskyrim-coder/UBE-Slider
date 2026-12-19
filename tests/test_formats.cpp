#include "check.h"

#include "ubeconv.h"

#include <cstdio>
#include <fstream>
#include <limits>

using namespace ubeconv;

namespace {
    std::filesystem::path Temp(const char* name) { return std::filesystem::temp_directory_path() / name; }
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

TEST(Osd_RejectsWrongMagic) {
    const auto file = Temp("ubeconv_bad.osd");
    std::ofstream(file, std::ios::binary) << "NOPE";
    bool threw = false;
    try { ReadOsd(file); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
}

TEST(Osd_RejectsNonFiniteOffsets) {
    const auto file = Temp("ubeconv_nonfinite.osd");
    {
        std::ofstream out(file, std::ios::binary);
        const auto write = [&](const auto value) { out.write(reinterpret_cast<const char*>(&value), sizeof(value)); };
        write(std::uint32_t{0x4F534400});
        write(std::uint32_t{1});
        write(std::uint32_t{1});
        write(std::uint8_t{3});
        out.write("bad", 3);
        write(std::uint16_t{1});
        write(std::uint16_t{0});
        write(std::numeric_limits<float>::quiet_NaN());
        write(0.0f);
        write(0.0f);
    }
    bool threw = false;
    try { ReadOsd(file); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
}

TEST(Osd_RejectsDuplicateEntryNames) {
    const auto file = Temp("ubeconv_duplicate.osd");
    {
        std::ofstream out(file, std::ios::binary);
        const auto write = [&](const auto value) { out.write(reinterpret_cast<const char*>(&value), sizeof(value)); };
        write(std::uint32_t{0x4F534400});
        write(std::uint32_t{1});
        write(std::uint32_t{2});
        for (int i = 0; i < 2; ++i) {
            write(std::uint8_t{4});
            out.write("same", 4);
            write(std::uint16_t{0});
        }
    }
    bool threw = false;
    try { ReadOsd(file); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
}

TEST(Osd_RejectsTrailingBytes) {
    const auto file = Temp("ubeconv_trailing.osd");
    WriteOsd(file, {{"entry", {}}});
    {
        std::ofstream out(file, std::ios::binary | std::ios::app);
        out.put('x');
    }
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
