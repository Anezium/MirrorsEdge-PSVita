// Host tool: the level's skeletal actors (the orphanage children and every
// other SkeletalMeshActor the Vita does not draw), their components, meshes,
// materials, AnimTrees and AnimSets, and the converter that writes their
// meshes and animations as the same VSK1/VAN1 files `amr_skel` writes for
// Alice (`docs/SKELETAL.md`).
//
//   amr_npc --packages DIR --levels Pkg... [--tfc DIR] [--out DIR] [--convert]
//           [--combat] [--no-textures] [--find Substr]
//
// Census mode links the base packages and every level package, instantiates
// them and prints one block per skeletal actor. `--convert` also writes
// `amr-data/vita-npc/` (game data, never in git): one .vsk per unique mesh, a
// .van per actor animation, the .vtex its materials name, and npc.manifest.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/anim.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/material.h"
#include "core/mesh.h"
#include "core/package.h"
#include "core/props.h"
#include "core/skelmesh.h"
#include "core/texture.h"
#include "host/vsk_write.h"

using namespace amr;

namespace {

const char* kBasePackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                               "AliceGame"};

struct Options {
    std::string packages = "../amr-data/packages";
    std::string tfc = "../mac-run/game/AliceGame/CookedXenon";
    std::string out = "../amr-data/vita-npc";
    std::vector<std::string> levels;
    std::vector<std::string> finds;
    std::vector<std::string> dumps;
    bool convert = false;
    bool combat = false;
    bool list_classes = false;
    bool textures = true;
    int cap = 512;
};

bool file_exists(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool class_is(const Object* o, const char* name) {
    if (!o || !o->cls) return false;
    const Name want = names().make(name);
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->name == want) return true;
    return false;
}

bool class_starts(const Object* o, const char* prefix) {
    if (!o || !o->cls) return false;
    const std::string n = names().str(o->cls->name);
    return n.rfind(prefix, 0) == 0;
}

// Shipping shader caches sometimes strip the material expression objects.
// In that case accept a single conventionally named diffuse from the same
// cooked group. Never guess among multiple candidates, use a normal/specular
// texture, or reach into an unrelated package.
Object* group_diffuse(const Linker& lk, const Object* material) {
    if (!material || !material->outer) return nullptr;
    Object* diffuse = nullptr;
    for (Object* o : lk.objects()) {
        if (!o || !o->package || o->outer != material->outer || !class_is(o, "Texture2D"))
            continue;
        std::string name = names().str(o->name);
        for (char& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        const auto ends = [&](const char* suffix) {
            const size_t n = std::strlen(suffix);
            return name.size() > n && name.compare(name.size() - n, n, suffix) == 0;
        };
        if (!ends("_dm") && !ends("_dma")) continue;
        if (diffuse && diffuse->name != o->name) return nullptr;
        diffuse = o;
    }
    return diffuse;
}

Property* find_prop(Object* o, const char* name) {
    if (!o || !o->cls) return nullptr;
    return o->cls->find_prop(names().make(name));
}

bool prop_bool(Object* o, const char* name, bool def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Bool || !o->props) return def;
    return bool_get(p, o->props + p->offset);
}

float prop_float(Object* o, const char* name, float def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return def;
    float v;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

int32_t prop_int(Object* o, const char* name, int32_t def) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return def;
    if (p->pk == PropKind::Int) {
        int32_t v;
        std::memcpy(&v, o->props + p->offset, 4);
        return v;
    }
    if (p->pk == PropKind::Byte) return int32_t(o->props[p->offset]);
    return def;
}

Name prop_name(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Name || !o->props) return Name{};
    Name n;
    std::memcpy(&n, o->props + p->offset, sizeof n);
    return n;
}

Object* prop_object(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return nullptr;
    if (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class)
        return nullptr;
    Object* r = nullptr;
    std::memcpy(&r, o->props + p->offset, sizeof r);
    return r;
}

ScriptArray* prop_array(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Struct || !o->props) return nullptr;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset);
}

Object* array_object(ScriptArray* a, int i) {
    if (!a || !a->data || i < 0 || i >= a->num) return nullptr;
    return reinterpret_cast<Object* const*>(a->data)[i];
}

bool struct_vec(Object* o, const char* name, float out[3]) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Struct || !o->props || p->size() < 12) return false;
    std::memcpy(out, o->props + p->offset, 12);
    return true;
}

bool struct_rot(Object* o, const char* name, int out[3]) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Struct || !o->props || p->size() < 12) return false;
    std::memcpy(out, o->props + p->offset, 12);
    return true;
}

std::string obj_path(const Object* o) { return o ? o->path() : std::string("None"); }

