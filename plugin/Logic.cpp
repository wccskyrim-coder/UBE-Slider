#include "Logic.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <format>
#include <sstream>

namespace UBEComp::Logic {

    namespace {
        constexpr std::array<std::string_view, 8> kSupported{"Breton", "DarkElf", "HighElf", "Imperial",
                                                              "Nord",   "Orc",     "Redguard", "WoodElf"};
        constexpr std::uint32_t kSlot32 = 1u << 2;
        constexpr std::uint32_t kSlot53 = 1u << 23;

        std::string Lower(std::string_view s) {
            std::string r(s);
            std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            std::replace(r.begin(), r.end(), '/', '\\');
            // "a\\b" names the same file as "a\b"; slider sets with a trailing '\' in OutputPath produce it.
            r.erase(std::unique(r.begin(), r.end(), [](char a, char b) { return a == '\\' && b == '\\'; }), r.end());
            return r;
        }
        std::string StripMeshes(std::string s) {
            if (s.starts_with("meshes\\")) s.erase(0, 7);
            return s;
        }
    }  // namespace

    std::optional<std::string> UbeRaceEditorId(std::string_view edid) {
        for (auto name : kSupported) {
            const std::string race = std::string(name) + "Race";
            if (edid == race || edid == race + "Vampire") return "00UBE_" + std::string(edid);
        }
        return std::nullopt;
    }

    std::vector<std::string> UbeRaceCandidates(std::string_view edid, std::string_view morphEdid, std::string_view ini,
                                               bool playerRace) {
        if (Lower(ini) == "none") return {};
        std::vector<std::string> out;
        if (!ini.empty()) out.emplace_back(ini);
        if (auto own = UbeRaceEditorId(edid)) {
            out.push_back(std::move(*own));
        } else if (auto base = playerRace ? UbeRaceEditorId(morphEdid) : std::nullopt) {
            if (Lower(edid).ends_with("vampire") && !base->ends_with("Vampire")) out.push_back(*base + "Vampire");
            out.push_back(std::move(*base));
        }
        return out;
    }

    bool IsSoftbodyExcludedRaceId(std::string_view editorId) {
        const auto id = Lower(editorId);
        return id.find("khajiit") != std::string::npos || id.find("argonian") != std::string::npos;
    }

    bool IsSoftbodyExcludedRaceChain(std::span<const std::string_view> ancestry) {
        return std::ranges::any_of(ancestry, IsSoftbodyExcludedRaceId);
    }

    std::string NormalizeMeshPath(std::string_view path) { return StripMeshes(Lower(path)); }

    std::string StripPgDups(std::string_view normalized) {
        constexpr std::string_view kDups = "_pgpatcher_dups\\";
        if (!normalized.starts_with(kDups)) return std::string(normalized);
        const auto rest = normalized.substr(kDups.size());
        const auto slash = rest.find('\\');
        if (slash == 0 || slash == std::string_view::npos ||
            rest.substr(0, slash).find_first_not_of("0123456789") != std::string_view::npos)
            return std::string(normalized);
        return std::string(rest.substr(slash + 1));
    }

    Redirect PickRedirect(std::string_view normalized, const std::function<bool(const std::string&)>& exists) {
        if (normalized.starts_with("!ube\\") || normalized.starts_with("!ubegen\\")) return Redirect::None;
        if (exists("!ube\\" + StripPgDups(normalized))) return Redirect::HandMade;
        if (exists("!ubegen\\" + std::string(normalized))) return Redirect::Generated;
        return Redirect::None;
    }

    std::uint32_t EffectiveSlots(std::uint32_t mask, bool slot53Rule) {
        return slot53Rule && (mask & kSlot32) ? (mask | kSlot53) : mask;
    }

