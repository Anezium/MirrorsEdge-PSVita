// Lay out the restore sets and the allowed prefetch pairs once, on the host.
// A span never moves at runtime, even after an interrupted load or a restore.
#include "core/me_campaign.h"
#include "packed_image.h"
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

Bytes metadata(const SceneData& scene) {
    Bytes b;
    b.scalar(uint32_t(scene.draws.size()));
    b.scalar(uint32_t(scene.materials.size()));
    b.scalar(uint32_t(scene.bindings.size()));
    b.scalar(uint32_t(scene.lightmaps.size()));
    for (const auto& d : scene.draws) {
        b.scalar(d);
        double x = 0, y = 0, z = 0;
        for (unsigned j = 0; j < d.vertex_count; ++j) {
            const auto& v = scene.vertices[d.first_vertex + j];
            x += v.x;
            y += v.y;
            z += v.z;
        }
        const float center[] = {float(x/d.vertex_count), float(y/d.vertex_count), float(z/d.vertex_count)};
        b.scalar(center);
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

struct Pack {
    Directory d;
    std::vector<uint64_t> masks, texture_masks;
    std::map<std::string, unsigned> ids;
    std::ofstream out;
    fs::path root;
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
        if (!load_scene_file(path, &scene, &why) ||
            !load_scene_lods(path + ".vsl", path, scene, &lod, &why) ||
            !batch_irradiance_scene(std::move(scene), &mapped, &why, true))
            throw std::runtime_error(why);
        l.first = uint32_t(d.refs.size());
        l.count = uint32_t(mapped.textures.size());
        for (const auto& name : mapped.textures) {
            auto id = ids.at(name);
            d.refs.push_back(id);
            texture_masks[id] |= mask;
        }
        for (const auto& lm : mapped.lightmaps) d.images.at(d.refs.at(l.first + lm.texture_index)).light = 1;
        auto meta = metadata(mapped);
        l.metadata = {0, uint32_t(meta.size()), offset()};
        write(meta);
        l.vertices = {0, uint32_t(mapped.vertices.size()*24), offset()};
        l.indices.bytes = uint32_t(mapped.indices.size()*2);
        write(mapped.vertices);
        l.groups = uint32_t(lod.groups.size());
        l.clusters = uint32_t(lod.clusters.size());
        l.words = uint32_t(lod.indices.size());
        l.lod = {0, uint32_t(lod_bytes(l)), offset()};
        if (lod.exact_groups.size() != l.groups) throw std::runtime_error("missing exact groups");
        write(lod.groups);
        write(lod.clusters);
        write(lod.indices);
        write(lod.exact_groups);
        CacheHash hash;
        hash.update(meta.data(), meta.size());
        hash.update(lod.groups.data(), lod.groups.size()*4);
        hash.update(lod.clusters.data(), lod.clusters.size()*sizeof(SceneLodCluster));
        hash.update(lod.indices.data(), lod.indices.size()*4);
        hash.update(lod.exact_groups.data(), lod.exact_groups.size());
        l.checksum = hash.digest();
    }

    void run(const campaign::ChapterSpec& spec, const std::string& path, const std::vector<uint64_t>& pairs) {
        std::map<std::string, uint64_t> members;
        for (size_t z = 0; z < spec.zones.size(); ++z)
            for (const auto& level : spec.zones[z]) members[level] |= uint64_t(1) << z;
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
            uint64_t mask = 0;
            for (size_t i = 0; i < pairs.size(); ++i)
                if (pairs[i] & members.at(key)) mask |= uint64_t(1) << i;
            masks.push_back(mask);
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
        d.images.resize(ids.size());
        texture_masks.resize(ids.size());
        d.header.levels = uint32_t(d.levels.size());
        d.header.images = uint32_t(d.images.size());
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(path, std::ios::binary);
        out.seekp(sizeof(Header) + sizeof(Level)*d.levels.size() + sizeof(levels::Image)*ids.size()
                  + 4*d.header.refs);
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
        d.header.bytes = offset();
        d.header.checksum = d.checksum();
        out.seekp(0);
        out.write(reinterpret_cast<const char*>(&d.header), sizeof d.header);
        write(d.levels);
        write(d.images);
        write(d.refs);
        out.close();
        Directory check;
        std::string why;
        if (!check.open(path, why)) throw std::runtime_error(why);
        std::cout << d.levels.size() << " levels " << ids.size() << " textures " << d.header.bytes << " bytes\n";
    }
};
} // namespace

int main(int argc, char** argv) try {
    if (argc < 5 || argc > 67) throw std::runtime_error("usage: me_stream_pack chapter chunks file 0+2 2+3 ...");
    auto* spec = amr::campaign::chapter_for_id(argv[1]);
    if (!spec || spec->zones.size() > 63) throw std::runtime_error("unknown or oversized chapter");
    std::vector<uint64_t> pairs;
    uint64_t all = 0;
    for (int i = 4; i < argc; ++i) {
        std::istringstream row(argv[i]);
        unsigned a, b;
        char plus;
        if (!(row >> a >> plus >> b) || !row.eof() || plus != '+' ||
            a >= spec->zones.size() || b >= spec->zones.size()) throw std::runtime_error("invalid pair");
        pairs.push_back((1ull << a) | (1ull << b));
        all |= pairs.back();
    }
    if (all != (1ull << spec->zones.size())-1) throw std::runtime_error("missing restore set");
    Pack p;
    p.root = argv[2];
    p.run(*spec, argv[3], pairs);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
