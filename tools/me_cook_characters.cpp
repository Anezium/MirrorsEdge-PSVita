// SP00 host cook. Only the VSK1/VAN1/VTX1 readers are needed on the target.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/material.h"
#include "core/me_runtime.h"
#include "core/texture.h"
#include "host/vsk_write.h"
#include "vita/alice_file.h"
#include "vita/skin_neon.h"

namespace fs = std::filesystem;
using namespace amr;

namespace {

struct Part {
    std::string file;
    Object* object = nullptr;
    SkelMesh source;
    vita::AliceMesh runtime;
};

struct Actor {
    std::string name;
    std::vector<Part> parts;
    std::vector<Object*> sets;
};

std::string asset_id(Object* obj) {
    return obj->package->name() + "-" + std::to_string(obj->export_index + 1);
}

void discover(Linker& lk, Actor& faith, Actor& celeste) {
    for (size_t i = 0; i < lk.packages().size(); ++i) {
        const auto& package = lk.packages()[i]->name();
        if (package != "TdGame" && package != "Tutorial_p") continue;
        for (auto* obj : lk.package_exports(i)) {
            if (!obj || !obj->cls || (obj->flags & RF_ClassDefaultObject)) continue;
            if (obj->cls->name == names().make("SkeletalMesh")) {
                if (obj->name == names().make("SK_UpperBody")) faith.parts[0].object = obj;
                if (obj->name == names().make("SK_LowerBody")) faith.parts[1].object = obj;
                if (obj->name == names().make("SK_Celeste")) celeste.parts[0].object = obj;
            }
            if (obj->cls->name != names().make("TdAnimSet")) continue;
            const auto name = NameTable::lower(names().str(obj->name));
            // PreviewSkelMeshName points the SP00 Character1p set at the
            // upper body. The similarly named *_Faith set is third person.
            if (name.rfind("as_c1p_", 0) == 0 || name == "as_bf_sp00_celeste_character1p" ||
                name == "as_cs_sp03_intro_faith1p") faith.sets.push_back(obj);
            if (name.rfind("as_ai_celeste_unarmed", 0) == 0) celeste.sets.push_back(obj);
        }
    }
}

// The upper/lower body share one VAN1 only if bone indices mean exactly the
// same thing on both meshes. A matching bone count alone is insufficient.
void check_skeleton(const SkelMesh& a, const SkelMesh& b) {
    if (a.bones.size() != b.bones.size()) throw std::runtime_error("different skeleton sizes");
    for (size_t i = 0; i < a.bones.size(); ++i) {
        const auto& x = a.bones[i];
        const auto& y = b.bones[i];
        if (x.name != y.name || x.parent != y.parent ||
            x.ref.pos.x != y.ref.pos.x || x.ref.pos.y != y.ref.pos.y || x.ref.pos.z != y.ref.pos.z ||
            x.ref.rot.x != y.ref.rot.x || x.ref.rot.y != y.ref.rot.y ||
            x.ref.rot.z != y.ref.rot.z || x.ref.rot.w != y.ref.rot.w)
            throw std::runtime_error("incompatible bind pose: " + x.name);
    }
}

struct Cook {
    Linker& lk;
    fs::path dst;
    TextureCacheSet owners;
    std::set<std::string> textures;
    std::ostringstream report;
    std::ofstream manifest;
    size_t mesh_bytes = 0, anim_bytes = 0, texture_bytes = 0, meshes = 0, clips = 0;
    float max_delta = 0, max_quantization = 0, max_vertex_error = 0;

    Cook(Linker& linker, const fs::path& pc, const fs::path& output)
        : lk(linker), dst(output), owners(pc.string(), TexturePlatform::GogPC) {
        for (const auto& file : fs::recursive_directory_iterator(pc)) {
            if (file.is_regular_file() && NameTable::lower(file.path().extension().string()) == ".upk")
                owners.add_pc_owner(file.path().stem().string(), file.path().string());
        }
        fs::create_directories(dst);
        manifest.exceptions(std::ios::badbit | std::ios::failbit);
        manifest.open(dst / "clips.tsv");
        manifest << "actor\tset\tsequence\tfile\tframes\tseconds\ttracks\tbytes\n";
        report << "SP00 GOG 41238 v536/43 LOD0 (host)\n";
    }

    VitaMeshMaterial material(Object* obj) {
        if (!obj) throw std::runtime_error("missing material");
        const auto info = resolve_material(lk, obj);
        auto* tex = info.texture;
        if (!tex || !tex->package || tex->export_index < 0)
            throw std::runtime_error(obj->path() + ": missing diffuse (" + info.rule + ")");
        const auto id = asset_id(tex);
        report << "  " << obj->path() << " -> " << tex->path() << " " << id << ".vtex\n";
        if (textures.insert(id).second) {
            const auto path = (dst / (id + ".vtex")).string();
            TextureData data, check;
            std::string error;
            if (!load_texture(tex, owners, 512, &data, &error) ||
                !write_vita_texture(data, path, &error) || !read_vita_texture(path, &check, &error))
                throw std::runtime_error(tex->path() + ": " + error);
            if (check.format != data.format || check.mips.empty() || check.mips.size() != data.mips.size())
                throw std::runtime_error("bad texture round trip: " + path);
            for (size_t i = 0; i < check.mips.size(); ++i)
                if (check.mips[i].data != data.mips[i].data)
                    throw std::runtime_error("mip mismatch: " + path);
            texture_bytes += fs::file_size(path);
        }
        return {obj->path(), id, info.two_sided, info.blend == MaterialBlend::Masked,
                info.blend == MaterialBlend::Translucent};
    }

