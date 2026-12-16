#include "vita/scene_file.h"

#include <cstdio>
#include <cstring>
#include <cmath>

namespace amr {
namespace vita {
namespace {

uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
           (uint32_t(p[3]) << 24);
}
float rdf(const uint8_t* p) {
    const uint32_t bits = rd32(p);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}
int32_t rdi32(const uint8_t* p) { return int32_t(rd32(p)); }

bool read_all(const std::string& path, std::vector<uint8_t>* out, std::string* error) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        if (error) *error = "cannot seek " + path;
        return false;
    }
    const long size = std::ftell(f);
    if (size <= 0) {
        std::fclose(f);
        if (error) *error = "empty file " + path;
        return false;
    }
    std::rewind(f);
    out->assign(size_t(size), 0);
    const size_t got = std::fread(out->data(), 1, out->size(), f);
    std::fclose(f);
    if (got != out->size()) {
        if (error) *error = "short read " + path;
        return false;
    }
    return true;
}

bool cstring_at(const std::vector<uint8_t>& d, size_t base, size_t end, std::string* out) {
    if (base >= end || end > d.size()) return false;
    size_t e = base;
    while (e < end && d[e] != 0) ++e;
    if (e == end) return false;
    out->assign(reinterpret_cast<const char*>(d.data() + base), e - base);
    return true;
}

}  // namespace

size_t SceneData::triangle_count() const {
    size_t n = 0;
    for (const SceneDraw& d : draws) n += d.index_count / 3;
    return n;
}

size_t SceneData::textured_draws() const {
    size_t n = 0;
    for (const SceneDraw& d : draws) {
        if (d.material_index >= 0 && size_t(d.material_index) < materials.size() &&
            materials[size_t(d.material_index)].texture_index >= 0)
            ++n;
    }
    return n;
}

namespace {
size_t count_with_flag(const SceneData& s, uint32_t flag) {
    size_t n = 0;
    for (const SceneDraw& d : s.draws) {
        if (d.material_index >= 0 && size_t(d.material_index) < s.materials.size() &&
            (s.materials[size_t(d.material_index)].flags & flag))
            ++n;
    }
    return n;
}
}  // namespace

size_t SceneData::two_sided_draws() const { return count_with_flag(*this, kMaterialTwoSided); }
size_t SceneData::masked_draws() const { return count_with_flag(*this, kMaterialMasked); }
size_t SceneData::translucent_draws() const {
    return count_with_flag(*this, kMaterialTranslucent);
}
size_t SceneData::additive_draws() const { return count_with_flag(*this, kMaterialAdditive); }
size_t SceneData::modulate_draws() const { return count_with_flag(*this, kMaterialModulate); }
size_t SceneData::lightmapped_draws() const {
    size_t n = 0;
    for (const SceneDraw& d : draws)
        if (d.lightmap_index >= 0 && size_t(d.lightmap_index) < lightmaps.size()) ++n;
    return n;
}

