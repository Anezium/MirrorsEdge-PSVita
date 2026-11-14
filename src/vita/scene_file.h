// Reader for the level's Vita scene file (docs/SCENE.md): a flat, little-endian
// draw list written by amr_meshes. Positions and UVs are already in world space
// (UE units, Z up); indices are 16-bit and local to each draw's first_vertex.
//
// This reader is deliberately free of <psp2/...> so it builds on the host and
// the Vita alike; render.cpp uploads the result to GXM.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace amr {
namespace vita {

struct SceneVertex {
    float x = 0, y = 0, z = 0;      // world position, UE units (cm), Z up
    uint16_t u = 0, v = 0;          // diffuse UV, half float bits
    uint8_t nx = 0, ny = 0, nz = 0; // packed normal, byte/127.5 - 1
    uint8_t reserved = 0;
    uint16_t u2 = 0, v2 = 0;        // second UV set (lightmap candidate)
};
static_assert(sizeof(SceneVertex) == 24, "VSC1 vertex is 24 bytes");

struct SceneDraw {
    uint32_t first_index = 0;   // into SceneData::indices
    uint32_t index_count = 0;   // 3 per triangle
    uint32_t first_vertex = 0;  // into SceneData::vertices
    uint32_t vertex_count = 0;
    int32_t material_index = -1;
    uint32_t flags = 0;         // low bit: 0 static mesh, 1 BSP
};

// Material flags in the scene file.
enum : uint32_t {
    kMaterialTwoSided = 1,
    kMaterialMasked = 2,
    kMaterialTranslucent = 4,
};

struct SceneMaterial {
    int32_t texture_index = -1;  // into SceneData::textures, -1 = none
    uint32_t flags = 0;
    std::string name;
};

// Scene file header flags.
enum : uint32_t {
    kScene16BitLocalIndices = 1,
    kSceneZUp = 2,
    kSceneBakedWorldTransforms = 4,
};

struct SceneData {
    uint32_t flags = 0;
    float bounds_min[3] = {0, 0, 0};
    float bounds_max[3] = {0, 0, 0};
    std::vector<SceneVertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<SceneDraw> draws;
    std::vector<SceneMaterial> materials;
    std::vector<std::string> textures;  // "<Name>.vtex" entries
    size_t file_bytes = 0;

    // Totals derived from draws, for logging.
    size_t triangle_count() const;
    size_t textured_draws() const;
    size_t two_sided_draws() const;
    size_t masked_draws() const;
    size_t translucent_draws() const;
};

// Reads and validates one .vsc file. On failure sets *error and returns false.
bool load_scene_file(const std::string& path, SceneData* out, std::string* error);

}  // namespace vita
}  // namespace amr
