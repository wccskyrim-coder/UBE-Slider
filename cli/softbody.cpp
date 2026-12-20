// Discover installed GT Softbody BodySlide projects and inspect a reference NIF.
#include "ubeconv.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    namespace fs = std::filesystem;

    std::string Lower(std::string value) {
        std::ranges::transform(value, value.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return value;
    }

    bool MentionsSoftbody(const fs::path& file, const ubeconv::OspSet& set) {
        std::string text = Lower(ubeconv::PathText(file));
        text += " " + Lower(set.name);
        text += " " + Lower(set.outputPath);
        text += " " + Lower(set.outputFile);
        text += " " + Lower(set.sourceFile);
        for (const auto& shape : set.shapes) text += " " + Lower(shape.name);
        for (const auto& slider : set.sliders) text += " " + Lower(slider.name);
        return text.find("softbody") != std::string::npos ||
               text.find("soft body") != std::string::npos ||
               text.find("soft-body") != std::string::npos ||
               text.find("gtsoft") != std::string::npos;
    }

    std::vector<fs::path> OspFiles(const std::vector<fs::path>& roots) {
        std::set<fs::path> unique;
        for (const auto& root : roots) {
            std::vector<fs::path> dirs;
            std::error_code ec;
            if (fs::is_directory(root / "SliderSets", ec)) dirs.push_back(root / "SliderSets");
            if (fs::is_directory(root / "RefTemplates", ec)) dirs.push_back(root / "RefTemplates");
            if (dirs.empty() && fs::is_directory(root, ec)) dirs.push_back(root);

            for (const auto& dir : dirs) {
                fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
                for (; !ec && it != end; it.increment(ec)) {
                    if (!it->is_regular_file(ec) || ec) continue;
                    auto ext = Lower(it->path().extension().string());
                    if (ext == ".osp") unique.insert(it->path());
                }
            }
        }
        return {unique.begin(), unique.end()};
    }

    void PrintProject(const fs::path& file, const ubeconv::OspSet& set) {
        std::printf("\n[Softbody candidate]\n  OSP: %s\n  Set: %s\n",
                    ubeconv::PathText(file).c_str(), set.name.c_str());
        std::printf("  Output: %s%s%s\n", set.outputPath.c_str(),
                    set.outputPath.empty() || set.outputFile.empty() ? "" : "/",
                    set.outputFile.c_str());
        std::printf("  Source: %s\n  Shapes (%zu):", set.sourceFile.c_str(), set.shapes.size());
        for (const auto& shape : set.shapes) std::printf(" %s", shape.name.c_str());
        std::printf("\n  Sliders (%zu):", set.sliders.size());
        const std::size_t limit = std::min<std::size_t>(set.sliders.size(), 16);
        for (std::size_t i = 0; i < limit; ++i) std::printf(" %s", set.sliders[i].name.c_str());
        if (set.sliders.size() > limit) std::printf(" ...");
        std::printf("\n");
    }

    void InspectNif(const fs::path& file) {
        nifly::NifFile nif;
        if (nif.Load(file) != 0) throw std::runtime_error("cannot load NIF: " + ubeconv::PathText(file));
        std::printf("\n[Reference NIF]\n  File: %s\n", ubeconv::PathText(file).c_str());
        const auto shapes = nif.GetShapes();
        std::printf("  Shapes: %zu\n", shapes.size());
        for (const auto* shape : shapes) {
            if (!shape) continue;
            std::vector<std::string> bones;
            const bool skinned = nif.GetShapeBoneList(const_cast<nifly::NiShape*>(shape), bones) != 0;
            std::printf("  Shape '%s': %u vertices, %zu bones%s\n", shape->name.get().c_str(),
                        shape->GetNumVertices(), bones.size(), skinned ? "" : " (not skinned)");
            for (const auto& bone : bones) std::printf("    %s\n", bone.c_str());
        }
    }
}  // namespace

int SoftbodyProbe(int argc, char** argv) {
    std::vector<std::filesystem::path> roots;
    std::filesystem::path nifFile;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--root" && i + 1 < argc) {
            roots.emplace_back(argv[++i]);
        } else if (arg == "--nif" && i + 1 < argc) {
            nifFile = argv[++i];
        } else {
            throw std::invalid_argument("softbody-probe: unknown or incomplete option: " + arg);
        }
    }
    if (roots.empty() && nifFile.empty()) {
        std::fprintf(stderr,
                     "usage: ubeconv-cli softbody-probe --root <BodySlide dir> [--root ...] [--nif <reference body.nif>]\n");
        return 2;
    }

    std::size_t candidates = 0, unreadable = 0;
    if (!roots.empty()) {
        for (const auto& file : OspFiles(roots)) {
            try {
                for (const auto& set : ubeconv::ReadOsp(file)) {
                    if (!MentionsSoftbody(file, set)) continue;
                    PrintProject(file, set);
                    ++candidates;
                }
            } catch (const std::exception& e) {
                ++unreadable;
                std::fprintf(stderr, "  [unreadable OSP] %s: %s\n",
                             ubeconv::PathText(file).c_str(), e.what());
            }
        }
        std::printf("\n[Summary] %zu Softbody candidate sets, %zu unreadable OSP files\n", candidates, unreadable);
        if (candidates == 0) {
            std::printf("No matching OSP set was found. Check that the GT Softbody BodySlide references are installed "
                        "and pass the BodySlide directory containing SliderSets and RefTemplates.\n");
        }
    }
    if (!nifFile.empty()) InspectNif(nifFile);
    return candidates || !nifFile.empty() ? 0 : 1;
}
