// Lay out the restore sets and the allowed prefetch pairs once, on the host.
// A span never moves at runtime, even after an interrupted load or a restore.
#include "chapter_argument.h"
#include "core/level_collision.h"
#include "core/native_retention.h"
#include "packed_image.h"
#include "me_mirror_rows.h"
#include "scene_weld.h"
#include "level_budget.h"
#include "vita/level_pack.h"
#include "vita/scene_batch.h"
#include "vita/scene_lod.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>

namespace {
namespace fs = std::filesystem;
using namespace amr;
using namespace amr::vita;
using namespace amr::vita::levels;

// Use the runtime's merged index. An obsolete index leaves the geometry
// usable but makes every new arrival hash its entire package on the owner.
void check_collision_sources(const campaign::ChapterSpec& spec, const std::string& stage) {
    std::vector<std::string> dirs(spec.zones.size());
    for (size_t i = 0; i < dirs.size(); ++i) {
        const auto dir = stage + "/E" + std::to_string(i);
        if (i && !fs::exists(dir + "/zone.levels") && !fs::exists(dir + "/scene/" + spec.persistent + ".vsc"))
            continue;
        dirs[i] = dir;
    }
    LevelCollisionSourceHashes hashes;
    const auto warning = hashes.open_me_zones(dirs, read_pack_stamp(dirs.at(0) + "/plain/me-boot.id"));
    if (!warning.empty()) throw std::runtime_error(warning);
    for (size_t i = 0; i < dirs.size(); ++i) {
        if (dirs[i].empty()) continue;
        for (const auto& level : spec.zones[i]) {
            const auto file = dirs[i] + "/plain/" + level + ".upk";
            LevelCollisionIdentity::Cost cost;
            uint64_t size = 0;
            Sha256Digest digest;
            if (!hashes.hash(file, &size, &digest, cost, false) || !cost.sample_hits)
                throw std::runtime_error("alc3.sources misses " + file + " (slow reads)");
            const auto base = dirs[i] + "/collision/" + level;
            if (!fs::is_regular_file(base + ".alc") ||
                (std::find(spec.volume_levels.begin(), spec.volume_levels.end(), level) != spec.volume_levels.end() &&
                 !fs::is_regular_file(base + ".volumes.alc")))
                throw std::runtime_error("missing collision for " + base);
        }
    }
}

struct Placement {
    uint64_t sets;
    Span* span;
};

uint32_t place(std::vector<Placement>& spans, unsigned pool) {
    std::stable_sort(spans.begin(), spans.end(), [&](const Placement& a, const Placement& b) {
        if (pool != Light && a.sets != b.sets) return a.sets > b.sets;
        return a.span->bytes > b.span->bytes;
    });
    std::multimap<uint32_t, Placement> used;
    uint32_t peak = 0;
    for (auto item : spans) {
        auto& s = *item.span;
        const auto align = pool == Light ? s.bytes : 64u;
        if (!item.sets || !s.bytes || (align & (align-1)) || (pool == Light && align > page_size))
            throw std::runtime_error("invalid pool request");
        auto move = [&](uint32_t start) {
            s.start = pool == Vertex ? (start + 191)/192*192 : (start + align-1) & ~(align-1);
            if (pool == Lod && s.start < lod_split && s.end() > lod_split) s.start = lod_split;
        };
        move(0);
        for (auto& pair : used) {
            if (pair.first >= s.end()) break;
            if (pair.second.sets & item.sets) move(std::max(s.start, pair.second.span->end()));
        }
        used.emplace(s.start, item);
        peak = std::max(peak, s.end());
    }
    return peak;
}

struct Bytes : std::vector<uint8_t> {
    void append(const void* src, size_t n) {
        auto p = static_cast<const uint8_t*>(src);
        if (n) insert(end(), p, p+n);
    }
    template<class T> void scalar(const T& value) { append(&value, sizeof value); }
    void text(const std::string& value) {
        scalar(uint32_t(value.size()));
        append(value.data(), value.size());
    }
};

Bytes metadata(const SceneData& scene, const std::vector<SceneDraw>& draws) {
    Bytes b;
    b.scalar(uint32_t(scene.draws.size()));
    b.scalar(uint32_t(scene.materials.size()));
    b.scalar(uint32_t(scene.bindings.size()));
    b.scalar(uint32_t(scene.lightmaps.size()));
    for (size_t i = 0; i < draws.size(); ++i) {
        const auto& d = scene.draws[i];
        b.scalar(draws[i]);
        double x = 0, y = 0, z = 0;
        for (unsigned j = 0; j < d.vertex_count; ++j) {
            const auto& v = scene.vertices[d.first_vertex + j];
            x += v.x;
            y += v.y;
            z += v.z;
        }
        const float center[] = {float(x/d.vertex_count), float(y/d.vertex_count), float(z/d.vertex_count)};
        b.scalar(center);
        b.scalar(d.first_vertex);
    }
    for (const auto& m : scene.materials) {
        b.scalar(m.texture_index);
        b.scalar(m.flags);
        b.scalar(m.loi_color);
        b.text(m.name);
        b.text(m.runner_actor);
    }
    for (const auto& binding : scene.bindings) {
        b.text(binding.actor);
        b.text(binding.component);
        b.text(binding.level);
        b.scalar(binding.baked_actor);
    }
    for (const auto& lm : scene.lightmaps) b.scalar(lm.texture_index);
    return b;
}

// Estimate from the owner's E6 sample taken after the zone upload. Undo
// only its replaceable blocks. All other render buffers stay charged.
LevelBudget flight_estimate() {
    LevelBudget p;
    auto user = [](unsigned bytes) { return (bytes + 4095u) & ~4095u; };
    const unsigned video = 47185920 + 40108032 + 4194304;
    const unsigned hud = 2359296;
    const unsigned cast = 3*MiB;
    p.free[0] = {video - hud - cast};
    p.free[1] = {26*MiB};
    p.free[2] = {47185920 + user(23892696) - user(22686*96) - user(138152) - user(107152)
                 - user(5435360) - 4919296};
    return p;
}

uint32_t number(const std::string& value) {
    size_t read = 0;
    const auto n = std::stoull(value, &read);
    if (read != value.size() || n > UINT32_MAX) throw std::runtime_error("invalid byte count");
    return uint32_t(n);
}

void check_banks(const Header& h, LevelBudget profile) {
    BudgetAllocator memory(profile);
    Pools pools(memory);
    const bool ok = admit(h, profile, memory, pools);
    for (unsigned i = 0; i < 3; ++i) {
        const char* bank[] = {"cdram", "phycont", "user"};
        std::cout << bank[i] << " reserved=" << memory.peak[i] << " largest_free=" << memory.largest(i) << '\n';
    }
    if (!ok) throw std::runtime_error(profile.zone_blocks ? "legacy scene blocks still active" :
                                      "level pools do not fit the free banks");
}

// Input boundary for the chapter survey. Each row lists the actual level
// names that may overlap, including hidden residents and predicted reads.
using ResidentSets = std::vector<campaign::Levels>;

struct Pack {
    Directory d;
    std::vector<uint64_t> masks, texture_masks;
    std::map<std::string, unsigned> ids;
    std::ofstream out;
    fs::path root;
    me::mirror::Rows mirrors;  // not empty: their vertices hold a frame, and all the small place in the light map
    size_t framed = 0;
    uint32_t offset() {
        auto at = out.tellp();
        if (at < 0 || at > INT32_MAX) throw std::runtime_error("level pack exceeds 2 GiB");
        return uint32_t(at);
    }
    template<class T> void write(const T& data) {
        if (!data.empty()) out.write(reinterpret_cast<const char*>(data.data()), data.size()*sizeof(data[0]));
    }