bool load_rigid_mesh(Linker& lk, Object* asset, SkelMesh* out, std::string* error) {
    RenderMesh mesh;
    if (!load_static_mesh(lk, asset, &mesh, error)) return false;
    if (mesh.vertices.size() > 65536) {
        *error = "static weapon exceeds VSK1's 16-bit vertex index range";
        return false;
    }
    out->name = mesh.name;
    out->bones.push_back({"Root", -1, {}});
    for (const auto& v : mesh.vertices) {
        SkelVertex rigid;
        rigid.pos = v.pos;
        rigid.normal = v.normal;
        rigid.tangent = v.tangent;
        rigid.u = v.u;
        rigid.v = v.v;
        rigid.weight[0] = 255;
        out->vertices.push_back(rigid);
    }
    out->indices.assign(mesh.indices.begin(), mesh.indices.end());
    for (const auto& section : mesh.sections) {
        const auto slot = int32_t(out->materials.size());
        out->materials.push_back(section.material);
        out->sections.push_back({section.material, slot, section.first_index, section.index_count});
    }
    out->ok = true;
    return true;
}

Object* component_asset(Object* component) {
    if (auto* mesh = prop_object(component, "SkeletalMesh")) return mesh;
    return prop_object(component, "StaticMesh");
}

// UE rotation order in the cooked level is (pitch, yaw, roll); only yaw is
// used for the NPC placement (the actors are upright).
struct ActorPose {
    float loc[3] = {0, 0, 0};
    int rot[3] = {0, 0, 0};
    float draw_scale = 1.0f;
    float scale3d[3] = {1, 1, 1};
};

ActorPose actor_pose(Object* a) {
    ActorPose p;
    struct_vec(a, "Location", p.loc);
    struct_rot(a, "Rotation", p.rot);
    p.draw_scale = prop_float(a, "DrawScale", 1.0f);
    struct_vec(a, "DrawScale3D", p.scale3d);
    return p;
}

Object* skeletal_component(Object* a) {
    Object* comp = prop_object(a, "SkeletalMeshComponent");
    if (comp) return comp;
    if (ScriptArray* comps = prop_array(a, "Components"))
        for (int i = 0; i < comps->num; ++i) {
            Object* c = array_object(comps, i);
            if (class_is(c, "SkeletalMeshComponent")) return c;
        }
    return nullptr;
}

// --- AnimTree walk ----------------------------------------------------------
struct TreeNode {
    Object* object = nullptr;
    std::string cls;
    std::string name;
    std::string seq;      // SeqName / AnimSeqName, may be empty
    bool playing = false;
    bool looping = false;
    float rate = 1.0f;
    int weight = 0;
};

struct TreeInventory {
    std::map<std::string, int> classes;
    std::vector<TreeNode> nodes;  // AnimNodeSequence-like nodes only
    int total = 0;
};

void collect_tree(Object* root, TreeInventory* inv) {
    std::vector<Object*> queue{root};
    std::unordered_set<Object*> seen;
    seen.insert(root);
    auto enqueue = [&](Object* o) {
        if (!o || seen.count(o)) return;
        seen.insert(o);
        if (class_starts(o, "AnimNode") || class_starts(o, "Skel") ||
            class_starts(o, "AliceGameAnimNode"))
            queue.push_back(o);
    };
    while (!queue.empty()) {
        Object* node = queue.back();
        queue.pop_back();
        if (node != root) {
            ++inv->total;
            const std::string cls = names().str(node->cls->name);
            inv->classes[cls] += 1;
            if (class_is(node, "AnimNodeSequence") || class_is(node, "AnimNodeSequenceBlendBase") ||
                class_is(node, "AnimNodeSequenceBlendByAim")) {
                TreeNode n;
                n.object = node;
                n.cls = cls;
                n.name = names().str(node->name);
                n.seq = names().str(prop_name(node, "SeqName"));
                if (n.seq.empty() || n.seq == "None")
                    n.seq = names().str(prop_name(node, "AnimSeqName"));
                n.playing = prop_bool(node, "bPlaying", false);
                n.looping = prop_bool(node, "bLooping", false);
                n.rate = prop_float(node, "Rate", 1.0f);
                n.weight = prop_float(node, "NodeTotalWeight", 1.0f) > 0.0f ? 1 : 0;
                inv->nodes.push_back(std::move(n));
            }
        }
        if (!node->props || !node->cls) continue;
        for (Property* p : node->cls->all_props) {
            if (!p) continue;
            const uint8_t* value = node->props + p->offset;
            if (p->pk == PropKind::Object || p->pk == PropKind::Component) {
                Object* o = nullptr;
                std::memcpy(&o, value, sizeof o);
                enqueue(o);
            } else if (p->pk == PropKind::Array) {
                Property* inner = prop_inner(p);
                auto* a = reinterpret_cast<const ScriptArray*>(value);
                if (!inner || !a || !a->data) continue;
                const int32_t stride = prop_element_stride(inner);
                if (stride <= 0) continue;
                if (inner->pk == PropKind::Object || inner->pk == PropKind::Component) {
                    for (int32_t i = 0; i < a->num; ++i) {
                        Object* o = nullptr;
                        std::memcpy(&o,
                                    static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride),
                                    sizeof o);
                        enqueue(o);
                    }
                } else if (inner->pk == PropKind::Struct) {
                    Struct* ss = prop_struct_type(inner);
                    if (!ss) continue;
                    for (int32_t i = 0; i < a->num; ++i) {
                        const uint8_t* e =
                            static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
                        for (Property* q : ss->all_props) {
                            if (!q || (q->pk != PropKind::Object && q->pk != PropKind::Component))
                                continue;
                            Object* o = nullptr;
                            std::memcpy(&o, e + q->offset, sizeof o);
                            enqueue(o);
                        }
                    }
                }
            }
        }
    }
}

