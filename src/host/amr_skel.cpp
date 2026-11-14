// Host tool: decodes Alice's skeletal mesh and the animations the first-level
// pawn uses, checks them against the cooked counts, exports skinned OBJ/PNG
// previews and writes the Vita-ready skeleton, vertex and animation files.
//
//   amr_skel [--packages DIR] [--preview DIR] [--vita DIR] [--textures DIR]
//            [--tfc DIR] [--views N] [--width N] [--height N] [--no-export]
//            [--mesh Path]
//
// See docs/SKELETAL.md for the file layouts and the inventory.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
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

using namespace amr;

namespace {

const char* kBasePackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                               "AliceGame"};
const char* kPawnComponent = "AliceGame.Default__AlicePawn.AlicePawnSkeletalMeshComponent";

struct Options {
    std::string packages = "../amr-data/packages";
    std::string preview = "../amr-data/skel-preview";
    std::string vita = "../amr-data/vita-skel";
    std::string textures = "../amr-data/vita-textures";
    std::string tfc = "../mac-run/game/AliceGame/CookedXenon";
    int views = 2;
    int width = 620;
    int height = 820;
    bool export_files = true;
    std::string mesh_path;
    std::string obj_path;      // render one amr_world pose instead of the previews
    std::string render_dir;
    std::string render_name = "world";
};

bool file_exists(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

std::string sanitize(const std::string& s) {
    std::string r;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '/' || c == '\\')
            r.push_back('_');
        else
            r.push_back(c);
    }
    return r;
}

Property* find_prop(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}
bool prop_bool(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}
int32_t prop_int(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return 0;
    if (p->pk == PropKind::Int) {
        int32_t v;
        std::memcpy(&v, o->props + p->offset, 4);
        return v;
    }
    if (p->pk == PropKind::Byte) return int32_t(*(o->props + p->offset));
    return 0;
}
float prop_float(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return 0.0f;
    float v;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
Object* prop_object(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return nullptr;
    if (p->pk != PropKind::Object && p->pk != PropKind::Component) return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
ScriptArray* prop_array(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Array || !o->props) return nullptr;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset);
}
Object* array_object(ScriptArray* a, int i) {
    if (!a || i < 0 || i >= a->num || !a->data) return nullptr;
    Object* o = nullptr;
    std::memcpy(&o, static_cast<uint8_t*>(a->data) + size_t(i) * 8, sizeof o);
    return o;
}
bool class_is(Object* o, const char* name) {
    if (!o || !o->cls) return false;
    const Name want = names().make(name);
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->name == want) return true;
    return false;
}
bool class_starts(Object* o, const char* prefix) {
    if (!o || !o->cls) return false;
    std::string n = names().str(o->cls->name);
    return n.compare(0, std::strlen(prefix), prefix) == 0;
}

