#include "ubeconv.h"

#include <tinyxml2.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>

namespace ubeconv {

namespace {
    constexpr std::uint32_t kOsdMagic = 0x4F534400;
    constexpr std::uint32_t kOsdVersion = 1;

    template <class T>
    T Read(std::istream& in) {
        T v{};
        in.read(reinterpret_cast<char*>(&v), sizeof(T));
        if (!in) throw std::runtime_error("unexpected end of file");
        return v;
    }
    template <class T>
    void Write(std::ostream& out, T v) { out.write(reinterpret_cast<const char*>(&v), sizeof(T)); }

    std::string ReadName8(std::istream& in) {
        const auto len = Read<std::uint8_t>(in);
        std::string s(len, '\0');
        in.read(s.data(), len);
        if (!in) throw std::runtime_error("unexpected end of file");
        return s;
    }
    void WriteName8(std::ostream& out, const std::string& s) {
        if (s.size() > 255) throw std::runtime_error("name longer than 255 bytes: " + s);
        Write<std::uint8_t>(out, static_cast<std::uint8_t>(s.size()));
        out.write(s.data(), static_cast<std::streamsize>(s.size()));
    }
    std::uint16_t Checked16(std::size_t v, const char* what) {
        if (v > 0xFFFF) throw std::runtime_error(std::string(what) + " exceeds 65535");
        return static_cast<std::uint16_t>(v);
    }
    std::vector<std::pair<std::uint32_t, Vector3>> Sorted(const SparseDiff& d) {
        std::vector<std::pair<std::uint32_t, Vector3>> v(d.begin(), d.end());
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        return v;
    }

    std::string Text(const tinyxml2::XMLElement* parent, const char* child) {
        const auto* e = parent->FirstChildElement(child);
        const char* t = e ? e->GetText() : nullptr;
        return t ? t : "";
    }
    std::string Attr(const tinyxml2::XMLElement* e, const char* name) {
        const char* a = e->Attribute(name);
        return a ? a : "";
    }
}  // namespace

std::map<std::string, SparseDiff> ReadOsd(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + PathText(file));
    if (Read<std::uint32_t>(in) != kOsdMagic) throw std::runtime_error("not an OSD file: " + PathText(file));
    if (Read<std::uint32_t>(in) != kOsdVersion) throw std::runtime_error("unsupported OSD version: " + PathText(file));
    const auto count = Read<std::uint32_t>(in);
    std::map<std::string, SparseDiff> result;
    for (std::uint32_t i = 0; i < count; ++i) {
        auto name = ReadName8(in);
        if (name.empty()) throw std::runtime_error("OSD contains an empty entry name: " + PathText(file));
        auto [entry, inserted] = result.emplace(std::move(name), SparseDiff{});
        if (!inserted) throw std::runtime_error("duplicate OSD entry name: " + entry->first);
        const auto n = Read<std::uint16_t>(in);
        for (std::uint16_t j = 0; j < n; ++j) {
            const auto index = Read<std::uint16_t>(in);
            const auto x = Read<float>(in), y = Read<float>(in), z = Read<float>(in);
            const Vector3 delta(x, y, z);
            if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z))
                throw std::runtime_error("OSD contains a non-finite delta: " + entry->first);
            if (!entry->second.emplace(index, delta).second)
                throw std::runtime_error("duplicate OSD vertex index in entry: " + entry->first);
        }
    }
    return result;
}

