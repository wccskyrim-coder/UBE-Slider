#pragma once
// The per-armor conversion shared by the plugin (AutoConvert), the CLI dry run and the CLI prebuild. No game code:
// file lookups go through Env, so the plugin sees Data and the CLI sees the MO2 roots.

#include "Logic.h"
#include "ubeconv.h"

#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace UBEComp::Pipeline {

    struct Project {
        std::filesystem::path source;  // ShapeData nif, empty if no root has it
        std::filesystem::path rel;     // the same relative to Data (ManifestEntry::source)
        std::string mod, set;          // for reports: the mod folder holding the slider set, the set's name
        bool evidence = false;         // Logic::Has3BAEvidence
        std::vector<std::string> shapes;
    };
    using ProjectIndex = std::unordered_map<std::string, std::vector<Project>>;  // Logic::ProjectKey -> slider sets

    // Slider sets of all roots (each ...\CalienteTools\BodySlide, highest priority first); a set file in an earlier root
    // hides same-named ones below (VFS). ShapeData resolves over all roots, first hit wins.
    ProjectIndex IndexProjects(const std::vector<std::filesystem::path>& bodySlideRoots, std::size_t& sets, std::size_t& bad);

    struct Env {
        // A file relative to Data as the game sees it: full path, or empty if no root has it.
        std::function<std::filesystem::path(const std::filesystem::path& rel)> resolve;
        // File names in a folder relative to Data, all roots merged.
        std::function<std::vector<std::string>(const std::filesystem::path& relDir)> list;
        std::filesystem::path writeMeshes;  // outputs go below (...\meshes)
        const ubeconv::Assets* assets = nullptr;
        const ubeconv::SoftbodyAssets* softbodyAssets = nullptr;  // optional GT Softbody stage after the UBE stage
        const ProjectIndex* projects = nullptr;
        bool convertUnknown = false;
    };

    enum class Outcome { UpToDate, Converted, Failed, NotLoose, Unsupported, AlreadyUbe, Unknown3BA, PublishFailed };
    // Converted, Failed and AlreadyUbe go into the manifest; the others are retried next time.
    bool Recorded(Outcome o);
    const char* OutcomeText(Outcome o);

    struct Result {
        Outcome outcome = Outcome::Failed;
        Logic::ManifestEntry entry;
        std::vector<std::string> files;  // published meshes relative to meshes, order of GeneratedOutputs::meshes
        std::string tri;                 // published tri relative to meshes
        ubeconv::ConvertReport report;
        std::string detail;              // log/CSV text
    };

    // Converts the armor the game requests as `normalizedMesh` (both weight variants, the user's built torso, the
    // armor shapes and material of the game mesh), publishes the stamped files below env.writeMeshes and returns the
    // manifest entry. `known`: manifest entries for its output (null = none); up to date when one matches and the
    // outputs are there, unless `force`. Crashes in nifly are caught (UBEComp::Guarded).
    Result ConvertMesh(const Env& env, const std::string& normalizedMesh, std::span<const Logic::ManifestEntry* const> known,
                       bool force);
}