    void chunk(Level& l, uint64_t mask) {
        std::string path = (root / (std::string(l.name) + ".vsc")).string();
        std::string why;
        SceneData scene, mapped;
        SceneLods lod;
        if (!load_scene_file(path, &scene, &why) || !load_scene_lods(path + ".vsl", path, scene, &lod, &why)) throw std::runtime_error(why);
        std::vector<std::array<uint8_t, 4>> frames;  // batch_irradiance_scene writes over them
        if (!mirrors.materials.empty()) {
            frames.resize(scene.vertices.size());
            for (const auto& draw : scene.draws) if (mirrors.of(scene, draw))
                for (uint32_t i = draw.first_vertex; i < draw.first_vertex + draw.vertex_count; ++i) std::memcpy(&frames[i], &scene.vertices[i].nx, 4);
        }
        if (!batch_irradiance_scene(std::move(scene), &mapped, &why, true))
            throw std::runtime_error(why);
        if (!frames.empty()) for (const auto& draw : mapped.draws) {
            if (draw.material_index >= 0 && mapped.materials[size_t(draw.material_index)].flags & kMaterialVertexLight) continue;
            for (uint32_t i = draw.first_vertex; i < draw.first_vertex + draw.vertex_count; ++i) {
                small_light_place(mapped.vertices[i], frames[i].data());
                framed += frames[i] != std::array<uint8_t, 4>{};
            }
        }
        l.first = uint32_t(d.refs.size());
        l.count = uint32_t(mapped.textures.size());
        for (const auto& name : mapped.textures) {
            auto id = ids.at(name);
            d.refs.push_back(id);
            texture_masks[id] |= mask;
        }
        for (const auto& lm : mapped.lightmaps) d.images.at(d.refs.at(l.first + lm.texture_index)).light = 1;
        std::vector<SceneVertex> vertices;
        std::vector<SceneDraw> draws;
        packing::weld(mapped, lod, draws, vertices);
        auto meta = metadata(mapped, draws);
        l.metadata = {0, uint32_t(meta.size()), offset()};
        write(meta);
        l.vertices = {0, uint32_t(vertices.size()*sizeof(SceneVertex)), offset()};
        l.indices.bytes = uint32_t(mapped.indices.size()*2);
        write(vertices);
        l.groups = uint32_t(lod.groups.size());
        l.clusters = uint32_t(lod.clusters.size());
        std::vector<SceneLodCluster> clusters;
        std::vector<uint16_t> words;
        if (!compact_scene_lods(lod, draws, clusters, words, &why)) throw std::runtime_error(why);
        l.words = uint32_t(words.size());
        l.lod = {0, uint32_t(lod_bytes(l, d.header.version)), offset()};
        if (lod.exact_groups.size() != l.groups) throw std::runtime_error("missing exact groups");
        write(lod.groups);
        write(clusters);
        write(words);
        write(lod.exact_groups);
        CacheHash hash;
        hash.update(meta.data(), meta.size());
        hash.update(lod.groups.data(), lod.groups.size()*4);
        hash.update(clusters.data(), clusters.size()*sizeof(SceneLodCluster));
        hash.update(words.data(), words.size()*2);
        hash.update(lod.exact_groups.data(), lod.exact_groups.size());
        l.checksum = hash.digest();
    }