void WriteOsd(const std::filesystem::path& file, const std::map<std::string, SparseDiff>& data) {
    if (data.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::runtime_error("OSD entry count exceeds 4294967295");

    // Validate all records before opening the destination, preserving any existing file on bad input.
    for (const auto& [name, diff] : data) {
        if (name.empty()) throw std::runtime_error("cannot write OSD with an empty entry name");
        if (name.size() > 255) throw std::runtime_error("OSD entry name longer than 255 bytes: " + name);
        Checked16(diff.size(), "OSD diff count");
        for (const auto& [index, delta] : diff) {
            Checked16(index, "OSD vertex index");
            if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z))
                throw std::runtime_error("cannot write non-finite OSD delta: " + name);
        }
    }

    std::ofstream out(file, std::ios::binary);
    if (!out) throw std::runtime_error("cannot write " + PathText(file));
    Write(out, kOsdMagic);
    Write(out, kOsdVersion);
    Write(out, static_cast<std::uint32_t>(data.size()));
    for (const auto& [name, diff] : data) {
        WriteName8(out, name);
        Write(out, Checked16(diff.size(), "OSD diff count"));
        for (const auto& [index, v] : Sorted(diff)) {
            Write(out, Checked16(index, "OSD vertex index"));
            Write(out, v.x);
            Write(out, v.y);
            Write(out, v.z);
        }
    }
    out.close();
    if (!out) throw std::runtime_error("write failed: " + PathText(file));
}

std::vector<OspSet> ReadOsp(const std::filesystem::path& file) {
    // _wfopen so non-ASCII project paths load; tinyxml2 strips the UTF-8 BOM itself.
    FILE* fp = _wfopen(file.c_str(), L"rb");
    if (!fp) throw std::runtime_error("cannot open " + PathText(file));
    tinyxml2::XMLDocument doc;
    const auto err = doc.LoadFile(fp);
    std::fclose(fp);
    if (err != tinyxml2::XML_SUCCESS) throw std::runtime_error("invalid XML: " + PathText(file));
    const auto* root = doc.FirstChildElement("SliderSetInfo");
    if (!root) throw std::runtime_error("no SliderSetInfo: " + PathText(file));

    std::vector<OspSet> sets;
    for (auto* e = root->FirstChildElement("SliderSet"); e; e = e->NextSiblingElement("SliderSet")) {
        OspSet set;
        set.name = Attr(e, "name");
        set.dataFolder = Text(e, "DataFolder");
        set.sourceFile = Text(e, "SourceFile");
        set.outputPath = Text(e, "OutputPath");
        set.outputFile = Text(e, "OutputFile");
        for (auto* s = e->FirstChildElement("Shape"); s; s = s->NextSiblingElement("Shape")) {
            set.shapes.push_back({s->GetText() ? s->GetText() : "", Attr(s, "DataFolder")});
        }
        for (auto* sl = e->FirstChildElement("Slider"); sl; sl = sl->NextSiblingElement("Slider")) {
            OspSlider slider;
            slider.name = Attr(sl, "name");
            slider.smallValue = sl->FloatAttribute("small", 0.0f);
            slider.big = sl->FloatAttribute("big", 0.0f);
            slider.invert = Attr(sl, "invert") == "true";
            slider.uv = Attr(sl, "uv") == "true";
            for (auto* d = sl->FirstChildElement("Data"); d; d = d->NextSiblingElement("Data")) {
                OspData data;
                data.name = Attr(d, "name");
                data.target = Attr(d, "target");
                data.local = Attr(d, "local") == "true";
                const std::string ref = d->GetText() ? d->GetText() : "";
                const auto pos = ref.find(".osd\\");
                if (pos != std::string::npos) {
                    data.osdFile = ref.substr(0, pos + 4);
                    data.entry = ref.substr(pos + 5);
                }
                slider.data.push_back(std::move(data));
            }
            set.sliders.push_back(std::move(slider));
        }
        sets.push_back(std::move(set));
    }
    return sets;
}

std::vector<BodyPreset> ReadPresets(const std::filesystem::path& file) {
    FILE* fp = _wfopen(file.c_str(), L"rb");
    if (!fp) throw std::runtime_error("cannot open " + PathText(file));
    tinyxml2::XMLDocument doc;
    const auto err = doc.LoadFile(fp);
    std::fclose(fp);
    if (err != tinyxml2::XML_SUCCESS) throw std::runtime_error("invalid XML: " + PathText(file));
    const auto* root = doc.FirstChildElement("SliderPresets");
    if (!root) throw std::runtime_error("no SliderPresets: " + PathText(file));
    std::vector<BodyPreset> presets;
    for (auto* e = root->FirstChildElement("Preset"); e; e = e->NextSiblingElement("Preset")) {
        BodyPreset p;
        if (const char* a = e->Attribute("name")) p.name = a;
        if (const char* a = e->Attribute("set")) p.set = a;
        for (auto* s = e->FirstChildElement("SetSlider"); s; s = s->NextSiblingElement("SetSlider")) {
            const char* name = s->Attribute("name");
            const char* size = s->Attribute("size");
            if (!name || !size) continue;
            const float value = s->FloatAttribute("value") / 100.0f;
            (std::string_view(size) == "small" ? p.smallValues : p.bigValues)[name] = value;
        }
        presets.push_back(std::move(p));
    }
    return presets;
}