// --- textures ---------------------------------------------------------------
struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

bool load_texture_image(Object* texture, TextureCacheSet& caches, int max_dim, Image* out,
                        std::string* error) {
    TextureData data;
    if (!load_texture(texture, caches, max_dim, &data, error)) return false;
    if (data.mips.empty()) {
        if (error) *error = "no mip";
        return false;
    }
    std::vector<uint8_t> rgba;
    for (const TextureMip& mip : data.mips) {
        if (!decode_texture_mip(mip, data.format, &rgba, error)) continue;
        out->w = mip.width;
        out->h = mip.height;
        out->rgba = std::move(rgba);
        return true;
    }
    return false;
}

std::string slug(const std::string& s) {
    std::string out;
    for (char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9');
        out.push_back(ok ? c : '_');
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "mesh" : out;
}


// --- property dump ----------------------------------------------------------
std::string value_text(const Property* p, const uint8_t* v) {
    char b[96];
    switch (p->pk) {
    case PropKind::Byte:
        return std::to_string(int(*v));
    case PropKind::Int: {
        int32_t i = 0;
        std::memcpy(&i, v, 4);
        return std::to_string(i);
    }
    case PropKind::Float: {
        float f = 0;
        std::memcpy(&f, v, 4);
        std::snprintf(b, sizeof b, "%.6g", double(f));
        return b;
    }
    case PropKind::Bool:
        return bool_get(p, v) ? "true" : "false";
    case PropKind::Name: {
        Name n;
        std::memcpy(&n, v, sizeof n);
        return names().str(n);
    }
    case PropKind::Object:
    case PropKind::Class:
    case PropKind::Component: {
        Object* o = nullptr;
        std::memcpy(&o, v, sizeof o);
        return o ? o->path() : "None";
    }
    case PropKind::Str:
        return "\"" + str_get(*reinterpret_cast<const ScriptArray*>(v)) + "\"";
    default:
        return "-";
    }
}

void dump_value(const char* label, const Property* p, const uint8_t* v, int indent,
                int max_elements, int depth) {
    std::string pad(size_t(indent), ' ');
    if (!p || !v) return;
    if (p->pk == PropKind::Struct) {
        std::printf("%s%s struct\n", pad.c_str(), label);
        if (Struct* st = prop_struct_type(p))
            for (Property* q : st->all_props)
                if (q)
                    dump_value(names().str(q->name).c_str(), q, v + q->offset, indent + 2,
                               max_elements, depth + 1);
        return;
    }
    if (p->pk == PropKind::Array) {
        Property* inner = prop_inner(p);
        const ScriptArray* a = reinterpret_cast<const ScriptArray*>(v);
        std::printf("%s%s array of %s [%d]\n", pad.c_str(), label,
                    inner ? prop_kind_name(inner->pk) : "?", a ? a->num : 0);
        if (!a || !a->data || !inner || depth > 3) return;
        const int32_t stride = prop_element_stride(inner);
        if (stride <= 0) return;
        const int n = std::min(a->num, max_elements);
        for (int i = 0; i < n; ++i) {
            const uint8_t* e = static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
            char idx[24];
            std::snprintf(idx, sizeof idx, "[%d]", i);
            dump_value(idx, inner, e, indent + 2, max_elements, depth + 1);
        }
        return;
    }
    std::printf("%s%s %s %s\n", pad.c_str(), label, prop_kind_name(p->pk),
                value_text(p, v).c_str());
}

void dump_props(Object* o, int max_elements) {
    std::printf("== %s (%s)\n", o->path().c_str(), o->cls ? o->cls->path().c_str() : "?");
    if (!o->props || !o->cls) {
        std::printf("  no props\n");
        return;
    }
    for (Property* p : o->cls->all_props) {
        if (!p) continue;
        dump_value(names().str(p->name).c_str(), p, o->props + p->offset, 2, max_elements, 0);
    }
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--packages") opt.packages = next();
        else if (a == "--tfc") opt.tfc = next();
        else if (a == "--out") opt.out = next();
        else if (a == "--levels") {
            std::string list = next();
            size_t at = 0;
            while (at <= list.size()) {
                const size_t comma = list.find(',', at);
                const std::string one = list.substr(at, comma == std::string::npos ? std::string::npos
                                                                                   : comma - at);
                if (!one.empty()) opt.levels.push_back(one);
                if (comma == std::string::npos) break;
                at = comma + 1;
            }
        } else if (a == "--convert") opt.convert = true;
        else if (a == "--combat") opt.combat = true;
        else if (a == "--classes") opt.list_classes = true;
        else if (a == "--no-textures") opt.textures = false;
        else if (a == "--cap") opt.cap = std::stoi(next());
        else if (a == "--find") opt.finds.push_back(next());
        else if (a == "--props") opt.dumps.push_back(next());
        else if (a.rfind("--", 0) == 0) {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        } else opt.levels.push_back(a);
    }
    if (opt.levels.empty()) {
        std::fprintf(stderr,
                     "usage: amr_npc --packages DIR --levels Pkg,... [--convert] [--combat] [--out DIR]\n");
        return 2;
    }
    if (opt.combat) opt.cap = std::clamp(opt.cap, 1, 256);

    Linker lk;
    for (const char* name : kBasePackages) {
        const std::string path = opt.packages + "/" + name + ".upk";
        if (!file_exists(path)) continue;
        std::string err;
        auto p = Package::load_file(path, Package::Mode::kWhole, &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name, err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    for (const std::string& name : opt.levels) {
        std::string err;
        auto p = Package::load_file(opt.packages + "/" + name + ".upk", Package::Mode::kWhole,
                                    &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name.c_str(), err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    lk.link();
    InstanceStats inst;
    instantiate_all(lk, &inst);

    for (const std::string& d : opt.dumps) {
        Object* o = lk.find(d);
        if (!o) {
            std::printf("props: %s not found\n", d.c_str());
            continue;
        }
        dump_props(o, 8);
    }
    for (const std::string& f : opt.finds) {
        for (Object* o : lk.objects()) {
            if (!o || !o->package) continue;
            const std::string path = o->path();
            if (path.find(f) == std::string::npos) continue;
            std::printf("find %s: %s (%s)\n", f.c_str(), path.c_str(),
                        o->cls ? o->cls->path().c_str() : "?");
        }
    }

    // Placed actors of the level set, with a skeletal mesh component.
    struct SkeletalActor {
        Object* actor = nullptr;
        Object* component = nullptr;
        Object* mesh = nullptr;
    };
    std::vector<SkeletalActor> actors;
    for (Object* o : lk.objects()) {
        if (opt.combat || !o || !o->package || !o->props || !o->cls) continue;
        if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
        if (!class_is(o, "Actor")) continue;
        Object* comp = skeletal_component(o);
        if (!comp) continue;
        SkeletalActor a;
        a.actor = o;
        a.component = comp;
        a.mesh = prop_object(comp, "SkeletalMesh");
        actors.push_back(a);
    }
    std::printf("skeletal actors: %zu\n", actors.size());
    if (opt.list_classes) {
        std::map<std::string, int> counts;
        for (Object* o : lk.objects()) {
            if (!o || !o->cls || !o->props) continue;
            if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
            if (!class_is(o, "Actor")) continue;
            ++counts[o->cls->path()];
        }
        for (const auto& kv : counts) std::printf("  class %-54s %d\n", kv.first.c_str(), kv.second);
    }

    std::unordered_map<Object*, MaterialInfo> material_cache;
    TextureCacheSet caches(opt.tfc);

    std::unordered_map<Object*, SkelMesh> mesh_cache;
    std::unordered_map<Object*, std::vector<MaterialInfo>> mesh_materials;
    std::unordered_map<Object*, std::string> mesh_file;
    std::set<std::string> written_textures;
    std::set<std::string> written_anims;
    std::vector<std::string> manifest;
    size_t total_vertices = 0, total_triangles = 0, total_bones = 0;
    size_t bytes_vertices = 0, bytes_indices = 0, bytes_textures = 0, bytes_anims = 0;

    auto material_info = [&](Object* m) -> MaterialInfo {
        if (!m) return MaterialInfo{};
        auto it = material_cache.find(m);
        if (it == material_cache.end())
            it = material_cache.emplace(m, resolve_material(lk, m)).first;
        return it->second;
    };

    // --- Matinee animation groups ---------------------------------------
    // The MAT actors' component AnimSets arrays are empty in the cook: the
    // level's Kismet Matinee supplies the AnimSets and the sequence through a
    // SeqAct_Interp -> InterpData -> InterpGroup -> InterpTrackAnimControl
    // chain. Each track keys sequence names over time; the last key is the
    // steady state the room settles in. The group is named by gender ("Boy",
    // "Girl", "Drawing_girl", "Boy2").
    struct AnimKey {
        float start = 0.0f;
        std::string seq;
        float rate = 1.0f;
        bool reverse = false;
    };
    struct MatineeGroup {
        std::string path;
        std::string name;
        int idata = 0;
        int gidx = 0;
        std::vector<AnimKey> keys;
        std::string steady() const {
            const AnimKey* best = nullptr;
            for (const AnimKey& k : keys)
                if (!best || k.start > best->start) best = &k;
            return best ? best->seq : std::string();
        }
        const AnimKey* steady_key() const {
            const AnimKey* best = nullptr;
            for (const AnimKey& k : keys)
                if (!best || k.start > best->start) best = &k;
            return best;
        }
    };
    auto trailing_index = [](const std::string& path, const char* prefix) -> int {
        const std::string p(prefix);
        int value = -1;
        size_t at = 0;
        while ((at = path.find(p, at)) != std::string::npos) {
            size_t i = at + p.size();
            int n = 0;
            bool any = false;
            while (i < path.size() && path[i] >= '0' && path[i] <= '9') {
                n = n * 10 + (path[i] - '0');
                any = true;
                ++i;
            }
            if (any) value = n;
            at = i;
        }
        return value;
    };
    auto key_field = [&](Struct* st, const char* field) -> Property* {
        const Name want = names().make(field);
        for (Property* q : st->all_props)
            if (q && q->name == want) return q;
        return nullptr;
    };

    std::vector<MatineeGroup> groups;
    for (Object* o : lk.objects()) {
        if (!o || !o->props || !class_is(o, "InterpTrackAnimControl")) continue;
        Object* group = o->outer;
        if (!group || !class_is(group, "InterpGroup")) continue;
        Property* seqs = find_prop(o, "AnimSeqs");
        if (!seqs || seqs->pk != PropKind::Array) continue;
        Property* inner = prop_inner(seqs);
        Struct* st = inner ? prop_struct_type(inner) : nullptr;
        if (!st) continue;
        const ScriptArray* a = reinterpret_cast<const ScriptArray*>(o->props + seqs->offset);
        if (!a || !a->data || a->num <= 0) continue;
        const int32_t stride = prop_element_stride(inner);
        if (stride <= 0) continue;
        Property* f_start = key_field(st, "StartTime");
        Property* f_name = key_field(st, "AnimSeqName");
        Property* f_rate = key_field(st, "AnimPlayRate");
        Property* f_rev = key_field(st, "bReverse");
        if (!f_name) continue;
        MatineeGroup g;
        g.path = group->path();
        g.name = names().str(prop_name(group, "GroupName"));
        g.idata = trailing_index(g.path, "InterpData_");
        g.gidx = trailing_index(g.path, "InterpGroup_");
        for (int i = 0; i < a->num; ++i) {
            const uint8_t* e = static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
            AnimKey k;
            if (f_start) std::memcpy(&k.start, e + f_start->offset, 4);
            if (f_rate) std::memcpy(&k.rate, e + f_rate->offset, 4);
            if (f_rev) k.reverse = bool_get(f_rev, e + f_rev->offset);
            k.seq = value_text(f_name, e + f_name->offset);
            g.keys.push_back(std::move(k));
        }
        groups.push_back(std::move(g));
    }
    std::sort(groups.begin(), groups.end(), [](const MatineeGroup& a, const MatineeGroup& b) {
        if (a.idata != b.idata) return a.idata < b.idata;
        return a.gidx < b.gidx;
    });
    for (const MatineeGroup& g : groups) {
        std::printf("matinee group %s (%s): %zu keys, steady %s\n", g.path.c_str(),
                    g.name.c_str(), g.keys.size(), g.steady().c_str());
        for (const AnimKey& k : g.keys)
            std::printf("    key t %.2f %-30s rate %.2f%s\n", double(k.start), k.seq.c_str(),
                        double(k.rate), k.reverse ? " reverse" : "");
    }

    // Every AnimSet cooked into the level packages, indexed by sequence name.
    std::unordered_map<std::string, std::pair<Object*, AnimSet>> anim_sets;
    for (Object* o : lk.objects()) {
        if (!o || !o->props || (o->flags & RF_ClassDefaultObject)) continue;
        if (!class_is(o, "AnimSet")) continue;
        AnimSet set;
        std::string err;
        if (!load_anim_set(lk, o, &set, &err)) {
            std::printf("animset %s: %s\n", o->path().c_str(), err.c_str());
            continue;
        }
        for (const AnimSequence& q : set.sequences)
            anim_sets.emplace(q.name, std::make_pair(o, set));
        if (opt.list_classes) {
            std::printf("animset %s: %zu tracks, %zu sequences\n", o->path().c_str(),
                        set.bone_names.size(), set.sequences.size());
            for (const AnimSequence& q : set.sequences)
                std::printf("  %-34s %4d frames %6.3f s rate %.1f additive %d\n",
                            q.name.c_str(), q.num_frames, double(q.length), double(q.rate()),
                            q.additive ? 1 : 0);
        }
    }

    auto mesh_vertex_bounds = [](const SkelMesh& mesh, float lo[3], float hi[3]) {
        for (int k = 0; k < 3; ++k) {
            lo[k] = 1e30f;
            hi[k] = -1e30f;
        }
        for (const SkelVertex& v : mesh.vertices) {
            const float p[3] = {v.pos.x, v.pos.y, v.pos.z};
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], p[k]);
                hi[k] = std::max(hi[k], p[k]);
            }
        }
    };

    auto ensure_mesh = [&](Object* mesh_obj) -> bool {
        if (!mesh_obj) return false;
        auto cached = mesh_cache.find(mesh_obj);
        if (cached != mesh_cache.end()) return !cached->second.vertices.empty();
        SkelMesh mesh;
        std::string err;
        const bool ok = class_is(mesh_obj, "StaticMesh") ? load_rigid_mesh(lk, mesh_obj, &mesh, &err)
                                                       : load_skeletal_mesh(lk, mesh_obj, &mesh, &err);
        if (!ok || mesh.vertices.empty() || mesh.indices.empty()) {
            std::printf("  mesh decode failed: %s\n", err.c_str());
            mesh_cache.emplace(mesh_obj, std::move(mesh));
            return false;
        }
        size_t tris = 0;
        for (const SkelSection& s : mesh.sections) tris += s.index_count / 3;
        float lo[3], hi[3];
        mesh_vertex_bounds(mesh, lo, hi);
        std::printf("  mesh %s: %zu bones, %zu vertices, %zu indices (%zu triangles), "
                    "%zu sections, %zu materials, bounds (%.1f %.1f %.1f) +- "
                    "(%.1f %.1f %.1f), vertex z %.1f..%.1f, y %.1f..%.1f\n",
                    mesh.name.c_str(), mesh.bones.size(), mesh.vertices.size(),
                    mesh.indices.size(), tris, mesh.sections.size(), mesh.materials.size(),
                    double(mesh.bounds_origin.x), double(mesh.bounds_origin.y),
                    double(mesh.bounds_origin.z), double(mesh.bounds_extent.x),
                    double(mesh.bounds_extent.y), double(mesh.bounds_extent.z), double(lo[2]),
                    double(hi[2]), double(lo[1]), double(hi[1]));
        std::vector<MaterialInfo> mats;
        for (Object* m : mesh.materials) {
            MaterialInfo info = material_info(m);
            if (opt.combat && !info.texture) {
                if (auto* texture = group_diffuse(lk, m)) {
                    info.texture = texture;
                    info.rule = "unique diffuse in material group";
                    info.unresolved = false;
                }
            }
            if (opt.combat && info.texture)
                info.texture_name = "combat_" + slug(info.texture->path());
            mats.push_back(info);
            std::printf("    material %s -> %s (%s, %s, two-sided %d)\n", info.name.c_str(),
                        info.texture_name.empty() ? "no texture" : info.texture_name.c_str(),
                        info.rule.c_str(), material_blend_name(info.blend),
                        info.two_sided ? 1 : 0);
        }
        total_vertices += mesh.vertices.size();
        total_triangles += tris;
        total_bones += mesh.bones.size();
        mesh_materials[mesh_obj] = mats;
        mesh_cache.emplace(mesh_obj, std::move(mesh));

        if (opt.convert) {
            SkelMesh& stored = mesh_cache[mesh_obj];
            std::vector<VitaMeshMaterial> table;
            for (const MaterialInfo& info : mats) {
                VitaMeshMaterial v;
                v.name = info.name;
                v.texture = info.texture_name;
                v.two_sided = info.two_sided;
                v.masked = info.blend == MaterialBlend::Masked;
                v.translucent = info.blend == MaterialBlend::Translucent;
                table.push_back(std::move(v));
            }
            std::error_code ec;
            std::filesystem::create_directories(opt.out, ec);
            const std::string file = slug(opt.combat ? mesh_obj->path() : stored.name) + ".vsk";
            const std::string path = opt.out + "/" + file;
            std::string werr;
            if (write_vita_mesh(stored, table, path, &werr)) {
                mesh_file[mesh_obj] = file;
                bytes_vertices += stored.vertices.size() * 24;
                bytes_indices += stored.indices.size() * 2;
            } else {
                std::printf("  write %s: %s\n", path.c_str(), werr.c_str());
            }
            // Diffuse textures the mesh's materials name.
            if (opt.textures) {
                std::filesystem::create_directories(opt.out + "/textures", ec);
                for (const MaterialInfo& info : mats) {
                    if (!info.texture || info.texture_name.empty()) continue;
                    if (!written_textures.insert(info.texture_name).second) continue;
                    TextureData tex;
                    std::string terr;
                    if (!load_texture(info.texture, caches, opt.cap, &tex, &terr)) {
                        std::printf("  texture %s: %s\n", info.texture_name.c_str(),
                                    terr.c_str());
                        continue;
                    }
                    const std::string tpath =
                        opt.out + "/textures/" + info.texture_name + ".vtex";
                    if (!write_vita_texture(tex, tpath, &terr))
                        std::printf("  write %s: %s\n", tpath.c_str(), terr.c_str());
                    else {
                        VitaTextureChain chain;
                        if (!scan_vita_texture_chain(tpath, &chain, &terr)) continue;
                        bytes_textures += chain.payload_bytes;
                        std::printf("  texture %s %dx%d %s -> %s (%llu B, %zu mips)\n",
                                    info.texture_name.c_str(), chain.levels.front().width,
                                    chain.levels.front().height,
                                    texture_format_name(tex.format), tpath.c_str(),
                                    (unsigned long long)chain.payload_bytes, chain.levels.size());
                    }
                }
            }
        }
        return true;
    };

    // Export templates from the actual cooked pawn/weapon references, not from
    // spawn instance names. World packages can contain copies of the same
    // asset, so deduplicate by canonical UE path and sort the output.
    bool combat_failed = false;
    if (opt.combat) {
        std::map<std::pair<std::string, bool>, Object*> templates;
        auto add = [&](Object* mesh, bool weapon, Object* source) {
            if (!mesh || !mesh->package) return;
            if (!class_is(mesh, "SkeletalMesh") && !(weapon && class_is(mesh, "StaticMesh"))) return;
            if (!templates.emplace(std::make_pair(mesh->path(), weapon), mesh).second) return;
            std::printf("  %s template %s via %s\n", weapon ? "weapon" : "pawn",
                        mesh->path().c_str(), source->path().c_str());
        };
        for (Object* o : lk.objects()) {
            if (!o || !o->package || !o->props || !o->cls) continue;
            if (class_is(o, "AliceGameWeapon")) {
                add(component_asset(prop_object(o, "Mesh")), true, o);
                // Weapon upgrades replace Mesh.SkeletalMesh at runtime.
                const Property* levels = find_prop(o, "WeaponLevelData");
                const Property* element = levels && levels->pk == PropKind::Array ? prop_inner(levels) : nullptr;
                const Struct* type = element ? prop_struct_type(element) : nullptr;
                const Property* asset = type ? type->find_prop(names().make("WLDP_SkeletalMesh")) : nullptr;
                if (!asset || asset->pk != PropKind::Object) continue;
                const auto& array = *reinterpret_cast<const ScriptArray*>(o->props + levels->offset);
                const auto* data = static_cast<const uint8_t*>(array.data);
                if (!data) continue;
                for (int i = 0; i < array.num; ++i) {
                    Object* mesh = nullptr;
                    std::memcpy(&mesh, data + size_t(i) * prop_element_stride(element) + asset->offset, sizeof mesh);
                    add(mesh, true, o);
                }
            } else if (!(o->flags & RF_ClassDefaultObject) && class_is(o, "Pawn") &&
                       !class_is(o, "AlicePawn")) {
                Object* component = prop_object(o, "Mesh");
                if (!component) component = skeletal_component(o);
                add(prop_object(component, "SkeletalMesh"), false, o);
            }
        }
        for (const auto& [key, asset] : templates) {
            if (!ensure_mesh(asset) || (opt.convert && !mesh_file.count(asset))) {
                combat_failed = true;
                continue;
            }
            if (!opt.convert) continue;
            const auto& mesh = mesh_cache.at(asset);
            manifest.push_back(std::string(key.second ? "weapon|" : "mesh|") + mesh_file.at(asset) +
                               "|" + key.first + "|" + std::to_string(mesh.rot_origin[0]) +
                               "|" + std::to_string(mesh.rot_origin[1]) + "|" +
                               std::to_string(mesh.rot_origin[2]));
        }
        if (templates.empty()) combat_failed = true;
    }

    // --- grid the actors and pick their Matinee group --------------------
    std::vector<size_t> order(actors.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return actors[a].actor->path() < actors[b].actor->path();
    });
    auto is_girl = [](const std::string& name) {
        std::string lower;
        for (char c : name) lower.push_back(char(std::tolower(int(c))));
        return lower.find("girl") != std::string::npos;
    };
    std::vector<size_t> boys_actors, girls_actors, boys_groups, girls_groups;
    for (size_t k : order) {
        Object* mesh_obj = actors[k].mesh;
        const Name n = mesh_obj ? mesh_obj->name : Name{};
        (is_girl(names().str(n)) ? girls_actors : boys_actors).push_back(k);
    }
    for (size_t g = 0; g < groups.size(); ++g)
        (is_girl(groups[g].name) ? girls_groups : boys_groups).push_back(g);
    std::vector<int> actor_group(actors.size(), -1);
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<size_t>& as = pass ? girls_actors : boys_actors;
        const std::vector<size_t>& gs = pass ? girls_groups : boys_groups;
        const size_t n = std::min(as.size(), gs.size());
        for (size_t i = 0; i < n; ++i) actor_group[as[i]] = int(gs[i]);
        if (as.size() != gs.size())
            std::printf("binding %s: %zu actors, %zu matinee groups (paired %zu by name order)\n",
                        pass ? "girls" : "boys", as.size(), gs.size(), n);
    }

    size_t instance_index = 0;
    for (size_t k : order) {
        const SkeletalActor& a = actors[k];
        const ActorPose pose = actor_pose(a.actor);
        std::printf("actor %s (%s)\n", a.actor->path().c_str(),
                    a.actor->cls ? a.actor->cls->path().c_str() : "?");
        std::printf("  component %s\n", obj_path(a.component).c_str());
        std::printf("  mesh %s\n", obj_path(a.mesh).c_str());
        std::printf("  location (%.2f %.2f %.2f) yaw %d DrawScale %.3f DrawScale3D "
                    "(%.2f %.2f %.2f) bHidden %d bHiddenGame %d\n",
                    double(pose.loc[0]), double(pose.loc[1]), double(pose.loc[2]), pose.rot[1],
                    double(pose.draw_scale), double(pose.scale3d[0]), double(pose.scale3d[1]),
                    double(pose.scale3d[2]), prop_bool(a.actor, "bHidden", false) ? 1 : 0,
                    prop_bool(a.actor, "bHiddenGame", false) ? 1 : 0);
        const bool ok = ensure_mesh(a.mesh);
        // AnimTree inventory (the level's tree names no sequence: Matinee does).
        if (Object* tree = prop_object(a.component, "AnimTreeTemplate")) {
            TreeInventory inv;
            collect_tree(tree, &inv);
            std::printf("  AnimTree %s: %d nodes", tree->path().c_str(), inv.total);
            for (const auto& kv : inv.classes)
                std::printf(", %s %d", kv.first.c_str(), kv.second);
            std::printf("\n");
        }
        std::string van;
        float phase = 0.0f, rate = 1.0f;
        const int g = actor_group[k];
        if (g >= 0) {
            const MatineeGroup& group = groups[size_t(g)];
            const std::string seq = group.steady();
            const AnimKey* key = group.steady_key();
            std::printf("  matinee %s (%s) steady sequence %s\n", group.path.c_str(),
                        group.name.c_str(), seq.c_str());
            auto it = anim_sets.find(seq);
            if (it == anim_sets.end()) {
                std::printf("  sequence %s not found in the level's AnimSets\n", seq.c_str());
            } else if (ok && opt.convert) {
                auto mf = mesh_file.find(a.mesh);
                if (mf != mesh_file.end()) {
                    const AnimSequence* found = nullptr;
                    for (const AnimSequence& q : it->second.second.sequences)
                        if (q.name == seq) found = &q;
                    if (found) {
                        van = slug(mesh_cache[a.mesh].name) + "_" + slug(seq) + ".van";
                        if (written_anims.insert(van).second) {
                            std::string aerr;
                            const std::string apath = opt.out + "/" + van;
                            if (write_vita_anim(mesh_cache[a.mesh], it->second.second, *found,
                                                apath, &aerr)) {
                                std::ifstream in(apath, std::ios::binary | std::ios::ate);
                                if (in) bytes_anims += size_t(in.tellg());
                            } else {
                                std::printf("  write %s: %s\n", apath.c_str(), aerr.c_str());
                                van.clear();
                            }
                        }
                        rate = key && key->rate > 0.01f ? key->rate : 1.0f;
                    } else {
                        std::printf("  sequence %s missing from %s\n", seq.c_str(),
                                    it->second.first->path().c_str());
                    }
                }
            }
        } else {
            std::printf("  no matinee group bound: bind pose only\n");
        }
        // Deterministic phase per actor so identical clips do not march in step.
        phase = std::fmod(0.29f * float(instance_index + 1) + 0.13f, 1.0f);
        if (opt.convert) {
            auto mf = mesh_file.find(a.mesh);
            if (mf != mesh_file.end()) {
                char line[640];
                std::snprintf(line, sizeof line,
                              "npc|%s|%s|%.3f|%.3f|%.3f|%.3f|%.3f|%.3f|%d|%s|%s",
                              mf->second.c_str(), van.empty() ? "-" : van.c_str(), double(phase),
                              double(rate), double(pose.draw_scale), double(pose.loc[0]),
                              double(pose.loc[1]), double(pose.loc[2]), pose.rot[1],
                              a.actor->path().c_str(), obj_path(a.mesh).c_str());
                manifest.push_back(line);
                std::printf("  manifest %s\n", line);
            }
        }
        ++instance_index;
    }

    std::printf("totals: %zu unique meshes, %zu vertices, %zu triangles, %zu bones\n",
                mesh_cache.size(), total_vertices, total_triangles, total_bones);
    if (opt.convert) {
        std::printf("converted: %zu meshes, %zu animations, %zu textures; %zu B vertices, "
                    "%zu B indices, %zu B textures, %zu B animations\n",
                    mesh_file.size(), written_anims.size(), written_textures.size(),
                    bytes_vertices, bytes_indices, bytes_textures, bytes_anims);
        std::error_code ec;
        std::filesystem::create_directories(opt.out, ec);
        const std::string path = opt.out + "/npc.manifest";
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) {
            std::fprintf(stderr, "cannot write %s\n", path.c_str());
            return 1;
        }
        std::fprintf(f, "# amr npc manifest 1\n");
        std::fprintf(f, "# npc|vsk|van|phase|rate|scale|x|y|z|yaw|actor|mesh\n");
        if (opt.combat) std::fprintf(f, "# mesh/weapon|vsk|mesh|pitch|yaw|roll\n");
        for (const std::string& line : manifest) std::fprintf(f, "%s\n", line.c_str());
        std::fclose(f);
        std::printf("manifest %s: %zu %s\n", path.c_str(), manifest.size(),
                    opt.combat ? "combat templates" : "actors");
    }
    return combat_failed ? 1 : 0;
}