struct Bounds {
    Vec3 min{1e30f, 1e30f, 1e30f};
    Vec3 max{-1e30f, -1e30f, -1e30f};
    void add(const Vec3& p) {
        min.x = std::min(min.x, p.x);
        min.y = std::min(min.y, p.y);
        min.z = std::min(min.z, p.z);
        max.x = std::max(max.x, p.x);
        max.y = std::max(max.y, p.y);
        max.z = std::max(max.z, p.z);
    }
    Vec3 center() const {
        return Vec3{(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f, (min.z + max.z) * 0.5f};
    }
    Vec3 size() const { return Vec3{max.x - min.x, max.y - min.y, max.z - min.z}; }
};

// --- textures ---------------------------------------------------------------
struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

struct MaterialView {
    Object* object = nullptr;
    MaterialInfo info;
    int image = -1;
    bool translucent = false;
    bool masked = false;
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

// --- PNG writer (same container as amr_meshes) ------------------------------
uint32_t crc32(const uint8_t* data, size_t n) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return crc ^ 0xFFFFFFFFu;
}
void put_be32(std::vector<uint8_t>* v, uint32_t x) {
    v->push_back(uint8_t(x >> 24));
    v->push_back(uint8_t(x >> 16));
    v->push_back(uint8_t(x >> 8));
    v->push_back(uint8_t(x));
}
void png_chunk(std::vector<uint8_t>* out, const char* type, const std::vector<uint8_t>& data) {
    put_be32(out, uint32_t(data.size()));
    const size_t start = out->size();
    out->insert(out->end(), type, type + 4);
    out->insert(out->end(), data.begin(), data.end());
    put_be32(out, crc32(out->data() + start, out->size() - start));
}
bool write_png(const std::string& path, const uint8_t* rgba, int width, int height) {
    if (width <= 0 || height <= 0 || !rgba) return false;
    std::vector<uint8_t> raw;
    raw.reserve(size_t(height) * (1 + size_t(width) * 4));
    for (int y = 0; y < height; ++y) {
        raw.push_back(0);
        const uint8_t* row = rgba + size_t(y) * size_t(width) * 4;
        raw.insert(raw.end(), row, row + size_t(width) * 4);
    }
    std::vector<uint8_t> zlib;
    zlib.push_back(0x78);
    zlib.push_back(0x01);
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t n = std::min<size_t>(65535, raw.size() - pos);
        const bool last = pos + n == raw.size();
        zlib.push_back(last ? 1 : 0);
        zlib.push_back(uint8_t(n & 0xFF));
        zlib.push_back(uint8_t(n >> 8));
        zlib.push_back(uint8_t((~n) & 0xFF));
        zlib.push_back(uint8_t((~n) >> 8));
        zlib.insert(zlib.end(), raw.begin() + pos, raw.begin() + pos + n);
        pos += n;
    }
    uint32_t a = 1, b = 0;
    for (uint8_t c : raw) {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    const uint32_t adler = (b << 16) | a;
    zlib.push_back(uint8_t(adler >> 24));
    zlib.push_back(uint8_t(adler >> 16));
    zlib.push_back(uint8_t(adler >> 8));
    zlib.push_back(uint8_t(adler));
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    png_chunk(&out, "IHDR", {uint8_t(width >> 24), uint8_t(width >> 16), uint8_t(width >> 8),
                             uint8_t(width), uint8_t(height >> 24), uint8_t(height >> 16),
                             uint8_t(height >> 8), uint8_t(height), 8, 6, 0, 0, 0});
    png_chunk(&out, "IDAT", zlib);
    png_chunk(&out, "IEND", {});
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

// --- poses ------------------------------------------------------------------
struct Pose {
    std::string name;
    std::vector<SkelVertex> vertices;
    Bounds bounds;
};

void skin_mesh(const SkelMesh& mesh, const std::vector<BoneXform>* local, Pose* pose) {
    std::vector<BoneXform> bind;
    skel_bind_world(mesh, &bind);
    std::vector<BoneXform> world;
    if (local) {
        // Compose the local pose down the skeleton. The bind-pose branch uses
        // the already composed ref world transforms.
        world.assign(mesh.bones.size(), BoneXform{});
        for (size_t i = 0; i < mesh.bones.size(); ++i) {
            const BoneXform& l = (*local)[i];
            if (mesh.bones[i].parent >= 0 && size_t(mesh.bones[i].parent) < i)
                world[i] = xform_mul(world[size_t(mesh.bones[i].parent)], l);
            else
                world[i] = l;
        }
    }
    std::vector<Mat4> skin;
    skin.reserve(mesh.bones.size());
    for (size_t i = 0; i < mesh.bones.size(); ++i) {
        const BoneXform& pose_x = local ? world[i] : bind[i];
        skin.push_back(mat4_mul(mat4_from_xform(pose_x), mat4_rigid_inverse(mat4_from_xform(bind[i]))));
    }
    pose->vertices.resize(mesh.vertices.size());
    pose->bounds = Bounds{};
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        SkelVertex& v = pose->vertices[i];
        skin_vertex(mesh.vertices[i], skin, &v.pos, &v.normal);
        v.u = mesh.vertices[i].u;
        v.v = mesh.vertices[i].v;
        pose->bounds.add(v.pos);
    }
}

// Builds per-bone local transforms from an animation; bones without a track
// keep their bind local transform.
bool pose_from_animation(const SkelMesh& mesh, const AnimSet& set, const AnimSequence& sequence,
                         float time, Pose* pose, std::string* error) {
    if (!sequence.ok) {
        if (error) *error = sequence.error;
        return false;
    }
    std::vector<BoneXform> local(mesh.bones.size(), BoneXform{});
    for (size_t i = 0; i < mesh.bones.size(); ++i) local[i] = mesh.bones[i].ref;
    size_t matched = 0;
    for (size_t i = 0; i < set.bone_names.size() && i < sequence.tracks.size(); ++i) {
        // The three Alice sets hold the mesh's 104 names in skeleton order; the
        // fallback lookup by name keeps this correct for other sets.
        int bone = -1;
        if (i < mesh.bones.size() && mesh.bones[i].name == set.bone_names[i]) bone = int(i);
        if (bone < 0) {
            for (size_t b = 0; b < mesh.bones.size(); ++b)
                if (mesh.bones[b].name == set.bone_names[i]) { bone = int(b); break; }
        }
        if (bone < 0) continue;
        const AnimTrack& track = sequence.tracks[i];
        if (track.pos.empty() && track.rot.empty()) continue;
        BoneXform x = local[size_t(bone)];
        sample_track(track, time, sequence.length, false, &x.pos, &x.rot);
        local[size_t(bone)] = x;
        ++matched;
    }
    if (!matched) {
        if (error) *error = "no track matched a mesh bone";
        return false;
    }
    skin_mesh(mesh, &local, pose);
    return true;
}

// --- OBJ/MTL ----------------------------------------------------------------
bool export_obj(const Pose& pose, const SkelMesh& mesh,
                const std::vector<MaterialView>& materials, const std::string& dir,
                const std::string& base, int* textures_written, std::string* error) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::create_directories(dir + "/textures", ec);
    const std::string obj = dir + "/" + base + ".obj";
    const std::string mtl = dir + "/" + base + ".mtl";
    std::FILE* f = std::fopen(obj.c_str(), "wb");
    if (!f) {
        if (error) *error = "cannot write " + obj;
        return false;
    }
    std::fprintf(f, "# amr_skel %s, UE units (Z up)\n", base.c_str());
    std::fprintf(f, "mtllib %s.mtl\n", base.c_str());
    for (const SkelVertex& v : pose.vertices)
        std::fprintf(f, "v %.5f %.5f %.5f\n", double(v.pos.x), double(v.pos.y), double(v.pos.z));
    for (const SkelVertex& v : pose.vertices)
        std::fprintf(f, "vt %.6f %.6f\n", double(v.u), double(1.0f - v.v));
    for (const SkelVertex& v : pose.vertices)
        std::fprintf(f, "vn %.5f %.5f %.5f\n", double(v.normal.x), double(v.normal.y),
                     double(v.normal.z));
    for (size_t s = 0; s < mesh.sections.size(); ++s) {
        const SkelSection& sec = mesh.sections[s];
        const int mat = sec.material_index >= 0 ? sec.material_index : -1;
        if (mat >= 0 && size_t(mat) < materials.size())
            std::fprintf(f, "usemtl MAT_%d\n", mat);
        for (uint32_t i = 0; i + 2 < sec.index_count; i += 3) {
            const uint32_t base_i = sec.first_index + i;
            if (base_i + 2 >= mesh.indices.size()) break;
            const uint32_t i0 = mesh.indices[base_i] + 1;
            const uint32_t i1 = mesh.indices[base_i + 1] + 1;
            const uint32_t i2 = mesh.indices[base_i + 2] + 1;
            std::fprintf(f, "f %u/%u/%u %u/%u/%u %u/%u/%u\n", i0, i0, i0, i1, i1, i1, i2, i2,
                         i2);
        }
    }
    std::fclose(f);
    std::FILE* m = std::fopen(mtl.c_str(), "wb");
    if (!m) {
        if (error) *error = "cannot write " + mtl;
        return false;
    }
    std::fprintf(m, "# amr_skel materials\n");
    for (size_t i = 0; i < materials.size(); ++i) {
        const MaterialView& mv = materials[i];
        std::fprintf(m, "\nnewmtl MAT_%zu\nKd 1 1 1\nKa 0 0 0\nKs 0 0 0\nillum 1\n", i);
        if (mv.image >= 0) {
            std::fprintf(m, "map_Kd textures/%s.png\n", sanitize(mv.info.texture_name).c_str());
            ++*textures_written;
        }
        if (mv.info.blend == MaterialBlend::Translucent) std::fprintf(m, "d 0.5\n");
    }
    std::fclose(m);
    return true;
}

// --- software render --------------------------------------------------------
struct Camera {
    Vec3 eye, fwd, right, up;
    float focal = 700.0f;
    int width = 620, height = 820;
    float near = 8.0f;
};