void WriteTri(const std::filesystem::path& file, const std::vector<TriShape>& shapes) {
    Checked16(shapes.size(), "TRI shape count");

    std::set<std::string> seenShapes;
    std::vector<std::vector<float>> positionMultipliers, uvMultipliers;
    positionMultipliers.reserve(shapes.size());
    uvMultipliers.reserve(shapes.size());

    // Validate every record and calculate scales before opening the destination file.
    for (const auto& shape : shapes) {
        if (shape.name.empty())
            throw std::runtime_error("cannot write TRI with an empty Shape name");
        if (!seenShapes.insert(shape.name).second)
            throw std::runtime_error("cannot write TRI with duplicate Shape name: " + shape.name);
        if (shape.name.size() > 255)
            throw std::runtime_error("TRI Shape name longer than 255 bytes: " + shape.name);
        Checked16(shape.morphs.size(), "TRI morph count");
        Checked16(shape.uvMorphs.size(), "TRI UV morph count");

        const auto validateMorphs = [&](const std::vector<TriMorph>& morphs, bool uv,
                                        std::vector<float>& scales) {
            std::set<std::string> seenMorphs;
            scales.reserve(morphs.size());
            for (const auto& morph : morphs) {
                if (morph.name.empty())
                    throw std::runtime_error("cannot write TRI with an empty morph name in Shape: " + shape.name);
                if (!seenMorphs.insert(morph.name).second)
                    throw std::runtime_error("cannot write TRI with duplicate morph in Shape '" +
                                             shape.name + "': " + morph.name);
                if (morph.name.size() > 255)
                    throw std::runtime_error("TRI morph name longer than 255 bytes: " + morph.name);
                Checked16(morph.diff.size(), uv ? "TRI UV vertex count" : "TRI vertex count");

                double maxAbs = 0.0;
                for (const auto& [index, delta] : morph.diff) {
                    Checked16(index, uv ? "TRI UV vertex index" : "TRI vertex index");
                    if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z))
                        throw std::runtime_error("cannot write non-finite TRI morph delta: " +
                                                 shape.name + " / " + morph.name);
                    if (uv && delta.z != 0.0f)
                        throw std::runtime_error("cannot write TRI UV morph with non-zero z delta: " +
                                                 shape.name + " / " + morph.name);
                    maxAbs = std::max({maxAbs, std::abs(static_cast<double>(delta.x)),
                                       std::abs(static_cast<double>(delta.y)),
                                       uv ? 0.0 : std::abs(static_cast<double>(delta.z))});
                }

                float mult = 1.0f;
                if (maxAbs > 0.0) {
                    mult = static_cast<float>(maxAbs / 32767.0);
                    if (mult == 0.0f) mult = std::numeric_limits<float>::denorm_min();
                    if (!std::isfinite(mult) || mult <= 0.0f)
                        throw std::runtime_error("cannot represent TRI morph multiplier: " +
                                                 shape.name + " / " + morph.name);
                }
                scales.push_back(mult);
            }
        };

        std::vector<float> positionScales, uvScales;
        validateMorphs(shape.morphs, false, positionScales);
        validateMorphs(shape.uvMorphs, true, uvScales);
        positionMultipliers.push_back(std::move(positionScales));
        uvMultipliers.push_back(std::move(uvScales));
    }

    const auto quantize = [](float value, float mult) {
        const double scaled = static_cast<double>(value) / static_cast<double>(mult);
        const double bounded = std::clamp(scaled, -32767.0, 32767.0);
        return static_cast<std::int16_t>(std::lround(bounded));
    };

    const auto positionShapeCount = static_cast<std::uint16_t>(
        std::ranges::count_if(shapes, [](const TriShape& shape) { return !shape.morphs.empty(); }));
    const auto uvShapeCount = static_cast<std::uint16_t>(
        std::ranges::count_if(shapes, [](const TriShape& shape) { return !shape.uvMorphs.empty(); }));

    std::ofstream out(file, std::ios::binary);
    if (!out) throw std::runtime_error("cannot write " + PathText(file));
    out.write("PIRT", 4);
    Write(out, positionShapeCount);
    for (std::size_t s = 0; s < shapes.size(); ++s) {
        const auto& shape = shapes[s];
        if (shape.morphs.empty()) continue;
        WriteName8(out, shape.name);
        Write(out, Checked16(shape.morphs.size(), "TRI morph count"));
        for (std::size_t m = 0; m < shape.morphs.size(); ++m) {
            const auto& morph = shape.morphs[m];
            const float mult = positionMultipliers[s][m];
            WriteName8(out, morph.name);
            Write(out, mult);
            Write(out, Checked16(morph.diff.size(), "TRI vertex count"));
            for (const auto& [index, delta] : Sorted(morph.diff)) {
                Write(out, Checked16(index, "TRI vertex index"));
                Write(out, quantize(delta.x, mult));
                Write(out, quantize(delta.y, mult));
                Write(out, quantize(delta.z, mult));
            }
        }
    }

    // BodySlide stores UV morphs in a separate section. Each entry has an index and two
    // signed components (x/y), unlike the three-component position section.
    Write(out, uvShapeCount);
    for (std::size_t s = 0; s < shapes.size(); ++s) {
        const auto& shape = shapes[s];
        if (shape.uvMorphs.empty()) continue;
        WriteName8(out, shape.name);
        Write(out, Checked16(shape.uvMorphs.size(), "TRI UV morph count"));
        for (std::size_t m = 0; m < shape.uvMorphs.size(); ++m) {
            const auto& morph = shape.uvMorphs[m];
            const float mult = uvMultipliers[s][m];
            WriteName8(out, morph.name);
            Write(out, mult);
            Write(out, Checked16(morph.diff.size(), "TRI UV vertex count"));
            for (const auto& [index, delta] : Sorted(morph.diff)) {
                Write(out, Checked16(index, "TRI UV vertex index"));
                Write(out, quantize(delta.x, mult));
                Write(out, quantize(delta.y, mult));
            }
        }
    }

    out.close();
    if (!out) throw std::runtime_error("write failed: " + PathText(file));
}