bool load_scene_file(const std::string& path, SceneData* out, std::string* error) {
    SceneData scene;
    std::vector<uint8_t> d;
    if (!read_all(path, &d, error)) return false;
    if (d.size() < 96 || std::memcmp(d.data(), "VSC1", 4) != 0) {
        if (error) *error = "not a VSC1 file: " + path;
        return false;
    }
    const uint16_t version = rd16(&d[4]);
    const uint16_t header_size = rd16(&d[6]);
    if ((version != 1 && version != 2 && version != 3) || header_size < 96 || header_size > d.size()) {
        if (error) {
            *error = "unsupported VSC1 version " + std::to_string(version) + " header " +
                     std::to_string(header_size);
        }
        return false;
    }
    scene.flags = rd32(&d[8]);
    const uint32_t vertex_count = rd32(&d[12]);
    const uint32_t index_count = rd32(&d[16]);
    const uint32_t draw_count = rd32(&d[20]);
    const uint32_t material_count = rd32(&d[24]);
    const uint32_t texture_count = rd32(&d[28]);
    for (int i = 0; i < 3; ++i) scene.bounds_min[i] = rdf(&d[32 + 4 * i]);
    for (int i = 0; i < 3; ++i) scene.bounds_max[i] = rdf(&d[44 + 4 * i]);
    const uint32_t off_vertices = rd32(&d[56]);
    const uint32_t off_indices = rd32(&d[60]);
    const uint32_t off_draws = rd32(&d[64]);
    const uint32_t off_materials = rd32(&d[68]);
    const uint32_t off_textures = rd32(&d[72]);
    const uint32_t off_strings = rd32(&d[76]);
    const uint32_t string_bytes = rd32(&d[80]);
    const uint32_t lightmap_count = version >= 2 ? rd32(&d[84]) : 0;
    const uint32_t off_lightmaps = version >= 2 ? rd32(&d[88]) : 0;
    scene.file_bytes = d.size();

    if (!(scene.flags & kScene16BitLocalIndices)) {
        if (error) *error = "VSC1 without 16-bit local indices";
        return false;
    }
    // Every table must sit inside the file; string offsets are checked against
    // string_bytes, not the whole file, so a malformed table cannot read code.
    const uint64_t need = uint64_t(off_vertices) + uint64_t(vertex_count) * 24;
    if (need > d.size()) {
        if (error) *error = "vertex table outside the file";
        return false;
    }
    if (uint64_t(off_indices) + uint64_t(index_count) * 2 > d.size()) {
        if (error) *error = "index table outside the file";
        return false;
    }
    if (uint64_t(off_draws) + uint64_t(draw_count) * 32 > d.size()) {
        if (error) *error = "draw table outside the file";
        return false;
    }
    if (uint64_t(off_materials) + uint64_t(material_count) * 24 > d.size()) {
        if (error) *error = "material table outside the file";
        return false;
    }
    if (uint64_t(off_textures) + uint64_t(texture_count) * 4 > d.size()) {
        if (error) *error = "texture table outside the file";
        return false;
    }
    if (version >= 2 && lightmap_count > 0 &&
        (uint64_t(off_lightmaps) + uint64_t(lightmap_count) * 56 > d.size())) {
        if (error) *error = "lightmap table outside the file";
        return false;
    }
    if (uint64_t(off_strings) + uint64_t(string_bytes) > d.size()) {
        if (error) *error = "string blob outside the file";
        return false;
    }
    const size_t strings_end = size_t(off_strings) + size_t(string_bytes);
    // VSC1 writers may order the tables differently. No nonempty table can
    // alias the header or another table, including the optional v3 bindings.
    struct Span { uint64_t begin, end; };
    Span spans[8];
    size_t used = 0;
    auto distinct = [&](uint32_t start, uint64_t bytes) {
        if (!bytes) return true;
        const auto end = uint64_t(start) + bytes;
        if (start < header_size || end > d.size()) return false;
        for (size_t i = 0; i < used; ++i)
            if (start < spans[i].end && spans[i].begin < end) return false;
        spans[used++] = {start, end};
        return true;
    };
    if (!distinct(off_vertices, uint64_t(vertex_count) * 24) ||
        !distinct(off_indices, uint64_t(index_count) * 2) ||
        !distinct(off_draws, uint64_t(draw_count) * 32) ||
        !distinct(off_materials, uint64_t(material_count) * 24) ||
        !distinct(off_textures, uint64_t(texture_count) * 4) ||
        !distinct(off_lightmaps, uint64_t(lightmap_count) * 56) ||
        !distinct(off_strings, string_bytes)) {
        if (error) *error = "overlapping VSC1 tables or header";
        return false;
    }

    if (version == 3) {
        const uint32_t off = rd32(&d[92]);
        if (uint64_t(off) + 4 > d.size()) { if(error) *error="binding header outside file"; return false; }
        const uint32_t count = rd32(&d[off]);
        if (count > 65535 || !distinct(off, 4 + uint64_t(count) * 76)) {
            if(error) *error="unsupported or truncated bounded binding table"; return false;
        }
        scene.bindings.resize(count);
        for (uint32_t i=0;i<count;++i) {
            const uint8_t* p=d.data()+off+4+size_t(i)*76;
            auto& b=scene.bindings[i];
            std::string* texts[]={&b.actor,&b.component,&b.level};
            for(int k=0;k<3;++k) if(rd32(p+4*k) >= string_bytes ||
                !cstring_at(d,size_t(off_strings)+rd32(p+4*k),strings_end,texts[k]) || texts[k]->empty()) {
                if(error) *error="invalid binding identity"; return false;
            }
            for(int k=0;k<16;++k) {
                b.baked_actor[k]=rdf(p+12+4*k);
                if(!std::isfinite(b.baked_actor[k])) { if(error) *error="nonfinite binding pose"; return false; }
            }
            float delta[16];
            if(!scene_binding_delta(b.baked_actor,b.baked_actor,delta)) {
                if(error) *error="invalid baked actor transform"; return false;
            }
        }
    }

    scene.vertices.resize(vertex_count);
    for (uint32_t i = 0; i < vertex_count; ++i) {
        const uint8_t* p = d.data() + off_vertices + size_t(i) * 24;
        SceneVertex& v = scene.vertices[i];
        v.x = rdf(p);
        v.y = rdf(p + 4);
        v.z = rdf(p + 8);
        v.u = rd16(p + 12);
        v.v = rd16(p + 14);
        v.nx = p[16];
        v.ny = p[17];
        v.nz = p[18];
        v.reserved = p[19];
        v.u2 = rd16(p + 20);
        v.v2 = rd16(p + 22);
    }
    scene.indices.resize(index_count);
    for (uint32_t i = 0; i < index_count; ++i)
        scene.indices[i] = rd16(d.data() + off_indices + size_t(i) * 2);

    scene.draws.resize(draw_count);
    for (uint32_t i = 0; i < draw_count; ++i) {
        const uint8_t* p = d.data() + off_draws + size_t(i) * 32;
        SceneDraw& dr = scene.draws[i];
        dr.first_index = rd32(p);
        dr.index_count = rd32(p + 4);
        dr.first_vertex = rd32(p + 8);
        dr.vertex_count = rd32(p + 12);
        dr.material_index = rdi32(p + 16);
        dr.flags = rd32(p + 20);
        dr.lightmap_index = rdi32(p + 24);
        const uint32_t binding = version == 3 ? rd32(p+28) : 0;
        if (binding > scene.bindings.size()) { if(error) *error="draw binding out of range"; return false; }
        dr.binding_index = int32_t(binding)-1;
        if (dr.first_index > index_count || dr.index_count > index_count - dr.first_index ||
            dr.first_vertex > vertex_count ||
            dr.vertex_count > vertex_count - dr.first_vertex) {
            if (error) *error = "draw " + std::to_string(i) + " outside the vertex/index tables";
            return false;
        }
        if (dr.index_count % 3 != 0) {
            if (error) *error = "draw " + std::to_string(i) + " index count is not a multiple of 3";
            return false;
        }
        for (uint32_t j = 0; j < dr.index_count; ++j) {
            if (scene.indices[dr.first_index + j] >= dr.vertex_count) {
                if (error) *error = "draw " + std::to_string(i) + " local vertex index out of range";
                return false;
            }
        }
        if (dr.material_index < -1 || dr.material_index >= int32_t(material_count)) {
            if (error) *error = "draw " + std::to_string(i) + " material index out of range";
            return false;
        }
        if (dr.lightmap_index < -1 || dr.lightmap_index >= int32_t(lightmap_count)) {
            if (error) *error = "draw " + std::to_string(i) + " lightmap index out of range";
            return false;
        }
    }

    scene.materials.resize(material_count);
    for (uint32_t i = 0; i < material_count; ++i) {
        const uint8_t* p = d.data() + off_materials + size_t(i) * 24;
        SceneMaterial& m = scene.materials[i];
        m.texture_index = rdi32(p);
        m.flags = rd32(p + 4);
        const uint32_t name_offset = rd32(p + 8);
        if (m.flags & kMaterialRunnerVision) {
            for (int k = 0; k < 3; ++k) {
                const float c = rdf(p + 12 + k * 4);
                if (version < 3 || !std::isfinite(c) || c < 0) {
                    if (error) *error = "invalid Runner Vision color";
                    return false;
                }
                m.loi_color[k] = c;
            }
        }
        if (m.texture_index < -1 || m.texture_index >= int32_t(texture_count)) {
            if (error) *error = "material " + std::to_string(i) + " texture index out of range";
            return false;
        }
        if (name_offset >= string_bytes || !cstring_at(d, size_t(off_strings) + name_offset, strings_end, &m.name)) {
            if (error) *error = "material " + std::to_string(i) + " name outside the string blob";
            return false;
        }
    }

    scene.lightmaps.resize(lightmap_count);
    for (uint32_t i = 0; i < lightmap_count; ++i) {
        const uint8_t* p = d.data() + off_lightmaps + size_t(i) * 56;
        SceneLightmap& lm = scene.lightmaps[i];
        lm.texture_index = rdi32(p);
        lm.directional_texture_index = rdi32(p + 4);
        for (int k = 0; k < 3; ++k) lm.color_scale[k] = rdf(p + 8 + 4 * k);
        for (int k = 0; k < 3; ++k) lm.directional_scale[k] = rdf(p + 20 + 4 * k);
        lm.uv_scale[0] = rdf(p + 32);
        lm.uv_scale[1] = rdf(p + 36);
        lm.uv_bias[0] = rdf(p + 40);
        lm.uv_bias[1] = rdf(p + 44);
        lm.flags = rd32(p + 48);
        const uint32_t name_offset = rd32(p + 52);
        if (lm.texture_index < -1 || lm.texture_index >= int32_t(texture_count) ||
            lm.directional_texture_index < -1 ||
            lm.directional_texture_index >= int32_t(texture_count)) {
            if (error) *error = "lightmap " + std::to_string(i) + " texture index out of range";
            return false;
        }
        if (name_offset >= string_bytes || !cstring_at(d, size_t(off_strings) + name_offset, strings_end, &lm.name)) {
            if (error) *error = "lightmap " + std::to_string(i) + " name outside the string blob";
            return false;
        }
    }

    scene.textures.resize(texture_count);
    for (uint32_t i = 0; i < texture_count; ++i) {
        const uint32_t name_offset = rd32(d.data() + off_textures + size_t(i) * 4);
        if (name_offset >= string_bytes || !cstring_at(d, size_t(off_strings) + name_offset, strings_end, &scene.textures[i])) {
            if (error) *error = "texture " + std::to_string(i) + " name outside the string blob";
            return false;
        }
    }

    *out = std::move(scene);
    return true;
}

}  // namespace vita
}  // namespace amr