Vec3 v3(float x, float y, float z) { return Vec3{x, y, z}; }
Vec3 vadd(const Vec3& a, const Vec3& b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
Vec3 vsub(const Vec3& a, const Vec3& b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
Vec3 vmul(const Vec3& a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
float vdot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 vcross(const Vec3& a, const Vec3& b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
Vec3 vnorm(const Vec3& a) {
    const float l = std::sqrt(vdot(a, a));
    return l > 1e-9f ? vmul(a, 1.0f / l) : v3(0, 0, 1);
}

Camera make_camera(const Bounds& b, int width, int height, int view) {
    Camera cam;
    cam.width = width;
    cam.height = height;
    cam.focal = float(height) * 0.90f;
    const Vec3 center = b.center();
    const Vec3 size = b.size();
    const float dist = std::max({size.x, size.y, size.z}) * 1.15f + 30.0f;
    Vec3 eye, fwd;
    if (view == 1) {
        eye = vadd(center, v3(0, dist, 0));
        fwd = vnorm(vsub(center, eye));
        cam.up = v3(0, 0, 1);
    } else if (view == 2) {
        eye = vadd(center, v3(dist * 0.75f, dist * 0.75f, dist * 0.18f));
        fwd = vnorm(vsub(center, eye));
        cam.up = v3(0, 0, 1);
    } else {
        eye = vadd(center, v3(dist, 0, 0));
        fwd = vnorm(vsub(center, eye));
        cam.up = v3(0, 0, 1);
    }
    cam.eye = eye;
    cam.fwd = fwd;
    cam.right = vnorm(vcross(fwd, cam.up));
    cam.up = vnorm(vcross(cam.right, fwd));
    return cam;
}

struct ClipV {
    float vx = 0, vy = 0, vz = 0, u = 0, v = 0;
};
ClipV lerp_clip(const ClipV& a, const ClipV& b, float t) {
    return ClipV{a.vx + (b.vx - a.vx) * t, a.vy + (b.vy - a.vy) * t,
                 a.vz + (b.vz - a.vz) * t, a.u + (b.u - a.u) * t, a.v + (b.v - a.v) * t};
}

void render_pose(const Pose& pose, const SkelMesh& mesh, const std::vector<MaterialView>& materials,
                 const std::vector<Image>& images, int view, const std::string& path, int width,
                 int height) {
    Camera cam = make_camera(pose.bounds, width, height, view);
    std::vector<uint8_t> color(size_t(width) * size_t(height) * 4);
    std::vector<float> depth(size_t(width) * size_t(height), 1e30f);
    for (int y = 0; y < height; ++y) {
        const float t = float(y) / float(height);
        const uint8_t r = uint8_t(18 + 16 * t), g = uint8_t(20 + 18 * t), b = uint8_t(26 + 24 * t);
        for (int x = 0; x < width; ++x) {
            uint8_t* p = &color[(size_t(y) * size_t(width) + size_t(x)) * 4];
            p[0] = r;
            p[1] = g;
            p[2] = b;
            p[3] = 255;
        }
    }
    const Vec3 light = vnorm(v3(-0.4f, -0.6f, 0.7f));
    auto sample = [&](int image, float u, float v, uint8_t out[4]) {
        if (image < 0 || size_t(image) >= images.size() || images[size_t(image)].rgba.empty()) {
            out[0] = 185;
            out[1] = 175;
            out[2] = 170;
            out[3] = 255;
            return;
        }
        const Image& img = images[size_t(image)];
        float fu = u - std::floor(u);
        float fv = v - std::floor(v);
        int x = std::max(0, std::min(img.w - 1, int(fu * float(img.w))));
        int y = std::max(0, std::min(img.h - 1, int(fv * float(img.h))));
        const uint8_t* p = &img.rgba[(size_t(y) * size_t(img.w) + size_t(x)) * 4];
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
        out[3] = p[3];
    };
    for (const SkelSection& sec : mesh.sections) {
        int image = -1;
        bool masked = false, translucent = false;
        if (sec.material_index >= 0 && size_t(sec.material_index) < materials.size()) {
            const MaterialView& mv = materials[size_t(sec.material_index)];
            image = mv.image;
            masked = mv.info.blend == MaterialBlend::Masked;
            translucent = mv.info.blend == MaterialBlend::Translucent;
        }
        for (uint32_t i = 0; i + 2 < sec.index_count; i += 3) {
            const uint32_t bi = sec.first_index + i;
            if (bi + 2 >= mesh.indices.size()) break;
            Vec3 p[3];
            ClipV cv[3];
            bool ok = true;
            for (int k = 0; k < 3; ++k) {
                const uint32_t vi = mesh.indices[bi + uint32_t(k)];
                if (vi >= pose.vertices.size()) {
                    ok = false;
                    break;
                }
                p[k] = pose.vertices[vi].pos;
                const Vec3 rel = vsub(p[k], cam.eye);
                cv[k].vx = vdot(rel, cam.fwd);
                cv[k].vy = vdot(rel, cam.right);
                cv[k].vz = vdot(rel, cam.up);
                cv[k].u = pose.vertices[vi].u;
                cv[k].v = pose.vertices[vi].v;
            }
            if (!ok) continue;
            ClipV poly[5];
            int np = 0;
            for (int k = 0; k < 3; ++k) {
                const ClipV& a = cv[k];
                const ClipV& b = cv[(k + 1) % 3];
                const bool ain = a.vx >= cam.near;
                const bool bin = b.vx >= cam.near;
                if (ain) poly[np++] = a;
                if (ain != bin) poly[np++] = lerp_clip(a, b, (cam.near - a.vx) / (b.vx - a.vx));
            }
            if (np < 3) continue;
            const Vec3 face = vnorm(vcross(vsub(p[1], p[0]), vsub(p[2], p[0])));
            const float ndotl = std::fabs(vdot(face, light));
            const float shade = 0.48f + 0.52f * ndotl;
            for (int tri = 1; tri + 1 < np; ++tri) {
                const ClipV* vv[3] = {&poly[0], &poly[tri], &poly[tri + 1]};
                float sx[3], sy[3], iw[3];
                for (int k = 0; k < 3; ++k) {
                    sx[k] = float(width) * 0.5f + (vv[k]->vy / vv[k]->vx) * cam.focal;
                    sy[k] = float(height) * 0.5f - (vv[k]->vz / vv[k]->vx) * cam.focal;
                    iw[k] = 1.0f / vv[k]->vx;
                }
                const float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) -
                                   (sx[2] - sx[0]) * (sy[1] - sy[0]);
                if (std::fabs(area) < 1e-7f) continue;
                const int minx = std::max(0, int(std::floor(std::min({sx[0], sx[1], sx[2]}))));
                const int maxx = std::min(width - 1, int(std::ceil(std::max({sx[0], sx[1], sx[2]}))));
                const int miny = std::max(0, int(std::floor(std::min({sy[0], sy[1], sy[2]}))));
                const int maxy = std::min(height - 1, int(std::ceil(std::max({sy[0], sy[1], sy[2]}))));
                for (int y = miny; y <= maxy; ++y) {
                    for (int x = minx; x <= maxx; ++x) {
                        const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                        float w0 = ((sx[1] - px) * (sy[2] - py) - (sx[2] - px) * (sy[1] - py)) / area;
                        float w1 = ((sx[2] - px) * (sy[0] - py) - (sx[0] - px) * (sy[2] - py)) / area;
                        float w2 = 1.0f - w0 - w1;
                        if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
                        const float invw = w0 * iw[0] + w1 * iw[1] + w2 * iw[2];
                        if (invw <= 0.0f) continue;
                        const float z = 1.0f / invw;
                        if (z >= depth[size_t(y) * size_t(width) + size_t(x)]) continue;
                        const float u = (w0 * vv[0]->u * iw[0] + w1 * vv[1]->u * iw[1] +
                                         w2 * vv[2]->u * iw[2]) / invw;
                        const float v = (w0 * vv[0]->v * iw[0] + w1 * vv[1]->v * iw[1] +
                                         w2 * vv[2]->v * iw[2]) / invw;
                        uint8_t tex[4];
                        sample(image, u, v, tex);
                        if (masked && tex[3] < 128) continue;
                        auto shade_byte = [&](uint8_t c) {
                            return uint8_t(std::max(0.0f, std::min(255.0f, float(c) * shade)));
                        };
                        uint8_t* px4 = &color[(size_t(y) * size_t(width) + size_t(x)) * 4];
                        const uint8_t r = shade_byte(tex[0]), g = shade_byte(tex[1]),
                                      b = shade_byte(tex[2]);
                        if (translucent) {
                            px4[0] = uint8_t((px4[0] + r) / 2);
                            px4[1] = uint8_t((px4[1] + g) / 2);
                            px4[2] = uint8_t((px4[2] + b) / 2);
                        } else {
                            px4[0] = r;
                            px4[1] = g;
                            px4[2] = b;
                        }
                        px4[3] = 255;
                        depth[size_t(y) * size_t(width) + size_t(x)] = z;
                    }
                }
            }
        }
    }
    write_png(path, color.data(), width, height);
}

// --- Vita files -------------------------------------------------------------
void put_u16(std::vector<uint8_t>* v, uint16_t x) {
    v->push_back(uint8_t(x));
    v->push_back(uint8_t(x >> 8));
}
void put_u32(std::vector<uint8_t>* v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v->push_back(uint8_t(x >> (8 * i)));
}
void put_i16(std::vector<uint8_t>* v, int16_t x) { put_u16(v, uint16_t(x)); }
void put_f32(std::vector<uint8_t>* v, float f) {
    uint32_t x;
    std::memcpy(&x, &f, 4);
    put_u32(v, x);
}
void put_half(std::vector<uint8_t>* v, float f) {
    // float_to_half from mesh.h writes the half bits in host order; store LE.
    put_u16(v, float_to_half(f));
}
void put_str(std::vector<uint8_t>* v, const std::string& s) { v->insert(v->end(), s.begin(), s.end()); }
void patch_u32(std::vector<uint8_t>* v, size_t at, uint32_t x) {
    for (int i = 0; i < 4; ++i) (*v)[at + size_t(i)] = uint8_t(x >> (8 * i));
}

bool write_vita_mesh(const SkelMesh& mesh, const std::vector<MaterialView>& materials,
                     const std::string& path, std::string* error) {
    std::vector<uint8_t> out;
    std::vector<uint8_t> strings;
    std::map<std::string, uint32_t> string_offsets;
    auto add_string = [&](const std::string& s) -> uint32_t {
        auto it = string_offsets.find(s);
        if (it != string_offsets.end()) return it->second;
        const uint32_t at = uint32_t(strings.size());
        strings.insert(strings.end(), s.begin(), s.end());
        strings.push_back(0);
        string_offsets[s] = at;
        return at;
    };
    std::vector<uint32_t> bone_names, material_names;
    std::vector<uint32_t> texture_names;
    for (const SkelBone& b : mesh.bones) bone_names.push_back(add_string(b.name));
    for (const MaterialView& m : materials) {
        material_names.push_back(add_string(m.info.name));
        texture_names.push_back(m.info.texture_name.empty()
                                    ? 0xFFFFFFFFu
                                    : add_string(m.info.texture_name));
    }
    // Header, 112 bytes.
    const uint32_t header_size = 112;
    put_str(&out, "VSK1");
    put_u16(&out, 1);
    put_u16(&out, header_size);
    put_u32(&out, 1);  // flags: 16-bit indices
    put_u32(&out, uint32_t(mesh.bones.size()));
    put_u32(&out, uint32_t(mesh.vertices.size()));
    put_u32(&out, uint32_t(mesh.indices.size()));
    put_u32(&out, uint32_t(mesh.sections.size()));
    put_u32(&out, uint32_t(materials.size()));
    put_u32(&out, uint32_t(texture_names.size()));
    put_f32(&out, mesh.bounds_origin.x - mesh.bounds_extent.x);
    put_f32(&out, mesh.bounds_origin.y - mesh.bounds_extent.y);
    put_f32(&out, mesh.bounds_origin.z - mesh.bounds_extent.z);
    put_f32(&out, mesh.bounds_origin.x + mesh.bounds_extent.x);
    put_f32(&out, mesh.bounds_origin.y + mesh.bounds_extent.y);
    put_f32(&out, mesh.bounds_origin.z + mesh.bounds_extent.z);
    const size_t offset_pos = out.size();
    for (int i = 0; i < 8; ++i) put_u32(&out, 0);  // filled below
    while (out.size() < header_size) out.push_back(0);
    const uint32_t bone_offset = uint32_t(out.size());
    std::vector<BoneXform> bind;
    skel_bind_world(mesh, &bind);
    for (size_t i = 0; i < mesh.bones.size(); ++i) {
        const SkelBone& b = mesh.bones[i];
        put_u32(&out, bone_names[i]);
        put_u16(&out, uint16_t(b.parent < 0 ? 0xFFFF : b.parent));
        put_u16(&out, 0);
        put_f32(&out, b.ref.pos.x);
        put_f32(&out, b.ref.pos.y);
        put_f32(&out, b.ref.pos.z);
        put_f32(&out, b.ref.rot.x);
        put_f32(&out, b.ref.rot.y);
        put_f32(&out, b.ref.rot.z);
        put_f32(&out, b.ref.rot.w);
        const Mat4 inv = mat4_rigid_inverse(mat4_from_xform(bind[i]));
        // Three rows of four floats: [r00 r01 r02 tx; r10 r11 r12 ty; r20 r21 r22 tz].
        // The 4x4 matrix is column-major, so row r column c is m[c*4+r].
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 4; ++col) put_f32(&out, inv.m[col * 4 + row]);
    }
    const uint32_t vertex_offset = uint32_t(out.size());
    for (const SkelVertex& v : mesh.vertices) {
        put_f32(&out, v.pos.x);
        put_f32(&out, v.pos.y);
        put_f32(&out, v.pos.z);
        uint8_t packed[4];
        encode_packed_normal(v.normal, packed);
        out.insert(out.end(), packed, packed + 4);
        put_half(&out, v.u);
        put_half(&out, v.v);
        for (int k = 0; k < 4; ++k) out.push_back(v.bone[k]);
        for (int k = 0; k < 4; ++k) out.push_back(v.weight[k]);
    }
    const uint32_t index_offset = uint32_t(out.size());
    for (uint16_t i : mesh.indices) put_u16(&out, i);
    const uint32_t section_offset = uint32_t(out.size());
    for (const SkelSection& s : mesh.sections) {
        put_u32(&out, uint32_t(s.material_index));
        put_u32(&out, s.first_index);
        put_u32(&out, s.index_count);
        put_u32(&out, 0);
    }
    const uint32_t material_offset = uint32_t(out.size());
    for (size_t i = 0; i < materials.size(); ++i) {
        const MaterialView& m = materials[i];
        put_u32(&out, i < texture_names.size() ? texture_names[i] : 0xFFFFFFFFu);
        uint32_t flags = 0;
        if (m.info.two_sided) flags |= 1;
        if (m.info.blend == MaterialBlend::Masked) flags |= 2;
        if (m.info.blend == MaterialBlend::Translucent) flags |= 4;
        put_u32(&out, flags);
        put_u32(&out, material_names[i]);
    }
    const uint32_t texture_offset = uint32_t(out.size());
    for (uint32_t n : texture_names) put_u32(&out, n);
    const uint32_t string_offset = uint32_t(out.size());
    out.insert(out.end(), strings.begin(), strings.end());
    // offsets: bones, vertices, indices, sections, materials, textures, strings, string bytes
    const uint32_t offs[8] = {bone_offset, vertex_offset, index_offset, section_offset,
                              material_offset, texture_offset, string_offset,
                              uint32_t(strings.size())};
    for (int i = 0; i < 8; ++i) patch_u32(&out, offset_pos + size_t(i) * 4, offs[i]);
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    if (!ok && error) *error = "short write " + path;
    std::printf("vita mesh %s: %zu bytes\n", path.c_str(), out.size());
    return ok;
}

bool write_vita_anim(const SkelMesh& mesh, const AnimSet& set, const AnimSequence& sequence,
                     const std::string& path, std::string* error) {
    std::vector<uint8_t> out;
    put_str(&out, "VAN1");
    put_u16(&out, 1);          // version
    put_u16(&out, 48);         // header size
    put_u32(&out, uint32_t(sequence.tracks.size()));
    put_u32(&out, uint32_t(sequence.num_frames));
    put_f32(&out, sequence.length);
    put_f32(&out, sequence.rate());
    put_u32(&out, 1);          // flags: int16 quantised keys
    put_u32(&out, 0);          // name offset, patched after the tracks
    put_u32(&out, 0);          // name bytes, patched
    while (out.size() < 48) out.push_back(0);
    // Track order is the AnimSet's bone list; map each track to the mesh
    // skeleton by name. The adult movement/combat sets order the 34 face bones
    // differently from the mesh, so using the track index directly would drive
    // the wrong face bones.
    std::unordered_map<std::string, int> bone_by_name;
    for (size_t b = 0; b < mesh.bones.size(); ++b) bone_by_name.emplace(mesh.bones[b].name, int(b));
    uint32_t written_tracks = 0;
    for (size_t i = 0; i < sequence.tracks.size(); ++i) {
        const AnimTrack& t = sequence.tracks[i];
        int bone_index = -1;
        if (i < set.bone_names.size()) {
            auto it = bone_by_name.find(set.bone_names[i]);
            if (it != bone_by_name.end()) bone_index = it->second;
        }
        if (bone_index < 0) continue;
        // The stored keys are inverse local rotations; the .van carries local
        // rotations, the same convention sample_track() produces.
        AnimTrack local = t;
        for (Quat& r : local.rot) r = Quat{-r.x, -r.y, -r.z, r.w};
        const QuantisedTrack q = quantise_track(local);
        const int16_t bone = int16_t(bone_index);
        put_i16(&out, bone);
        uint16_t flags = 0;
        if (!q.pos.empty()) flags |= 1;
        if (!q.rot.empty()) flags |= 2;
        put_u16(&out, flags);
        put_u32(&out, uint32_t(sequence.num_frames));
        put_u32(&out, uint32_t(t.pos.size()));
        put_u32(&out, uint32_t(t.rot.size()));
        put_f32(&out, q.pos_mins.x);
        put_f32(&out, q.pos_mins.y);
        put_f32(&out, q.pos_mins.z);
        put_f32(&out, q.pos_ranges.x);
        put_f32(&out, q.pos_ranges.y);
        put_f32(&out, q.pos_ranges.z);
        for (int16_t v : q.pos) put_i16(&out, v);
        for (int16_t v : q.rot) put_i16(&out, v);
        ++written_tracks;
        (void)mesh;
    }
    const uint32_t name_offset = uint32_t(out.size());
    put_str(&out, sequence.name);
    out.push_back(0);
    const uint32_t name_bytes = uint32_t(sequence.name.size() + 1);
    const auto patch = [&](size_t at, uint32_t v) {
        for (int i = 0; i < 4; ++i) out[at + size_t(i)] = uint8_t(v >> (8 * i));
    };
    patch(8, written_tracks);
    patch(28, name_offset);
    patch(32, name_bytes);
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    if (!ok && error) *error = "short write " + path;
    std::printf("vita anim %s: %s, %d frames, %zu bytes\n", path.c_str(), sequence.name.c_str(),
                sequence.num_frames, out.size());
    return ok;
}

// --- AnimTree inventory -----------------------------------------------------
struct TreeInventory {
    std::map<std::string, int> classes;
    std::vector<std::pair<std::string, std::string>> sequences;  // node name -> SeqName
    std::vector<std::string> controls;
    int nodes = 0;
};

void collect_tree(Object* root, TreeInventory* inv) {
    std::vector<Object*> queue{root};
    std::unordered_set<Object*> seen;
    seen.insert(root);
    auto enqueue = [&](Object* o) {
        if (!o || seen.count(o)) return;
        seen.insert(o);
        if (class_starts(o, "AnimNode") || class_starts(o, "Skel") ||
            class_starts(o, "AliceGameAnimNode")) {
            queue.push_back(o);
        }
    };
    while (!queue.empty()) {
        Object* node = queue.back();
        queue.pop_back();
        if (node != root) {
            ++inv->nodes;
            inv->classes[names().str(node->cls->name)] += 1;
            if (class_is(node, "AnimNodeSequence") || class_is(node, "AnimNodeSequenceBlendBase") ||
                class_is(node, "AnimNodeSequenceBlendByAim") ||
                class_is(node, "AliceGameAnimNode_BlendBase")) {
                std::string seq;
                Property* p = find_prop(node, "SeqName");
                if (p && p->pk == PropKind::Name && node->props) {
                    Name n;
                    std::memcpy(&n, node->props + p->offset, sizeof n);
                    seq = names().str(n);
                }
                if (seq.empty()) {
                    p = find_prop(node, "AnimSeqName");
                    if (p && p->pk == PropKind::Name && node->props) {
                        Name n;
                        std::memcpy(&n, node->props + p->offset, sizeof n);
                        seq = names().str(n);
                    }
                }
                inv->sequences.push_back({names().str(node->name), seq});
            }
            if (class_starts(node, "Skel"))
                inv->controls.push_back(names().str(node->name) + " (" +
                                        names().str(node->cls->name) + ")");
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
                        std::memcpy(&o, static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride),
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

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--packages") opt.packages = next();
        else if (a == "--preview") opt.preview = next();
        else if (a == "--vita") opt.vita = next();
        else if (a == "--textures") opt.textures = next();
        else if (a == "--tfc") opt.tfc = next();
        else if (a == "--views") opt.views = std::stoi(next());
        else if (a == "--width") opt.width = std::stoi(next());
        else if (a == "--height") opt.height = std::stoi(next());
        else if (a == "--no-export") opt.export_files = false;
        else if (a == "--mesh") opt.mesh_path = next();
        else if (a == "--obj") opt.obj_path = next();
        else if (a == "--render-dir") opt.render_dir = next();
        else if (a == "--render-name") opt.render_name = next();
        else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    Linker lk;
    int packages = 0;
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
        ++packages;
    }
    lk.link();
    InstanceStats inst;
    instantiate_all(lk, &inst);
    const auto t1 = std::chrono::steady_clock::now();
    std::printf("packages %d; load/link/instantiate %.1f ms; link errors %zu\n", packages,
                std::chrono::duration<double, std::milli>(t1 - t0).count(), lk.errors().size());

    Object* component = lk.find(kPawnComponent);
    Object* mesh_object = nullptr;
    Object* tree = nullptr;
    std::vector<Object*> anim_sets;
    if (component) {
        mesh_object = prop_object(component, "SkeletalMesh");
        tree = prop_object(component, "AnimTreeTemplate");
        ScriptArray* sets = prop_array(component, "AnimSets");
        for (int i = 0; sets && i < sets->num; ++i)
            if (Object* s = array_object(sets, i)) anim_sets.push_back(s);
        std::printf("pawn component %s\n", component->path().c_str());
        std::printf("  SkeletalMesh %s\n", mesh_object ? mesh_object->path().c_str() : "None");
        std::printf("  AnimTreeTemplate %s\n", tree ? tree->path().c_str() : "None");
        for (Object* s : anim_sets) std::printf("  AnimSet %s\n", s->path().c_str());
        std::printf("  bPauseAnims %d, GlobalAnimRateScale %.2f, bAnimTreeInitialised %d\n",
                    prop_bool(component, "bPauseAnims") ? 1 : 0,
                    double(prop_float(component, "GlobalAnimRateScale")),
                    prop_bool(component, "bAnimTreeInitialised") ? 1 : 0);
    }
    if (!opt.mesh_path.empty()) mesh_object = lk.find(opt.mesh_path);
    if (!mesh_object) {
        std::fprintf(stderr, "no SkeletalMesh object\n");
        return 1;
    }
    const auto t2 = std::chrono::steady_clock::now();
    SkelMesh mesh;
    std::string err;
    if (!load_skeletal_mesh(lk, mesh_object, &mesh, &err)) {
        std::fprintf(stderr, "mesh decode failed: %s\n", err.c_str());
        return 1;
    }
    size_t triangles = 0;
    for (const SkelSection& s : mesh.sections) triangles += s.index_count / 3;
    std::printf("mesh %s: %zu bones, %zu vertices, %zu indices (%zu triangles), %zu sections, "
                "%zu materials\n",
                mesh.name.c_str(), mesh.bones.size(), mesh.vertices.size(), mesh.indices.size(),
                triangles, mesh.sections.size(), mesh.materials.size());
    std::printf("  bounds (%.2f %.2f %.2f) +- (%.2f %.2f %.2f); radius %.2f; depth %d\n",
                double(mesh.bounds_origin.x), double(mesh.bounds_origin.y),
                double(mesh.bounds_origin.z), double(mesh.bounds_extent.x),
                double(mesh.bounds_extent.y), double(mesh.bounds_extent.z),
                double(mesh.bounds_radius), mesh.skeletal_depth);
    std::printf("  streams: positions %zu B, UVs %zu B, influences %zu B, bone records %zu B; "
                "packed positions %d, full-precision UVs %d\n",
                mesh.bytes_positions, mesh.bytes_uvs, mesh.bytes_influences, mesh.bytes_bones,
                mesh.packed_positions ? 1 : 0, mesh.full_precision_uvs ? 1 : 0);
    int max_inf = 0;
    for (const SkelVertex& v : mesh.vertices) {
        int k = 0;
        for (int i = 0; i < 4; ++i) k += v.weight[i] ? 1 : 0;
        max_inf = std::max(max_inf, k);
    }
    std::printf("  max influences per vertex %d\n", max_inf);
    for (size_t i = 0; i < mesh.materials.size(); ++i)
        std::printf("  material %zu: %s\n", i,
                    mesh.materials[i] ? mesh.materials[i]->path().c_str() : "None");

    if (tree) {
        TreeInventory inv;
        collect_tree(tree, &inv);
        std::printf("AnimTree %s: %d nodes\n", tree->path().c_str(), inv.nodes);
        for (const auto& kv : inv.classes)
            std::printf("  node class %-42s %d\n", kv.first.c_str(), kv.second);
        std::printf("  sequence nodes %zu\n", inv.sequences.size());
        for (size_t i = 0; i < inv.sequences.size() && i < 40; ++i)
            std::printf("    %-34s -> %s\n", inv.sequences[i].first.c_str(),
                        inv.sequences[i].second.c_str());
        std::printf("  skel controls %zu\n", inv.controls.size());
        for (size_t i = 0; i < inv.controls.size() && i < 16; ++i)
            std::printf("    %s\n", inv.controls[i].c_str());
    }

    // Decode the three sets and keep the one holding idle/walk/run.
    std::vector<AnimSet> sets;
    int anim_failures = 0;
    for (Object* set_object : anim_sets) {
        AnimSet set;
        std::string set_error;
        const bool ok = load_anim_set(lk, set_object, &set, &set_error);
        int failures = 0, additive = 0;
        size_t stream_bytes = 0, key_bytes = 0;
        std::map<int, int> rot_formats, trans_formats, key_formats;
        for (const AnimSequence& s : set.sequences) {
            if (!s.ok) ++failures;
            if (s.additive) ++additive;
            stream_bytes += s.compressed_bytes;
            key_bytes += s.key_bytes;
            ++rot_formats[s.rot_format];
            ++trans_formats[s.trans_format];
            ++key_formats[s.key_format];
        }
        anim_failures += failures;
        std::printf("AnimSet %s: %zu tracks, %zu sequences, %d additive, %d failures, "
                    "compressed %zu B, decoded keys %zu B\n",
                    set.name.c_str(), set.bone_names.size(), set.sequences.size(), additive,
                    failures, stream_bytes, key_bytes);
        auto formats = [](const char* label, const std::map<int, int>& m) {
            std::printf("  %s formats", label);
            for (const auto& kv : m) std::printf(" %d:%d", kv.first, kv.second);
            std::printf("\n");
        };
        formats("rotation", rot_formats);
        formats("translation", trans_formats);
        formats("key", key_formats);
        if (!ok) std::printf("  first error: %s\n", set_error.c_str());
        for (const AnimSequence& s : set.sequences) {
            if (s.name.rfind("AliceW_", 0) == 0 && (s.name.find("Idle") != std::string::npos ||
                                                    s.name == "AliceW_Walk" || s.name == "AliceW_Run"))
                std::printf("  %-28s %4d frames %6.3f s %6zu B\n", s.name.c_str(), s.num_frames,
                            double(s.length), s.compressed_bytes);
        }
        sets.push_back(std::move(set));
    }
    const auto t3 = std::chrono::steady_clock::now();
    std::printf("decode time: mesh %.1f ms, animations %.1f ms\n",
                std::chrono::duration<double, std::milli>(t2 - t1).count(),
                std::chrono::duration<double, std::milli>(t3 - t2).count());

    // Materials and textures (the four mesh sections).
    std::unordered_map<Object*, MaterialInfo> material_cache;
    std::vector<MaterialView> materials;
    std::vector<Image> images;
    std::unordered_map<Object*, int> image_of;
    TextureCacheSet caches(opt.tfc);
    int texture_failures = 0;
    for (Object* m : mesh.materials) {
        MaterialView mv;
        mv.object = m;
        if (m) {
            auto it = material_cache.find(m);
            if (it == material_cache.end()) {
                it = material_cache.emplace(m, resolve_material(lk, m)).first;
            }
            mv.info = it->second;
        }
        mv.masked = mv.info.blend == MaterialBlend::Masked;
        mv.translucent = mv.info.blend == MaterialBlend::Translucent;
        if (mv.info.texture && !mv.info.texture_name.empty()) {
            auto it = image_of.find(mv.info.texture);
            if (it != image_of.end()) {
                mv.image = it->second;
            } else {
                Image img;
                std::string terr;
                if (load_texture_image(mv.info.texture, caches, 512, &img, &terr)) {
                    images.push_back(std::move(img));
                    mv.image = int(images.size()) - 1;
                    image_of[mv.info.texture] = mv.image;
                } else {
                    ++texture_failures;
                    std::printf("  texture %s failed: %s\n", mv.info.texture_name.c_str(),
                                terr.c_str());
                }
            }
        }
        std::printf("  material %s -> %s (%s, %s)\n", mv.info.name.c_str(),
                    mv.info.texture_name.empty() ? "no texture" : mv.info.texture_name.c_str(),
                    mv.info.rule.c_str(), material_blend_name(mv.info.blend));
        materials.push_back(std::move(mv));
    }

    // --obj: re-render one pose dumped by amr_world --anim-trace with the same
    // materials, textures and rasteriser as the previews.
    if (!opt.obj_path.empty()) {
        std::ifstream in(opt.obj_path);
        if (!in) {
            std::fprintf(stderr, "cannot open %s\n", opt.obj_path.c_str());
            return 1;
        }
        std::vector<SkelVertex> verts;
        verts.resize(mesh.vertices.size());
        size_t nv = 0, nt = 0, nn = 0;
        std::string line;
        while (std::getline(in, line)) {
            if (line.size() > 2 && line[0] == 'v' && line[1] == ' ') {
                if (nv >= verts.size()) continue;
                float x = 0, y = 0, z = 0;
                if (std::sscanf(line.c_str() + 2, "%f %f %f", &x, &y, &z) == 3) {
                    verts[nv].pos = Vec3{x, y, z};
                    ++nv;
                }
            } else if (line.size() > 3 && line[0] == 'v' && line[1] == 't') {
                if (nt >= verts.size()) continue;
                float u = 0, v = 0;
                if (std::sscanf(line.c_str() + 3, "%f %f", &u, &v) == 2) {
                    verts[nt].u = u;
                    verts[nt].v = 1.0f - v;
                    ++nt;
                }
            } else if (line.size() > 3 && line[0] == 'v' && line[1] == 'n') {
                if (nn >= verts.size()) continue;
                float x = 0, y = 0, z = 1;
                if (std::sscanf(line.c_str() + 3, "%f %f %f", &x, &y, &z) == 3) {
                    verts[nn].normal = Vec3{x, y, z};
                    ++nn;
                }
            }
        }
        if (nv != mesh.vertices.size()) {
            std::fprintf(stderr, "%s: %zu vertices, the mesh has %zu\n", opt.obj_path.c_str(), nv,
                         mesh.vertices.size());
            return 1;
        }
        Pose pose;
        pose.name = opt.render_name;
        pose.vertices = std::move(verts);
        for (const SkelVertex& v : pose.vertices) pose.bounds.add(v.pos);
        const std::string dir = opt.render_dir.empty() ? opt.preview : opt.render_dir;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        render_pose(pose, mesh, materials, images, 1, dir + "/" + opt.render_name + "_front.png",
                    opt.width, opt.height);
        if (opt.views >= 2)
            render_pose(pose, mesh, materials, images, 0, dir + "/" + opt.render_name + "_side.png",
                        opt.width, opt.height);
        std::printf("rendered %s (%zu vertices) to %s\n", opt.obj_path.c_str(), pose.vertices.size(),
                    dir.c_str());
        return 0;
    }

    // Poses to export and render.
    struct NamedPose {
        std::string label;
        Pose pose;
        bool ok = false;
    };
    std::vector<NamedPose> poses;
    {
        NamedPose bind;
        bind.label = "bind";
        skin_mesh(mesh, nullptr, &bind.pose);
        bind.ok = true;
        poses.push_back(std::move(bind));
    }
    const AnimSet* set = nullptr;
    for (const AnimSet& s : sets)
        for (const AnimSequence& q : s.sequences)
            if (q.name == "AliceW_Idle" || q.name == "AliceW_Run") set = &s;
    if (set) {
        int positional = 0, by_name = 0;
        std::unordered_map<std::string, int> mesh_bones;
        for (size_t b = 0; b < mesh.bones.size(); ++b) mesh_bones.emplace(mesh.bones[b].name, int(b));
        for (size_t i = 0; i < set->bone_names.size(); ++i) {
            if (i < mesh.bones.size() && set->bone_names[i] == mesh.bones[i].name) ++positional;
            if (mesh_bones.count(set->bone_names[i])) ++by_name;
        }
        std::printf("track-to-bone: %s, %d of %zu names match the mesh order, %d by name; "
                    "the Vita file maps by name\n",
                    set->name.c_str(), positional, set->bone_names.size(), by_name);
        auto add = [&](const AnimSequence& seq, const std::string& label, float time) {
            NamedPose p;
            p.label = label;
            std::string perr;
            if (pose_from_animation(mesh, *set, seq, time, &p.pose, &perr)) {
                p.ok = true;
                poses.push_back(std::move(p));
            } else {
                std::printf("pose %s failed: %s\n", label.c_str(), perr.c_str());
            }
        };
        for (const AnimSequence& q : set->sequences) {
            if (q.name == "AliceW_Idle") {
                add(q, "idle_f27", q.length * 0.18f);
                add(q, "idle_f90", q.length * 0.60f);
            } else if (q.name == "AliceW_Run") {
                add(q, "run_f5", q.length * 0.22f);
                add(q, "run_f14", q.length * 0.61f);
            }
        }
    }
    for (const NamedPose& p : poses) {
        if (!p.ok) continue;
        const Vec3 c = p.pose.bounds.center();
        std::printf("pose %-10s bounds (%.2f %.2f %.2f)..(%.2f %.2f %.2f)\n", p.label.c_str(),
                    double(p.pose.bounds.min.x), double(p.pose.bounds.min.y),
                    double(p.pose.bounds.min.z), double(p.pose.bounds.max.x),
                    double(p.pose.bounds.max.y), double(p.pose.bounds.max.z));
        (void)c;
    }

    if (opt.export_files) {
        std::error_code ec;
        std::filesystem::create_directories(opt.preview, ec);
        std::filesystem::create_directories(opt.preview + "/textures", ec);
        for (size_t i = 0; i < materials.size(); ++i) {
            if (materials[i].image < 0) continue;
            const Image& img = images[size_t(materials[i].image)];
            const std::string png =
                opt.preview + "/textures/" + sanitize(materials[i].info.texture_name) + ".png";
            if (!file_exists(png))
                write_png(png, img.rgba.data(), img.w, img.h);
        }
        int textures_written = 0;
        for (const NamedPose& p : poses) {
            if (!p.ok) continue;
            export_obj(p.pose, mesh, materials, opt.preview, "alice_" + p.label, &textures_written,
                       &err);
            if (opt.views >= 1) {
                render_pose(p.pose, mesh, materials, images, 1, opt.preview + "/" + p.label + "_front.png",
                            opt.width, opt.height);
            }
            if (opt.views >= 2) {
                render_pose(p.pose, mesh, materials, images, 0, opt.preview + "/" + p.label + "_side.png",
                            opt.width, opt.height);
            }
            if (opt.views >= 3) {
                render_pose(p.pose, mesh, materials, images, 2, opt.preview + "/" + p.label + "_three.png",
                            opt.width, opt.height);
            }
        }
        std::printf("preview: %zu poses, %zu textures, %d texture decode failures\n", poses.size(),
                    images.size(), texture_failures);

        std::filesystem::create_directories(opt.vita, ec);
        write_vita_mesh(mesh, materials, opt.vita + "/alice.vsk", &err);
        if (set) {
            for (const AnimSequence& q : set->sequences) {
                if (q.name == "AliceW_Idle")
                    write_vita_anim(mesh, *set, q, opt.vita + "/alice_idle.van", &err);
                else if (q.name == "AliceW_Walk")
                    write_vita_anim(mesh, *set, q, opt.vita + "/alice_walk.van", &err);
                else if (q.name == "AliceW_Run")
                    write_vita_anim(mesh, *set, q, opt.vita + "/alice_run.van", &err);
            }
        }

        // The pawn's other outfit meshes are separate ClothComponents with
        // their own skeletons and AnimTrees (docs/SKELETAL.md "Outfit"). They
        // are authored in the body's bind space, so the Vita game loop rigidly
        // attaches each of their bones to the nearest body bone and skins them
        // with the body's live pose. No .van is needed for them.
        const struct {
            const char* component;
            const char* file;
        } outfits[] = {
            {"AliceGame.Default__AlicePawn.AliceSkirt", "alice_skirt.vsk"},
            {"AliceGame.Default__AlicePawn.AliceBow", "alice_bow.vsk"},
            {"AliceGame.Default__AlicePawn.AliceRibbon", "alice_ribbon.vsk"},
        };
        for (const auto& outfit : outfits) {
            Object* component = lk.find(outfit.component);
            Object* outfit_mesh_object =
                component ? prop_object(component, "SkeletalMesh") : nullptr;
            if (!outfit_mesh_object) {
                std::printf("outfit %s: no SkeletalMesh\n", outfit.component);
                continue;
            }
            SkelMesh outfit_mesh;
            std::string outfit_error;
            if (!load_skeletal_mesh(lk, outfit_mesh_object, &outfit_mesh, &outfit_error)) {
                std::printf("outfit %s: %s\n", outfit.component, outfit_error.c_str());
                continue;
            }
            std::vector<MaterialView> outfit_materials;
            for (Object* m : outfit_mesh.materials) {
                MaterialView mv;
                mv.object = m;
                if (m) {
                    auto it = material_cache.find(m);
                    if (it == material_cache.end())
                        it = material_cache.emplace(m, resolve_material(lk, m)).first;
                    mv.info = it->second;
                }
                mv.masked = mv.info.blend == MaterialBlend::Masked;
                mv.translucent = mv.info.blend == MaterialBlend::Translucent;
                outfit_materials.push_back(std::move(mv));
            }
            const std::string path = opt.vita + "/" + outfit.file;
            if (!write_vita_mesh(outfit_mesh, outfit_materials, path, &outfit_error))
                std::printf("outfit %s: %s\n", outfit.file, outfit_error.c_str());
            else
                std::printf("outfit %s: %zu bones, %zu vertices, %zu triangles, %zu sections\n",
                            outfit.file, outfit_mesh.bones.size(), outfit_mesh.vertices.size(),
                            outfit_mesh.indices.size() / 3, outfit_mesh.sections.size());
        }
    }
    std::printf("anim decode failures %d\n", anim_failures);
    return anim_failures ? 3 : 0;
}