std::vector<TriShape> ReadTri(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + PathText(file));
    char magic[4]{};
    in.read(magic, 4);
    if (!in || std::string(magic, 4) != "PIRT") throw std::runtime_error("not a TRI file: " + PathText(file));

    std::vector<TriShape> shapes(Read<std::uint16_t>(in));
    std::set<std::string> seenPositionShapes;
    for (auto& shape : shapes) {
        shape.name = ReadName8(in);
        if (shape.name.empty())
            throw std::runtime_error("TRI contains an empty Shape name: " + PathText(file));
        if (!seenPositionShapes.insert(shape.name).second)
            throw std::runtime_error("duplicate Shape in TRI position section: " + shape.name);
        shape.morphs.resize(Read<std::uint16_t>(in));
        std::set<std::string> seenMorphs;
        for (auto& morph : shape.morphs) {
            morph.name = ReadName8(in);
            if (morph.name.empty())
                throw std::runtime_error("TRI contains an empty morph name in Shape: " + shape.name);
            if (!seenMorphs.insert(morph.name).second)
                throw std::runtime_error("duplicate morph in TRI Shape '" + shape.name + "': " + morph.name);
            const auto mult = Read<float>(in);
            if (!std::isfinite(mult) || mult <= 0.0f)
                throw std::runtime_error("invalid TRI morph multiplier: " + morph.name);
            const auto n = Read<std::uint16_t>(in);
            for (std::uint16_t j = 0; j < n; ++j) {
                const auto index = Read<std::uint16_t>(in);
                const auto x = Read<std::int16_t>(in), y = Read<std::int16_t>(in), z = Read<std::int16_t>(in);
                const Vector3 delta(x * mult, y * mult, z * mult);
                if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z))
                    throw std::runtime_error("non-finite TRI morph delta: " + morph.name);
                if (!morph.diff.emplace(index, delta).second)
                    throw std::runtime_error("duplicate TRI vertex index in morph: " + morph.name);
            }
        }
    }

    // This count is the number of Shapes in the UV section, not the number of UV Morph records.
    const auto uvShapeCount = Read<std::uint16_t>(in);
    std::set<std::string> seenUvShapes;
    for (std::uint16_t s = 0; s < uvShapeCount; ++s) {
        const auto shapeName = ReadName8(in);
        if (shapeName.empty())
            throw std::runtime_error("TRI UV section contains an empty Shape name: " + PathText(file));
        if (!seenUvShapes.insert(shapeName).second)
            throw std::runtime_error("duplicate Shape in TRI UV section: " + shapeName);

        auto found = std::ranges::find_if(shapes, [&](const TriShape& shape) { return shape.name == shapeName; });
        if (found == shapes.end()) {
            shapes.push_back(TriShape{});
            found = std::prev(shapes.end());
            found->name = shapeName;
        }

        found->uvMorphs.resize(Read<std::uint16_t>(in));
        std::set<std::string> seenUvMorphs;
        for (auto& morph : found->uvMorphs) {
            morph.name = ReadName8(in);
            if (morph.name.empty())
                throw std::runtime_error("TRI UV section contains an empty morph name in Shape: " + shapeName);
            if (!seenUvMorphs.insert(morph.name).second)
                throw std::runtime_error("duplicate UV morph in TRI Shape '" + shapeName + "': " + morph.name);
            const auto mult = Read<float>(in);
            if (!std::isfinite(mult) || mult <= 0.0f)
                throw std::runtime_error("invalid TRI UV morph multiplier: " + morph.name);
            const auto n = Read<std::uint16_t>(in);
            for (std::uint16_t j = 0; j < n; ++j) {
                const auto index = Read<std::uint16_t>(in);
                const auto x = Read<std::int16_t>(in), y = Read<std::int16_t>(in);
                const Vector3 delta(x * mult, y * mult, 0.0f);
                if (!std::isfinite(delta.x) || !std::isfinite(delta.y))
                    throw std::runtime_error("non-finite TRI UV morph delta: " + morph.name);
                if (!morph.diff.emplace(index, delta).second)
                    throw std::runtime_error("duplicate TRI UV vertex index in morph: " + morph.name);
            }
        }
    }

    if (in.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("unexpected trailing data in TRI file: " + PathText(file));
    return shapes;
}