    void mesh(Part& part) {
        std::string error;
        auto& source = part.source;
        if (!load_skeletal_mesh(lk, part.object, &source, &error))
            throw std::runtime_error(part.file + ": " + error);
        std::vector<VitaMeshMaterial> table;
        for (auto* obj : source.materials) table.push_back(material(obj));
        const auto path = (dst / part.file).string();
        auto& runtime = part.runtime;
        if (!write_vita_mesh(source, table, path, &error) ||
            !vita::load_alice_mesh(path, &runtime, &error)) throw std::runtime_error(error);
        if (runtime.bones.size() != source.bones.size() || runtime.indices != source.indices ||
            runtime.skin_stream.size() != source.vertices.size() || runtime.sections.size() != source.sections.size())
            throw std::runtime_error("bad mesh round trip: " + path);
        mesh_bytes += runtime.file_bytes;
        ++meshes;
        report << part.file << " source=" << part.object->path() << " bones=" << source.bones.size()
               << " vertices=" << source.vertices.size() << " triangles=" << source.indices.size()/3
               << " sections=" << source.sections.size() << " bytes=" << runtime.file_bytes << '\n';
    }

    void verify_pose(const Actor& actor, const AnimSequence& seq, const std::vector<size_t>& tracks,
                     const vita::AliceAnim& anim) {
        const auto& base = actor.parts.front().runtime;
        std::vector<BoneXform> pose, reference;
        std::vector<Mat4> palette, original;
        std::vector<BoneXform> mapped(tracks.size());
        // Half a VAN1 quantization step per axis, plus float arithmetic.
        // Long SP00 route clips span thousands of units on some helper bones.
        std::vector<float> tolerance(tracks.size());
        for (size_t i = 0; i < tracks.size(); ++i) {
            const auto& keys = seq.tracks[tracks[i]].pos;
            for (auto axis : {&Vec3::x, &Vec3::y, &Vec3::z}) {
                float lo = keys.front().*axis, hi = lo;
                for (const auto& key : keys) {
                    lo = std::min(lo, key.*axis);
                    hi = std::max(hi, key.*axis);
                }
                tolerance[i] += (hi - lo) / (2.f * 65535) + 8 * std::numeric_limits<float>::epsilon() *
                                std::max({1.f, std::abs(lo), std::abs(hi)});
            }
        }
        for (float fraction : {0.f, 0.5f, 1.f}) {
            const float time = fraction * anim.duration;
            vita::alice_pose(base, anim, time, false, false, &pose);
            if (!sample_sequence(seq, time, false, &reference)) throw std::runtime_error(seq.name);
            for (size_t i = 0; i < pose.size(); ++i) {
                const auto& a = pose[i];
                const auto& b = reference.at(tracks[i]);
                mapped[i] = b;
                const float delta = std::abs(a.pos.x - b.pos.x) + std::abs(a.pos.y - b.pos.y) +
                                    std::abs(a.pos.z - b.pos.z);
                const float dot = a.rot.x*b.rot.x + a.rot.y*b.rot.y + a.rot.z*b.rot.z + a.rot.w*b.rot.w;
                if (!(delta <= tolerance[i] && std::abs(dot) > 0.99999f))
                    throw std::runtime_error("VAN1 pose mismatch: " + anim.name + "/" + base.bones[i].name);
                max_quantization = std::max(max_quantization, delta);
            }
            vita::alice_skin_palette(base, pose, Mat4{}, &palette);
            vita::alice_skin_palette(base, mapped, Mat4{}, &original);
            for (const auto& m : palette)
                for (float x : m.m)
                    if (!std::isfinite(x)) throw std::runtime_error("nonfinite matrix: " + anim.name);
            const Vec3 root = pose.front().pos;
            for (const auto& part : actor.parts) {
                for (size_t i = 0; i < part.source.vertices.size(); ++i) {
                    const auto p = skin_vertex_position(part.source.vertices[i], palette);
                    const auto q = vita::skin_position_neon(part.runtime.skin_stream[i], palette);
                    const auto src = skin_vertex_position(part.source.vertices[i], original);
                    if (!(std::abs(p.x - root.x) < 400 && std::abs(p.y - root.y) < 400 &&
                          std::abs(p.z - root.z) < 400)) throw std::runtime_error("bad bounds: " + anim.name);
                    const float delta = std::abs(p.x - q.x) + std::abs(p.y - q.y) + std::abs(p.z - q.z);
                    if (!(delta < 0.005f)) throw std::runtime_error("skinning mismatch: " + anim.name);
                    max_delta = std::max(max_delta, delta);
                    const float loss = std::abs(src.x - q.x) + std::abs(src.y - q.y) + std::abs(src.z - q.z);
                    if (!(loss < 1.f)) throw std::runtime_error("VAN1 skinning loss: " + anim.name);
                    max_vertex_error = std::max(max_vertex_error, loss);
                }
            }
        }
    }