    // One entry per line, tab separated: output, source, size, mtime, converterVersion, ok|failed, materialSize,
    // materialMtime. Converter 16 and older wrote the first six only.
    std::vector<ManifestEntry> ParseManifest(std::string_view text) {
        std::vector<ManifestEntry> out;
        std::istringstream in{std::string(text)};
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::vector<std::string> f;
            std::istringstream ls(line);
            std::string field;
            while (std::getline(ls, field, '\t')) f.push_back(field);
            const auto number = [](const std::string& n) { return !n.empty() && n.find_first_not_of("0123456789") == std::string::npos; };
            if ((f.size() != 6 && f.size() != 8) || !std::ranges::all_of(f.begin() + 2, f.begin() + 5, number) ||
                (f.size() == 8 && !std::ranges::all_of(f.begin() + 6, f.end(), number))) {
                continue;  // stoull would wrap "-5" instead of rejecting it
            }
            try {
                out.push_back({f[0], f[1], std::stoull(f[2]), std::stoull(f[3]), static_cast<std::uint32_t>(std::stoul(f[4])),
                               f[5] == "ok", f.size() == 8 ? std::stoull(f[6]) : 0, f.size() == 8 ? std::stoull(f[7]) : 0});
            } catch (const std::exception&) {
                // malformed line: ignored, the file is rewritten on the next conversion
            }
        }
        return out;
    }

    std::string FormatManifest(const std::vector<ManifestEntry>& entries) {
        std::ostringstream out;
        for (const auto& e : entries) {
            out << e.output << '\t' << e.source << '\t' << e.size << '\t' << e.mtime << '\t' << e.converterVersion << '\t'
                << (e.ok ? "ok" : "failed") << '\t' << e.materialSize << '\t' << e.materialMtime << '\n';
        }
        return out.str();
    }

    bool NeedsConversion(const ManifestEntry* e, const ManifestEntry& now) {
        if (!e) return true;
        // A failed entry is retried only on a change, so a broken source does not loop every session.
        return e->size != now.size || e->mtime != now.mtime || e->converterVersion != now.converterVersion ||
               e->materialSize != now.materialSize || e->materialMtime != now.materialMtime;
    }

    bool UpToDate(std::span<const ManifestEntry* const> known, const ManifestEntry& current) {
        return std::ranges::any_of(known, [&](const ManifestEntry* e) { return e && !NeedsConversion(e, current); });
    }

    std::vector<std::string> PrebuildTasks(const std::vector<ManifestEntry>& game, const std::vector<ManifestEntry>& own) {
        std::vector<std::string> tasks;
        for (const auto* list : {&game, &own})
            for (const auto& e : *list)
                if (auto mesh = RequestedMesh(e.output); mesh && std::ranges::find(tasks, *mesh) == tasks.end())
                    tasks.push_back(std::move(*mesh));
        return tasks;
    }

    std::optional<std::string> RequestedMesh(std::string_view output) {
        const std::string_view prefix = "!ubegen\\";
        if (output.size() <= prefix.size() + 4 || Lower(output.substr(0, prefix.size())) != prefix) return std::nullopt;
        const std::string rest(output.substr(prefix.size()));
        if (!Lower(rest).ends_with(".nif")) return std::nullopt;
        const auto low = Lower(rest);
        if (low.ends_with("_0.nif") || low.ends_with("_1.nif")) return ProjectKeyForMesh(rest) + "_1.nif";
        return rest;
    }

    std::string ProjectKey(std::string_view outputPath, std::string_view outputFile) {
        return StripMeshes(Lower(std::string(outputPath) + "\\" + std::string(outputFile)));
    }

    std::string ProjectKeyForMesh(std::string_view normalizedMesh) {
        std::string s(normalizedMesh);
        if (s.ends_with(".nif")) s.resize(s.size() - 4);
        if (s.ends_with("_0") || s.ends_with("_1")) s.resize(s.size() - 2);
        return s;
    }

    std::optional<GenOutputs> GeneratedOutputs(std::string_view mesh) {
        const std::string m(mesh);
        if (!m.ends_with(".nif") || m.starts_with("\\") || m.find(':') != std::string::npos ||
            m.find("..") != std::string::npos) {
            return std::nullopt;
        }
        const std::string prefix = "!UBEGen\\";
        const auto key = ProjectKeyForMesh(m);
        GenOutputs out;
        if (m.ends_with("_0.nif") || m.ends_with("_1.nif")) {
            out.meshes = {prefix + key + "_0.nif", prefix + key + "_1.nif"};
        } else {
            out.meshes = {prefix + m};
        }
        out.tri = prefix + key + ".tri";
        return out;
    }

    namespace {
        // Where StampedName puts the stamp: before the weight suffix, else before the extension.
        std::size_t StampAt(std::string_view name) {
            std::string tail(name.substr(name.size() < 6 ? 0 : name.size() - 6));
            std::ranges::transform(tail, tail.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (tail == "_0.nif" || tail == "_1.nif") return name.size() - 6;
            const auto dot = name.find_last_of(".\\");
            return dot == std::string_view::npos || name[dot] == '\\' ? name.size() : dot;
        }

        // The stamp of `file` as a conversion of `name`: "" for `name` itself, nullopt for another file.
        std::optional<std::string> StampOf(std::string_view name, std::string_view file) {
            const auto n = Lower(name), f = Lower(file);
            if (f == n) return std::string();
            const auto at = StampAt(n);
            if (f.size() != n.size() + 17 || !f.starts_with(n.substr(0, at) + ".") || !f.ends_with(n.substr(at))) return std::nullopt;
            const auto hex = f.substr(at + 1, 16);
            if (!std::ranges::all_of(hex, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); })) return std::nullopt;
            return hex;
        }
    }

    std::string StampedName(std::string_view name, std::uint64_t stamp) {
        const auto at = StampAt(name);
        return std::format("{}.{:016x}{}", name.substr(0, at), stamp, name.substr(at));
    }

    bool IsGeneratedOf(std::string_view name, std::string_view file) { return StampOf(name, file).has_value(); }

    std::optional<std::string> PickGenerated(std::string_view name, const std::vector<std::string>& files) {
        std::optional<std::string> best, bestStamp;
        for (const auto& f : files) {
            const auto stamp = StampOf(name, f);
            if (stamp && (!bestStamp || *stamp > *bestStamp)) best = f, bestStamp = stamp;
        }
        return best;
    }

    bool IsZeroedBuild(const std::vector<ubeconv::Vector3>& built, const std::vector<ubeconv::Vector3>& base, float tol) {
        if (built.size() != base.size()) return false;
        for (std::size_t i = 0; i < built.size(); ++i) {
            if (built[i].DistanceTo(base[i]) > tol) return false;
        }
        return true;
    }

    bool IsHeadItem(std::uint32_t mask) {
        // slots 30, 31, 41, 42, 43 (bit = slot - 30)
        constexpr std::uint32_t kHead = (1u << 0) | (1u << 1) | (1u << 11) | (1u << 12) | (1u << 13);
        return (mask & kHead) && !(mask & kSlot32);
    }

    bool Has3BAEvidence(const std::vector<ShapeInfo>& shapes, const std::vector<std::string>& sliders) {
        // 0 % false positives on the 7,073 NYA slider sets (engine notes §9)
        constexpr std::array<std::string_view, 6> k3baSliders{"Labiaprotrude", "Labiaprotrudeback", "Clit",
                                                               "ClitSwell_v2",  "AnalTexPos_v2",     "AnalTexPosRe_v2"};
        constexpr std::size_t k3baBodyVerts = 18436;
        for (const auto& s : shapes) {
            if (Lower(s.name).starts_with("3ba") || s.vertexCount == k3baBodyVerts) return true;
        }
        for (const auto& name : sliders) {
            if (std::find(k3baSliders.begin(), k3baSliders.end(), name) != k3baSliders.end()) return true;
        }
        return false;
    }

    std::optional<std::size_t> PickProject(const std::vector<ProjectCandidate>& candidates, const std::vector<std::string>& built) {
        std::vector<std::string> names;
        for (const auto& b : built) names.push_back(Lower(b));
        std::optional<std::size_t> pick;
        std::size_t best = 0;
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            const auto& c = candidates[i];
            if (!c.exists) continue;
            std::size_t score = 0;
            for (const auto& s : c.shapes) score += std::ranges::find(names, Lower(s)) != names.end();
            if (!pick || score > best || (score == best && c.evidence && !candidates[*pick].evidence)) {
                pick = i;
                best = score;
            }
        }
        return pick;
    }

    std::optional<std::uintptr_t> MatchDavPatch(std::span<const std::uint8_t, 0x17> code) {
        // Xbyak emits 89 /r for a reg-reg mov; 8B /r is the other valid encoding.
        constexpr std::array<std::uint8_t, 6> movs89{0x4C, 0x89, 0xEA, 0x48, 0x89, 0xE9};  // mov rdx,r13; mov rcx,rbp
        constexpr std::array<std::uint8_t, 6> movs8B{0x49, 0x8B, 0xD5, 0x48, 0x8B, 0xCD};
        constexpr std::array<std::uint8_t, 7> tail{0xFF, 0xD0, 0x90, 0x90, 0x90, 0x90, 0x90};  // call rax; nop x5
        const auto movs = code.first<6>();
        if (!std::ranges::equal(movs, movs89) && !std::ranges::equal(movs, movs8B)) return std::nullopt;
        if (code[6] != 0x48 || code[7] != 0xB8) return std::nullopt;  // mov rax, imm64
        if (!std::ranges::equal(code.last<7>(), tail)) return std::nullopt;
        std::uint64_t target = 0;
        std::memcpy(&target, code.data() + 8, sizeof(target));
        if (!target) return std::nullopt;
        return static_cast<std::uintptr_t>(target);
    }

    std::optional<std::array<std::uint8_t, 0x17>> OriginalInitWornBytes(std::uintptr_t siteBase, std::uintptr_t callee) {
        // mov r9d,[rcx+38h]; and r9d,1; mov rdx,[rcx+158h]; mov rcx,rbp; call rel32
        std::array<std::uint8_t, 0x17> bytes{0x44, 0x8B, 0x49, 0x38, 0x41, 0x83, 0xE1, 0x01, 0x48, 0x8B, 0x91, 0x58,
                                             0x01, 0x00, 0x00, 0x48, 0x8B, 0xCD, 0xE8};
        const auto rel = static_cast<std::int64_t>(callee) - static_cast<std::int64_t>(siteBase + bytes.size());
        if (rel < INT32_MIN || rel > INT32_MAX) return std::nullopt;
        const auto rel32 = static_cast<std::int32_t>(rel);
        std::memcpy(bytes.data() + 0x13, &rel32, sizeof(rel32));
        return bytes;
    }

    bool MatchFaceDataSite(std::span<const std::uint8_t, 0x23> code) {
        constexpr std::array<std::int16_t, 0x23> pattern{
            0x4C, 0x8B, 0xB3, 0x58, 0x01, 0x00, 0x00,        // mov r14,[rbx+158h]   (TESNPC::race)
            0x4D, 0x85, 0xF6,                                // test r14,r14
            0x0F, 0x84, -1,   -1,   -1,   -1,                // jz rel32
            0x48, 0x8B, 0xCB,                                // mov rcx,rbx
            0xE8, -1,   -1,   -1,   -1,                      // call GetSex
            0x48, 0x63, 0xC8,                                // movsxd rcx,eax
            0x4D, 0x8B, 0xB4, 0xCE, 0xA8, 0x04, 0x00, 0x00,  // mov r14,[r14+rcx*8+4A8h]   (faceRelatedData)
        };
        return std::ranges::equal(code, pattern, [](std::uint8_t b, std::int16_t p) { return p < 0 || b == p; });
    }

    bool MenuSwapFits(std::span<const std::size_t> listSizes, std::size_t ubeAssets) {
        return !listSizes.empty() && std::ranges::all_of(listSizes, [&](std::size_t n) { return n >= ubeAssets; });
    }

    std::optional<std::size_t> TintSlot(const void* texture, std::span<const void* const> assetTextures) {
        if (!texture) return std::nullopt;
        const auto it = std::ranges::find(assetTextures, texture);
        return it != assetTextures.end() ? std::optional(static_cast<std::size_t>(it - assetTextures.begin())) : std::nullopt;
    }

    std::vector<TintMove> PlanTintMoves(std::span<const TintMaskRef> masks, std::span<const TintAssetRef> from,
                                        std::span<const TintAssetRef> to, bool clearNonSkin) {
        std::vector<TintMove> plan(masks.size());
        for (std::size_t i = 0; i < masks.size(); ++i) {
            const auto& mask = masks[i];
            if (!mask.slot || *mask.slot >= from.size()) continue;
            const auto& source = from[*mask.slot];
            const auto same = [&](const TintAssetRef& a) { return a.index == source.index; };
            const bool design = source.type == TintType::kPaint || source.type == TintType::kNone;
            if (!design && source.type != TintType::kDirt) {
                // One layer of this type per race: the races number them differently (Breton lips 23, Nord
                // and UBE 31), so the type decides; the index only breaks a tie.
                std::vector<std::size_t> candidates;
                for (std::size_t k = 0; k < to.size(); ++k) {
                    if (to[k].type == source.type) candidates.push_back(k);
                }
                if (candidates.size() > 1) {
                    std::erase_if(candidates, [&](std::size_t k) { return to[k].index != source.index; });
                }
                if (candidates.size() == 1) {
                    plan[i].to = candidates.front();
                } else {
                    plan[i].kept = TintKeep::kNoCounterpart;
                }
            } else if (design && mask.alpha > 0.0f) {
                plan[i].kept = TintKeep::kVisibleDesign;
            } else if (std::ranges::count_if(to, same) != 1) {
                plan[i].kept = TintKeep::kNoCounterpart;
            } else {
                const auto pos = static_cast<std::size_t>(std::ranges::find_if(to, same) - to.begin());
                if (to[pos].type == source.type) {
                    plan[i].to = pos;
                } else {
                    plan[i].kept = TintKeep::kOtherType;
                }
            }
            plan[i].clear = clearNonSkin && mask.type != TintType::kSkinTone;
        }
        return plan;
    }

    std::vector<std::size_t> RewrittenAssets(std::span<const std::string_view> recorded, std::span<const std::string_view> live) {
        const auto same = [](char a, char b) {
            const auto norm = [](char c) { return c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
            return norm(a) == norm(b);
        };
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i < std::min(recorded.size(), live.size()); ++i) {
            if (!std::ranges::equal(recorded[i], live[i], same)) out.push_back(i);
        }
        return out;
    }

    const void* PrivateTextures::Slot(std::size_t list, std::size_t index) const {
        const auto it = std::ranges::find_if(entries_, [&](const Entry& e) { return e.list == list && e.index == index; });
        return it != entries_.end() ? it->texture : nullptr;
    }

    bool PrivateTextures::Add(std::size_t list, std::size_t index, const void* texture, const void* origin) {
        if (!texture || Slot(list, index) || IsPrivate(texture)) return false;
        entries_.push_back({list, index, texture, origin});
        return true;
    }

    bool PrivateTextures::IsPrivate(const void* texture) const {
        return texture && std::ranges::find(entries_, texture, &Entry::texture) != entries_.end();
    }

    const void* PrivateTextures::Resolve(const void* texture) const {
        if (!texture) return nullptr;
        const auto it = std::ranges::find(entries_, texture, &Entry::texture);
        return it != entries_.end() ? it->origin : texture;
    }

    bool PrivateTextures::SetOrigin(const void* texture, const void* origin) {
        const auto it = texture ? std::ranges::find(entries_, texture, &Entry::texture) : entries_.end();
        if (it == entries_.end()) return false;
        it->origin = origin;
        return true;
    }

    PrivatizeCounts Privatize(PrivateTextures& pool, std::size_t list, std::span<const void*> textures,
                              std::span<const void* const> raceAssets,
                              const std::function<const void*(const void* origin)>& make,
                              const std::function<void(const void* slot, const void* origin)>& copyPath) {
        PrivatizeCounts counts;
        for (std::size_t i = 0; i < textures.size(); ++i) {
            const auto* texture = textures[i];
            if (!texture) continue;
            if (pool.IsPrivate(texture)) {
                ++counts.kept;  // path and origin stay: RaceMenu's makeup survives
                continue;
            }
            if (std::ranges::find(raceAssets, texture) == raceAssets.end()) continue;  // foreign
            const auto* slot = pool.Slot(list, i);
            if (!slot) {
                slot = make(texture);
                if (!slot || !pool.Add(list, i, slot, texture)) {
                    ++counts.failed;
                    continue;
                }
                ++counts.created;
            }
            pool.SetOrigin(slot, texture);
            copyPath(slot, texture);
            textures[i] = slot;
            ++counts.adopted;
        }
        return counts;
    }

    std::vector<const void*> OriginsForSave(const PrivateTextures& pool, std::span<const void*> textures) {
        std::vector<const void*> saved(textures.size(), nullptr);
        for (std::size_t i = 0; i < textures.size(); ++i) {
            if (!pool.IsPrivate(textures[i])) continue;
            saved[i] = textures[i];
            textures[i] = pool.Resolve(textures[i]);
        }
        return saved;
    }

    std::size_t PrivateAfterSave(const PrivateTextures& pool, std::span<const void*> textures, std::span<const void* const> saved) {
        std::size_t back = 0;
        for (std::size_t i = 0; i < std::min(textures.size(), saved.size()); ++i) {
            if (!saved[i] || !pool.IsPrivate(saved[i]) || textures[i] != pool.Resolve(saved[i])) continue;
            textures[i] = saved[i];
            ++back;
        }
        return back;
    }

    SaveWindow::BeginResult SaveWindow::Begin(const PrivateTextures& pool, std::span<std::vector<const void*>> lists) {
        if (IsOpen()) return {Begun::kAlreadyOpen, 0};
        std::vector<std::vector<const void*>> saved;
        std::size_t onOrigin = 0;
        for (auto& list : lists) {
            saved.push_back(OriginsForSave(pool, list));
            onOrigin += static_cast<std::size_t>(std::ranges::count_if(saved.back(), [](const void* t) { return t != nullptr; }));
        }
        if (!onOrigin) return {Begun::kNothingPrivate, 0};
        saved_ = std::move(saved);
        return {Begun::kOpened, onOrigin};
    }

    std::size_t SaveWindow::Close(const PrivateTextures& pool, std::span<std::vector<const void*>> lists) {
        std::size_t back = 0;
        for (std::size_t l = 0; l < std::min(lists.size(), saved_.size()); ++l) back += PrivateAfterSave(pool, lists[l], saved_[l]);
        saved_.clear();
        return back;
    }

    std::vector<AssetRestore> AssetsToRestore(std::span<const std::string_view> recorded, std::span<const std::string_view> live) {
        std::vector<AssetRestore> out;
        for (const auto pos : RewrittenAssets(recorded, live)) out.push_back({pos, recorded[pos]});
        return out;
    }

    std::vector<std::size_t> HeadPartsToReplace(std::span<const HeadPartRef> current, std::span<const std::uint32_t> defaultTypes) {
        std::vector<std::size_t> out;
        for (const auto& part : current) {
            if (part.valid) continue;
            const auto it = std::ranges::find(defaultTypes, part.type);
            if (it == defaultTypes.end()) continue;
            const auto pos = static_cast<std::size_t>(it - defaultTypes.begin());
            if (std::ranges::find(out, pos) == out.end()) out.push_back(pos);
        }
        return out;
    }

    std::vector<MakeupLayer> SnapshotMakeup(std::uint32_t list, std::span<const TintMaskView> masks) {
        std::vector<MakeupLayer> out;
        for (std::size_t i = 0; i < masks.size(); ++i) {
            const auto& m = masks[i];
            if (!m.present || m.type == TintType::kSkinTone || !(m.alpha > 0.0f) || m.path.empty()) continue;
            out.push_back({list, static_cast<std::uint32_t>(i), m.type, m.color, m.alpha, m.path});
        }
        return out;
    }

    std::vector<std::size_t> RestorableMakeup(std::span<const MakeupLayer> stash, std::uint32_t list,
                                              std::span<const TintMaskView> masks) {
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i < stash.size(); ++i) {
            const auto& layer = stash[i];
            if (layer.list != list || layer.index >= masks.size()) continue;
            const auto& m = masks[layer.index];
            if (m.present && m.type == layer.type) out.push_back(i);
        }
        return out;
    }

    namespace {
        template <class T>
        void Put(std::vector<std::uint8_t>& out, T value) {
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
            out.insert(out.end(), bytes, bytes + sizeof(T));
        }

        template <class T>
        bool Take(std::span<const std::uint8_t>& in, T& value) {
            if (in.size() < sizeof(T)) return false;
            std::memcpy(&value, in.data(), sizeof(T));
            in = in.subspan(sizeof(T));
            return true;
        }
    }

    std::vector<std::uint8_t> EncodeMakeup(std::span<const MakeupLayer> stash) {
        std::vector<std::uint8_t> out;
        Put(out, static_cast<std::uint32_t>(stash.size()));
        for (const auto& layer : stash) {
            Put(out, layer.list);
            Put(out, layer.index);
            Put(out, static_cast<std::uint8_t>(layer.type));
            Put(out, layer.color);
            Put(out, layer.alpha);
            const auto length = static_cast<std::uint16_t>(std::min<std::size_t>(layer.path.size(), 0xFFFF));
            Put(out, length);
            out.insert(out.end(), layer.path.begin(), layer.path.begin() + length);
        }
        return out;
    }

    std::optional<std::vector<MakeupLayer>> DecodeMakeup(std::span<const std::uint8_t> data) {
        std::uint32_t count = 0;
        if (!Take(data, count)) return std::nullopt;
        std::vector<MakeupLayer> out;
        for (std::uint32_t i = 0; i < count; ++i) {
            MakeupLayer layer;
            std::uint8_t type = 0;
            std::uint16_t length = 0;
            if (!Take(data, layer.list) || !Take(data, layer.index) || !Take(data, type) || !Take(data, layer.color) ||
                !Take(data, layer.alpha) || !Take(data, length) || data.size() < length)
                return std::nullopt;
            layer.type = static_cast<TintType>(type);
            layer.path.assign(reinterpret_cast<const char*>(data.data()), length);
            data = data.subspan(length);
            out.push_back(std::move(layer));
        }
        if (!data.empty()) return std::nullopt;
        return out;
    }

    bool ValidAfterRaceSwitch(const WornPartValidity& part) {
        if (!part.hasModel || !part.hasList || part.listsUbe) return true;
        if (part.type == 1) return false;
        // The mapped vanilla race offers only parts that fit any head: compatible eyes, hair, brows. Scars, facial hair
        // and misc parts are shaped for its head. A part without a model (MarksFemaleHumanoid00NoGash, the "no scar"
        // entry) draws nothing and stays (run 15).
        const bool fitsAnyHead = part.type == 2 || part.type == 3 || part.type == 6;
        const bool offered = part.listsRace || (fitsAnyHead && part.listsCounterpart);
        if (part.type == 2) return part.ubeCompatible && offered;
        return offered;
    }

    bool NeedsScarPlaceholder(std::span<const std::uint32_t> types) {
        return std::ranges::find(types, 5u) == types.end();
    }

    bool LeftoverOnUbeHead(const UbeHeadPart& part) {
        if (part.ubeMade || !part.hasModel) return false;
        return part.type == 5 || (part.type == 0 && !part.extraOfWornPart);
    }

    bool NeedsUbeMouth(std::span<const std::string_view> wornUbeModels, std::string_view mouthModel) {
        if (mouthModel.empty()) return false;
        const auto mouth = Lower(mouthModel);
        return std::ranges::none_of(wornUbeModels, [&mouth](std::string_view m) { return Lower(m) == mouth; });
    }

    std::vector<std::uint8_t> EncodeHeadParts(const HeadPartMemory& memory) {
        std::vector<std::uint8_t> out;
        Put(out, memory.race);
        Put(out, static_cast<std::uint32_t>(memory.parts.size()));
        for (const auto id : memory.parts) Put(out, id);
        return out;
    }

    std::optional<HeadPartMemory> DecodeHeadParts(std::span<const std::uint8_t> data) {
        HeadPartMemory out;
        std::uint32_t count = 0;
        if (!Take(data, out.race) || !Take(data, count) || data.size() != std::size_t(count) * sizeof(std::uint32_t))
            return std::nullopt;
        out.parts.resize(count);
        for (auto& id : out.parts) Take(data, id);
        return out;
    }

    bool UsableHeadMemory(bool sameRace, bool ube, std::span<const RememberedPart> parts) {
        if (!sameRace) return false;
        if (!ube && std::ranges::any_of(parts, [](const RememberedPart& p) { return p.ubeMade; })) return false;
        return std::ranges::any_of(parts, [ube](const RememberedPart& p) { return p.type == 1 && p.ubeMade == ube; });
    }

    PartSet CandidateSet(const PartOrigin& part) {
        if (part.ubeMade || !part.validForMappedRace) return PartSet::kNone;
        if (!part.baseGame) return part.playable ? PartSet::kForeign : PartSet::kNone;
        return part.vanillaRaceDefault ? PartSet::kNone : PartSet::kBaseGame;
    }

    std::vector<PartChange> PlayerPartChanges(std::span<const PartState> parts) {
        std::vector<PartChange> out;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const auto& p = parts[i];
            const bool ube = p.worn && p.compatible && p.target;
            if (ube && !(p.written && p.current)) {
                out.push_back({i, PartPaths::kWrite});
            } else if (!ube && p.written) {
                out.push_back({i, PartPaths::kRestore});
            }
        }
        return out;
    }

    std::vector<std::size_t> SuspendedExtras(std::span<const ExtraView> extras) {
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i < extras.size(); ++i) {
            if (extras[i].present && !extras[i].ubeMade) out.push_back(i);
        }
        return out;
    }

    std::string ModelCacheKey(std::uintptr_t sourceModel, std::string_view path) {
        // Hex has no '|', so the key is unambiguous.
        return std::format("{:X}|{}", sourceModel, path);
    }

    bool HideInRaceMenu(bool ubeMode, std::uint32_t headPartType, bool ubeMade, bool ubeCompatible, bool headFit) {
        constexpr std::uint32_t kFace = 1, kEyes = 2, kHair = 3;
        if (!ubeMode) return ubeMade;
        if (ubeMade) return false;
        if (headPartType == kFace) return true;
        if (ubeCompatible) return false;  // foreign eyes and brows on the UBE mesh (Spec C, STATUS.md item 26)
        if (headPartType == kEyes) return true;
        return !headFit && headPartType != kHair;
    }
}