std::vector<TriShape> RemapTriShapeVertices(const std::vector<TriShape>& shapes,
                                            const std::string& shapeName,
                                            const std::vector<std::int32_t>& oldToNew) {
    std::vector<TriShape> out = shapes;
    auto found = out.end();
    for (auto it = out.begin(); it != out.end(); ++it) {
        if (it->name != shapeName) continue;
        if (found != out.end())
            throw std::runtime_error("duplicate TRI shape while remapping vertices: " + shapeName);
        found = it;
    }
    if (found == out.end())
        throw std::runtime_error("TRI shape is missing while remapping vertices: " + shapeName);

    const auto remapMorphs = [&](std::vector<TriMorph>& morphs) {
        for (auto& morph : morphs) {
            SparseDiff remapped;
            for (const auto& [oldVertex, delta] : morph.diff) {
                if (oldVertex >= oldToNew.size())
                    throw std::runtime_error("TRI morph index exceeds old vertex count: " + shapeName + " / " + morph.name);
                const auto newVertex = oldToNew[oldVertex];
                if (newVertex < -1)
                    throw std::runtime_error("TRI remap contains an invalid negative vertex index");
                if (newVertex >= 0)
                    remapped[static_cast<std::uint32_t>(newVertex)] = delta;
            }
            morph.diff = std::move(remapped);
        }
    };
    remapMorphs(found->morphs);
    remapMorphs(found->uvMorphs);
    return out;
}