    void actor(Actor& actor) {
        report << "\n" << actor.name << '\n';
        const auto& skeleton = actor.parts.front().source;
        const size_t vsk = mesh_bytes, vtx = texture_bytes;
        size_t vertices = 0, triangles = 0;
        for (auto& part : actor.parts) {
            mesh(part);
            if (&part != &actor.parts.front()) check_skeleton(skeleton, part.source);
            vertices += part.source.vertices.size();
            triangles += part.source.indices.size() / 3;
        }
        bool stand = false, run = false;
        const size_t before = clips, bytes = anim_bytes;
        for (auto* obj : actor.sets) {
            AnimSet set;
            std::string error;
            if (!load_anim_set(lk, obj, &set, &error))
                throw std::runtime_error(obj->path() + ": " + error);
            std::vector<size_t> tracks;
            for (const auto& bone : skeleton.bones) {
                const auto it = std::find(set.bone_names.begin(), set.bone_names.end(), bone.name);
                if (it == set.bone_names.end()) throw std::runtime_error(set.name + ": missing " + bone.name);
                tracks.push_back(size_t(it - set.bone_names.begin()));
            }
            report << set.name << " tracks=" << set.bone_names.size()
                   << " sequences=" << set.sequences.size() << '\n';
            for (const auto& seq : set.sequences) {
                if (seq.tracks.size() != set.bone_names.size())
                    throw std::runtime_error("track count mismatch: " + seq.name);
                const auto file = actor.name + "-" + asset_id(seq.object) + ".van";
                const auto path = (dst / file).string();
                vita::AliceAnim anim;
                if (!write_vita_anim(skeleton, set, seq, path, &error) ||
                    !vita::load_alice_anim(path, &anim, &error)) throw std::runtime_error(error);
                if (anim.tracks.size() != skeleton.bones.size() || anim.name != seq.name ||
                    anim.frames != uint32_t(seq.num_frames) || anim.duration != seq.length)
                    throw std::runtime_error("incomplete bone mapping: " + obj->path() + "." + seq.name);
                verify_pose(actor, seq, tracks, anim);
                manifest << actor.name << '\t' << set.name << '\t' << seq.name << '\t' << file
                         << '\t' << anim.frames << '\t' << anim.duration << '\t' << anim.tracks.size()
                         << '\t' << anim.file_bytes << '\n';
                stand |= NameTable::lower(seq.name) == "stand";
                run |= NameTable::lower(seq.name) == "runfwd";
                anim_bytes += anim.file_bytes;
                ++clips;
            }
        }
        if (!stand || !run) throw std::runtime_error(actor.name + ": missing locomotion");
        report << actor.name << " meshes=" << actor.parts.size() << " bones=" << skeleton.bones.size()
               << " vertices=" << vertices << " triangles=" << triangles
               << " sets=" << actor.sets.size() << " sequences=" << clips - before
               << " mesh_bytes=" << mesh_bytes - vsk << " animation_bytes=" << anim_bytes - bytes
               << " texture_bytes=" << texture_bytes - vtx << '\n';
    }

    void finish() {
        manifest.close();
        report << "\nmeshes=" << meshes << " sequences=" << clips << " textures=" << textures.size()
               << "\nVSK1=" << mesh_bytes << " VAN1=" << anim_bytes << " VTX1=" << texture_bytes
               << " binary_bytes=" << mesh_bytes + anim_bytes + texture_bytes
               << "\nverified=3 poses per clip per mesh, max local translation L1=" << max_quantization
               << ", max source vs VAN1 vertex L1=" << max_vertex_error
               << ", max CPU vs portable NEON L1=" << max_delta << '\n';
        std::ofstream file;
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file.open(dst / "report.txt");
        file << report.str();
        file.close();
        std::puts(report.str().c_str());
    }
};
}  // namespace

int main(int argc, char** argv) try {
    if (argc != 3) {
        std::fprintf(stderr, "usage: me_cook_characters <data root> <output directory>\n");
        return 2;
    }
    MeRuntime runtime;
    auto log = [](const std::string& s) { std::puts(s.c_str()); };
    if (!runtime.boot(argv[1], "INT", log, MeRuntime::Use::OfflineCook)) return 1;
    Actor faith{"faith", {{"faith-upper.vsk"}, {"faith-lower.vsk"}}};
    Actor celeste{"celeste", {{"celeste.vsk"}}};
    discover(runtime.linker, faith, celeste);
    Cook cook(runtime.linker, fs::path(argv[1]) / "game/TdGame/CookedPC", argv[2]);
    cook.actor(faith);
    cook.actor(celeste);
    cook.finish();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_cook_characters: %s\n", e.what());
    return 1;
}
