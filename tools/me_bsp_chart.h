#pragma once

#include "me_diffuse_material.h"

namespace amr::me::graph {

// A BSP face can reuse the same light rectangle as another face with different world UVs.
// Keep both inputs and give each face its own padded cell in a third, cook-only channel.
// The draw still carries just one colour pair and its original light-map pair.
struct BspChart {
    // A long thin triangle can interpolate world UVs over 100 repeats from either
    // side of a shared edge. Allow at most a quarter texel at 512, only on UV0.
    static constexpr float world_tolerance = .25f/512;
    std::vector<const BspDraw*> faces;
    std::map<unsigned,unsigned> start;
    RenderMesh mesh;
    int side = 0;

    // A small chart should never replace a repeating high-frequency world texture.
    // Accept slow world masks and at most one repeat across the full light rectangle.
    static bool supports(const Program& p) {
        if (!p.complete() || p.glow>=0 || p.fades || p.mirror || streams(p,4)!=3 || reads(p).coordinate) return false;
        for (const auto& n : p.code) if (n.op==Op::Sample) {
            const auto uv = lines(p,n.a);
            if (!uv) return false;
            for (const auto& axis : *uv) {
                const float limit = axis.channel==0 ? .125f : 1.f;
                if (axis.channel>1 || std::abs(axis.u)+std::abs(axis.v)>limit) return false;
            }
        }
        return true;
    }

    bool build(const std::vector<RenderVertex>& vertices, const std::vector<uint32_t>& indices) {
        if (faces.empty() || faces.size()>64) return false;
        int across = 1;
        while (size_t(across*across)<faces.size()) across *= 2;
        constexpr int cell = 64, pad = 4;
        side = across*cell;
        mesh.num_tex_coords = 3;
        mesh.lightmap_channel = 2;
        for (const auto* face : faces) {
            const size_t first = face->first_index, end = first + face->index_count;
            if (end>indices.size() || !face->index_count || face->index_count%3) return false;
            UV lo{1,1}, hi{0,0};
            for (size_t j=first;j<end;++j) {
                const auto& v = vertices.at(indices[j]);
                const UV uv{v.u2,v.v2};
                for (int k=0;k<2;++k) {
                    if (!(uv[k]>=-1e-4f && uv[k]<=1.0001f)) return false;
                    lo[k] = std::min(lo[k],uv[k]);
                    hi[k] = std::max(hi[k],uv[k]);
                }
            }
            if (hi[0]-lo[0]<1e-5f || hi[1]-lo[1]<1e-5f) return false;
            const int tile = int(start.size());
            if (!start.emplace(first,mesh.vertices.size()).second) return false;
            for (size_t j=first;j<end;++j) {
                const auto& v = vertices.at(indices[j]);
                mesh.indices.push_back(uint32_t(mesh.vertices.size()));
                mesh.vertices.push_back(v);
                mesh.more_uvs[0].push_back({
                    (cell*(tile%across)+pad+(cell-2*pad)*(v.u2-lo[0])/(hi[0]-lo[0]))/side,
                    (cell*(tile/across)+pad+(cell-2*pad)*(v.v2-lo[1])/(hi[1]-lo[1]))/side});
            }
        }
        // Reject overlaps, including folds within a face, before changing the draw UVs.
        return !chart(mesh,0,unsigned(mesh.indices.size()),2,side,side,nullptr,{0,0},{1,1},false,false,world_tolerance).empty();
    }
};
} // namespace amr::me::graph