std::vector<TriShape> MergeTriShapes(const std::vector<TriShape>& base, const std::vector<TriShape>& overlay,
                                     const std::vector<std::string>& replaceShapes) {
    std::vector<TriShape> out = base;
    std::unordered_map<std::string, std::size_t> shapeIndex;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (!shapeIndex.emplace(out[i].name, i).second)
            throw std::runtime_error("duplicate shape in base TRI: " + out[i].name);
    }

    const auto replace = [&](const std::string& shape) {
        return std::ranges::find(replaceShapes, shape) != replaceShapes.end();
    };
    const auto mergeMorphs = [](std::vector<TriMorph>& target, const std::vector<TriMorph>& incoming,
                                const std::string& shapeName, const char* kind) {
        std::unordered_map<std::string, std::size_t> morphIndex;
        for (std::size_t m = 0; m < target.size(); ++m) {
            if (!morphIndex.emplace(target[m].name, m).second)
                throw std::runtime_error(std::string("duplicate ") + kind + " morph in base TRI shape '" +
                                         shapeName + "': " + target[m].name);
        }
        for (const auto& morph : incoming) {
            const auto [m, newMorph] = morphIndex.emplace(morph.name, target.size());
            if (newMorph) target.push_back(morph);
            else target[m->second] = morph;
        }
    };

    for (const auto& incoming : overlay) {
        const auto [it, inserted] = shapeIndex.emplace(incoming.name, out.size());
        if (inserted) {
            out.push_back(incoming);
            continue;
        }

        auto& target = out[it->second];
        if (replace(incoming.name)) {
            target.morphs = incoming.morphs;
            target.uvMorphs = incoming.uvMorphs;
            continue;
        }

        mergeMorphs(target.morphs, incoming.morphs, target.name, "position");
        mergeMorphs(target.uvMorphs, incoming.uvMorphs, target.name, "UV");
    }
    return out;
}


namespace {
    // FRTRI003 header after the magic: these int32 counts, then 16 reserved bytes.
    enum FaceHeader { kVerts, kTris, kQuads, kUnknown2, kUnknown3, kUVs, kFlags, kMorphs, kModifiers, kModVerts, kFaceHeaderInts };
    constexpr std::size_t kMorphCountAt = 8 + 4 * kMorphs;

    void Skip(std::istream& in, std::size_t bytes) {
        in.seekg(static_cast<std::streamoff>(bytes), std::ios::cur);
        if (!in) throw std::runtime_error("unexpected end of file");
    }
}  // namespace