    void run(const campaign::ChapterSpec& spec, const std::string& path, const ResidentSets& sets, const LevelBudget& profile) {
        std::map<std::string, uint64_t> members;
        if (sets.size() > 64) throw std::runtime_error("too many simultaneous-set rows");
        for (size_t z = 0; z < sets.size(); ++z)
            for (const auto& level : sets[z]) members[level] |= uint64_t(1) << z;
        std::ifstream table(root / "bytes.tsv");
        std::map<std::string, size_t> expected;
        std::string line;
        while (std::getline(table, line)) {
            std::istringstream row(line);
            std::string key;
            size_t vb;
            if (row >> key >> vb) expected.emplace(key, vb);
        }
        auto add = [&](const std::string& key) {
            Level l{};
            if (key.size() >= sizeof l.name || !expected.count(key)) throw std::runtime_error("bad level " + key);
            std::strcpy(l.name, key.c_str());
            masks.push_back(members.at(key));
            if (expected.at(key)) {
                SceneData scene;
                std::string why;
                if (!load_scene_file((root / (key+".vsc")).string(), &scene, &why))
                    throw std::runtime_error(why);
                for (auto& name : scene.textures) ids.emplace(name, unsigned(ids.size()));
                d.header.refs += uint32_t(scene.textures.size());
                l.vertices.bytes = uint32_t(expected.at(key));
            }
            d.levels.push_back(l);
        };
        add(spec.persistent);
        for (const auto& key : spec.sublevels) add(key);
        d.header.version = mirrors.materials.empty() ? '3' : '4';
        d.sources.resize(spec.zones.size());
        std::ifstream id(root / "cook.id", std::ios::binary);
        if (!id.read(reinterpret_cast<char*>(d.sources.data()), d.sources.size()*sizeof(Sha256Digest)) ||
            id.peek() != EOF) throw std::runtime_error("missing or invalid cook.id");
        d.images.resize(ids.size());
        texture_masks.resize(ids.size());
        d.header.levels = uint32_t(d.levels.size());
        d.header.images = uint32_t(d.images.size());
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(path, std::ios::binary);
        out.seekp(sizeof(Header) + sizeof(Level)*d.levels.size() + sizeof(levels::Image)*ids.size()
                  + 4*d.header.refs + d.source_bytes());
        std::vector<Placement> pools[PoolCount];
        for (size_t i = 0; i < d.levels.size(); ++i) {
            auto& l = d.levels[i];
            if (!l.vertices.bytes) continue;
            chunk(l, masks[i]);
            pools[Vertex].push_back({masks[i], &l.vertices});
            pools[Index].push_back({masks[i], &l.indices});
            pools[Lod].push_back({masks[i], &l.lod});
        }
        for (const auto& pair : ids) {
            auto image = packing::prepare(root / "textures" / pair.first);
            auto& entry = d.images[pair.second];
            entry.desc = image.texture;
            entry.span = {0, entry.desc.bytes, offset()};
            write(image.bytes);
            pools[entry.light ? Light : Texture].push_back({texture_masks[pair.second], &entry.span});
        }
        for (unsigned i = 0; i < PoolCount; ++i) {
            d.header.capacity[i] = place(pools[i], i);
            std::cout << "pool " << i << " bytes " << d.header.capacity[i] << '\n';
        }
        check_banks(d.header, profile);
        d.header.bytes = offset();
        d.header.checksum = d.checksum();
        out.seekp(0);
        out.write(reinterpret_cast<const char*>(&d.header), sizeof d.header);
        write(d.levels);
        write(d.images);
        write(d.refs);
        const auto zones = uint32_t(d.sources.size());
        out.write(reinterpret_cast<const char*>(&zones), sizeof zones);
        write(d.sources);
        out.close();
        Directory check;
        std::string why;
        if (!check.open(path, why)) throw std::runtime_error(why);
        std::cout << d.levels.size() << " levels " << ids.size() << " textures " << d.header.bytes << " bytes\n";
        if (!mirrors.materials.empty()) std::cout << framed << " vertices with a frame for a reflection\n";
    }
};
} // namespace

