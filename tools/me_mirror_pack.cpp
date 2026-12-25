// levels.mirror for a finished level pack: what its surfaces need to show a real reflection (vita/mirror_file.h).
// The pack itself is not changed.
#include "core/gxm_swizzle.h"
#include "me_mirror_cook.h"
#include "scene_weld.h"
#include "vita/level_pack.h"
#include "vita/scene_batch.h"
#include "vita/scene_lod.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

namespace {
using namespace amr;
using namespace amr::vita;
namespace fs = std::filesystem;

void require(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }

struct Row { MirrorLook look; std::string sky; float amount = 0; };
using Rows = std::map<std::string, Row>;  // by name and picture of the material

void read(const fs::path& scene, Rows& rows, std::map<std::string, fs::path>& skies) {
    std::ifstream in(scene / "mirrors.tsv");
    std::string line;
    if (!std::getline(in, line)) return;
    require(line == "material\ttexture\tcube\tsky\tamount\tmoves\tleft\tat\tby\tmean", "another mirrors.tsv in " + scene.string());
    while (std::getline(in, line)) {
        std::istringstream s(line);
        std::string name, texture, value;
        Row r;
        std::getline(s, name, '\t');
        std::getline(s, texture, '\t');
        std::getline(s, value, '\t');
        std::getline(s, r.sky, '\t');
        float moves, left;
        s >> r.amount >> moves >> left;
        for (auto* v : {r.look.at, r.look.by, r.look.mean}) s >> v[0] >> v[1] >> v[2];
        require(bool(s), "bad row in " + scene.string() + ": " + line);
        skies.emplace(r.sky, scene / r.sky);
        rows.emplace(name + '\t' + texture, r);
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (argc < 5) {
        std::cerr << "usage: me_mirror_pack <levels.vlp> <chunks> <stage of the chapter> <levels.mirror> [least amount = 0.1] [side = 128]\n";
        return 2;
    }
    const fs::path chunks(argv[2]), stage(argv[3]);
    const float least = argc > 5 ? std::stof(argv[5]) : .1f;
    const uint32_t side = argc > 6 ? uint32_t(std::stoul(argv[6])) : 128;
    std::string why;
    levels::Directory pack;
    require(pack.open(argv[1], why), why);
    Rows rows;
    std::map<std::string, fs::path> files;
    for (size_t i = 0; i < pack.sources.size(); ++i) read(stage / ("E" + std::to_string(i)) / "scene", rows, files);
    require(!rows.empty(), "no mirrors.tsv: cook the scenes with --mirrors");

    MirrorFile out;
    out.sources = pack.sources;
    std::vector<uint8_t> pictures;
    std::vector<MirrorFrame> frames;
    std::map<std::string, uint32_t> skies, looks;
    size_t reflecting = 0, vertex_lit = 0, needed = 0;
    for (const auto& l : pack.levels) {
        if (!l.vertices.bytes) continue;
        const auto path = (chunks / (std::string(l.name) + ".vsc")).string();
        SceneData scene, mapped;
        SceneLods lod;
        require(load_scene_file(path, &scene, &why) && load_scene_lods(path + ".vsl", path, scene, &lod, &why), why);
        auto copy = scene;
        require(batch_irradiance_scene(std::move(copy), &mapped, &why, true), why);
        std::vector<SceneDraw> draws;
        std::vector<SceneVertex> vertices;
        packing::weld(mapped, lod, draws, vertices);
        require(vertices.size() * sizeof(SceneVertex) == l.vertices.bytes, std::string(l.name) + " is another cook than the pack");
        MirrorFile::Level level;
        level.materials = uint32_t(scene.materials.size());
        level.vertices = uint32_t(vertices.size());
        std::vector<MirrorFrame> mine(vertices.size());
        std::map<uint32_t, uint32_t> used;  // material, look
        std::map<uint32_t, std::set<uint32_t>> read;  // material, vertices
        for (size_t i = 0; i < draws.size(); ++i) {
            const auto& d = draws[i];
            if (d.material_index < 0 || d.flags & kSceneDecal || scene_draw_moves(d)) continue;
            const auto& m = scene.materials[size_t(d.material_index)];
            const auto key = m.name + '\t' + (m.texture_index < 0 ? "-" : scene.textures[size_t(m.texture_index)]);
            const auto row = rows.find(key);
            if (row == rows.end() || row->second.amount < least || m.flags & (kMaterialMasked | kMaterialAdditive | kMaterialModulate)) continue;
            if (m.flags & kMaterialVertexLight) { ++vertex_lit; continue; }
            auto sky = skies.find(row->second.sky);
            if (sky == skies.end()) {
                std::ifstream file(files.at(row->second.sky), std::ios::binary);
                MirrorSky s;
                std::vector<char> bytes;
                file.read(reinterpret_cast<char*>(&s), sizeof s);
                if (file) bytes.assign(std::istreambuf_iterator<char>(file), {});
                require(bytes.size() == s.bytes && s.side >= side, "bad picture " + row->second.sky);
                size_t skip = 0;
                for (; s.side > side; s.side /= 2, --s.levels) skip += size_t(s.side) * s.side / 2;
                pictures.resize((pictures.size() + 15) / 16 * 16);
                s.at = uint32_t(pictures.size());
                s.bytes -= uint32_t(skip);
                const auto* from = reinterpret_cast<const uint8_t*>(bytes.data()) + skip;
                for (uint32_t i = 0, w = s.side; i < s.levels; ++i, w /= 2) {
                    std::vector<uint8_t> turned;
                    require(gxm_swizzle_mip(from, size_t(w) * w / 2, w / 4, w / 4, 8, &turned, &why), why);
                    pictures.insert(pictures.end(), turned.begin(), turned.end());
                    from += size_t(w) * w / 2;
                }
                sky = skies.emplace(row->second.sky, uint32_t(out.skies.size())).first;
                out.skies.push_back(s);
            }
            const auto [look, fresh] = looks.emplace(key, uint32_t(out.looks.size()));
            if (fresh) {
                out.looks.push_back(row->second.look);
                out.looks.back().sky = sky->second;
            }
            // The weld keeps the first of equal vertices, in their order.
            const auto& from = scene.draws[i];
            const auto all = me::mirror::frames(scene, from);
            uint32_t at = d.first_vertex;
            if (d.vertex_count == from.vertex_count) at = uint32_t(std::copy(all.begin(), all.end(), mine.begin() + at) - mine.begin());
            else {
                std::set<std::array<uint8_t, sizeof(SceneVertex)>> seen;
                for (uint32_t j = 0; j < from.vertex_count; ++j) {
                    std::array<uint8_t, sizeof(SceneVertex)> bytes;
                    std::memcpy(bytes.data(), &mapped.vertices[from.first_vertex + j], bytes.size());
                    if (seen.insert(bytes).second) mine.at(at++) = all[j];
                }
            }
            require(at == d.first_vertex + d.vertex_count, std::string(l.name) + " lost a vertex");
            used.emplace(uint32_t(d.material_index), look->second);
            auto& mine_too = read[uint32_t(d.material_index)];
            for (uint32_t v = d.first_vertex; v < at; ++v) mine_too.insert(mine_too.end(), v);
            ++reflecting;
        }
        if (used.empty()) continue;
        std::vector<std::vector<uint32_t>> sets;
        for (const auto& [material, look] : used) sets.emplace_back(read[material].begin(), read[material].end()), needed += sets.back().size();
        const auto places = me::mirror::fold(sets, level.count);
        level.first = uint32_t(frames.size());
        frames.resize(frames.size() + level.count);
        size_t row = 0;
        for (const auto& [material, look] : used) {
            const auto& set = sets[row];
            level.rows.push_back({material, look, set.front(), set.back() + 1, level.first + places[row]});
            for (const uint32_t v : set) frames[level.first + places[row] + v - set.front()] = mine[v];
            ++row;
        }
        std::cout << "level\t" << l.name << '\t' << level.rows.size() << " materials\t" << level.count * sizeof(MirrorFrame) << " bytes of frames\n";
        out.levels.emplace(l.name, std::move(level));
    }
    out.sky_bytes = uint32_t(pictures.size());
    out.frames = uint32_t(frames.size());
    require(out.write(argv[4], pictures, frames), "cannot write " + std::string(argv[4]));
    std::cout << "mirrors: " << reflecting << " draws, " << out.looks.size() << " materials, " << out.skies.size() << " pictures "
              << pictures.size() << " bytes, frames " << frames.size() * sizeof(MirrorFrame) << " bytes, full " << needed * sizeof(MirrorFrame) << "; vertex lit, left out: " << vertex_lit << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "me_mirror_pack: " << e.what() << '\n';
    return 1;
}