FaceTri ReadFaceTri(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + PathText(file));
    char magic[8]{};
    in.read(magic, 8);
    if (!in || std::string(magic, 8) != "FRTRI003") throw std::runtime_error("not a FaceGen TRI file: " + PathText(file));
    std::array<std::int32_t, kFaceHeaderInts> h{};
    for (auto& v : h) v = Read<std::int32_t>(in);
    if (std::ranges::any_of(h, [](std::int32_t v) { return v < 0; })) throw std::runtime_error("bad TRI header: " + PathText(file));
    Skip(in, 16);
    FaceTri tri;
    tri.verts.resize(h[kVerts]);
    for (auto& v : tri.verts) {
        // Separate reads: the order arguments are evaluated in is unspecified.
        const auto x = Read<float>(in), y = Read<float>(in), z = Read<float>(in);
        v = Vector3(x, y, z);
    }
    Skip(in, std::size_t(h[kModVerts]) * 12);
    // nifly triangles hold 16-bit indices.
    const auto index = [&] {
        const auto i = Read<std::uint32_t>(in);
        if (i >= tri.verts.size() || i > 0xFFFF) throw std::runtime_error("TRI triangle out of range: " + PathText(file));
        return static_cast<std::uint16_t>(i);
    };
    for (std::int32_t i = 0; i < h[kTris]; ++i) {
        const auto a = index(), b = index(), c = index();
        tri.tris.emplace_back(a, b, c);
    }
    for (std::int32_t i = 0; i < h[kQuads]; ++i) {
        const auto a = index(), b = index(), c = index(), d = index();
        tri.tris.emplace_back(a, b, c);
        tri.tris.emplace_back(a, c, d);
    }
    if (h[kUVs] > 0) Skip(in, std::size_t(h[kUVs]) * 8 + std::size_t(h[kTris]) * 12 + std::size_t(h[kQuads]) * 16);
    const auto morphsAt = static_cast<std::size_t>(in.tellg());
    tri.morphs.resize(h[kMorphs]);
    for (auto& m : tri.morphs) {
        const auto len = Read<std::int32_t>(in);
        if (len <= 0 || len > 1024) throw std::runtime_error("bad TRI morph name: " + PathText(file));
        std::string name(static_cast<std::size_t>(len), '\0');
        in.read(name.data(), len);
        if (!in) throw std::runtime_error("unexpected end of file");
        m.name = name.c_str();
        const auto scale = Read<float>(in);
        m.deltas.resize(tri.verts.size());
        for (auto& d : m.deltas) {
            const auto x = Read<std::int16_t>(in), y = Read<std::int16_t>(in), z = Read<std::int16_t>(in);
            d = Vector3(x * scale, y * scale, z * scale);
        }
    }
    const auto tailAt = static_cast<std::size_t>(in.tellg());
    in.seekg(0, std::ios::end);
    const auto end = static_cast<std::size_t>(in.tellg());
    std::string all(end, '\0');
    in.seekg(0);
    in.read(all.data(), static_cast<std::streamsize>(end));
    if (!in) throw std::runtime_error("cannot read " + PathText(file));
    tri.head = all.substr(0, morphsAt);
    tri.tail = all.substr(tailAt);
    return tri;
}

void WriteFaceTri(const std::filesystem::path& file, const FaceTri& tri) {
    std::int32_t verts = 0, morphs = 0;
    if (tri.head.size() < kMorphCountAt + 4) throw std::runtime_error("TRI header missing");
    std::memcpy(&verts, tri.head.data() + 8 + 4 * kVerts, 4);
    std::memcpy(&morphs, tri.head.data() + kMorphCountAt, 4);
    if (std::size_t(verts) != tri.verts.size() || std::size_t(morphs) != tri.morphs.size())
        throw std::runtime_error("TRI vertex or morph count changed");
    std::ofstream out(file, std::ios::binary);
    if (!out) throw std::runtime_error("cannot write " + PathText(file));
    out.write(tri.head.data(), static_cast<std::streamsize>(tri.head.size()));
    for (const auto& m : tri.morphs) {
        if (m.deltas.size() != tri.verts.size()) throw std::runtime_error("TRI morph " + m.name + " has the wrong vertex count");
        Write(out, static_cast<std::int32_t>(m.name.size() + 1));
        out.write(m.name.c_str(), static_cast<std::streamsize>(m.name.size() + 1));
        float maxAbs = 0.0f;
        for (const auto& d : m.deltas) maxAbs = std::max({maxAbs, std::abs(d.x), std::abs(d.y), std::abs(d.z)});
        const float scale = maxAbs > 0.0f ? maxAbs / 32767.0f : 1.0f;
        Write(out, scale);
        for (const auto& d : m.deltas) {
            Write(out, static_cast<std::int16_t>(std::lround(d.x / scale)));
            Write(out, static_cast<std::int16_t>(std::lround(d.y / scale)));
            Write(out, static_cast<std::int16_t>(std::lround(d.z / scale)));
        }
    }
    out.write(tri.tail.data(), static_cast<std::streamsize>(tri.tail.size()));
    out.close();
    if (!out) throw std::runtime_error("write failed: " + PathText(file));
}

}  // namespace ubeconv