int main(int argc, char** argv) try {
    amr::campaign::take_chapter_table(argc, argv);
    if (argc < 3) throw std::runtime_error(
        "me_stream_pack [--chapters FILE] chapter chunks file 0+2[+package] ... | --check file --free VIDEO PHY USER "
        "[--cap bytes] [--user-lights] [--zone-blocks count] [--stage chapter dir]\n  --mirrors stage least: for levels.mirror (me_mirror_pack)");
    const bool check = std::string(argv[1]) == "--check";
    auto* spec = check ? nullptr : amr::campaign::chapter_for_id(argv[1]);
    if (!check && (!spec || argc < 5)) throw std::runtime_error("unknown or incomplete chapter");
    ResidentSets sets;
    LevelBudget profile;
    bool measured = false;
    std::string stage, mirror_stage;
    float mirror_least = 0;
    for (int i = check ? 3 : 4; i < argc; ++i) {
        const std::string arg = argv[i];
        if (check && arg == "--stage" && i+2 < argc) {
            spec = amr::campaign::chapter_for_id(argv[++i]);
            if (!spec) throw std::runtime_error("unknown chapter");
            stage = argv[++i];
            if (stage.empty()) throw std::runtime_error("missing stage directory");
        } else if (arg == "--free" && i + 3 < argc) {
            for (auto& bank : profile.free) {
                bank.clear();
                std::istringstream sizes(argv[++i]);
                std::string value;
                while (std::getline(sizes, value, '+')) bank.push_back(number(value));
                if (bank.empty()) throw std::runtime_error("missing free spans");
            }
            measured = true;
        } else if (arg == "--cap" && i+1 < argc) profile.video_limit = number(argv[++i]);
        else if (arg == "--user-lights") profile.phy_lights = false;
        else if (arg == "--mirrors" && i+2 < argc) mirror_stage = argv[++i], mirror_least = std::stof(argv[++i]);
        else if (arg == "--zone-blocks" && i+1 < argc) profile.zone_blocks = number(argv[++i]);
        else {
            if (check || arg.empty() || arg.back() == '+') throw std::runtime_error("invalid resident set");
            std::istringstream row(arg);
            std::string part;
            sets.emplace_back();
            while (std::getline(row, part, '+')) {
                if (std::find(spec->sublevels.begin(), spec->sublevels.end(), part) != spec->sublevels.end()) {
                    sets.back().push_back(part);
                    continue;
                }
                const auto& zone = spec->zones.at(number(part));
                sets.back().insert(sets.back().end(), zone.begin(), zone.end());
            }
        }
    }
    if (!measured) {
        if (!spec || spec->id != "SP01b") throw std::runtime_error("supply post-upload --free counts");
        profile.free = flight_estimate().free;
        std::cout << "estimated banks from Flight E6, post HUD and cast\n";
    }
    if (check) {
        Directory d;
        std::string why;
        if (!d.open(argv[2], why)) throw std::runtime_error(why);
        if (!stage.empty() && !d.matches(stage, spec->persistent, spec->zones.size(), why, true))
            throw std::runtime_error(why);
        if (!stage.empty()) check_collision_sources(*spec, stage);
        check_banks(d.header, profile);
        return 0;
    }
    const fs::path file = argv[3], temp = file.string()+".part";
    if (fs::exists(temp)) throw std::runtime_error("busy level pack output");
    try {
        Pack p;
        p.root = argv[2];
        if (!mirror_stage.empty()) {
            p.mirrors.least = mirror_least;
            p.mirrors.read(mirror_stage, spec->zones.size());
        }
        p.run(*spec, temp.string(), sets, profile);
        fs::rename(temp, file);
    } catch (...) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
