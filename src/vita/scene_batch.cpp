#include "vita/scene_batch.h"
#include <array>
#include <map>
#include <cmath>
#include <limits>
namespace amr { namespace vita {
bool batch_lit_scene(const SceneData& input, SceneData* output,
                     std::vector<SceneLightScale>* scales, std::string* error) {
    if (!output || !scales || output == &input) return false;
    SceneData result;
    result.flags=input.flags; result.bindings=input.bindings;
    result.materials=input.materials;result.textures=input.textures;result.lightmaps=input.lightmaps;
    for(int k=0;k<3;++k){result.bounds_min[k]=input.bounds_min[k];result.bounds_max[k]=input.bounds_max[k];}
    using Key=std::array<int64_t,7>;
    struct Group { SceneDraw draw; std::vector<const SceneDraw*> source; uint32_t vertices=0; };
    std::map<Key,size_t> keys;std::vector<Group> groups;
    for(size_t di=0;di<input.draws.size();++di) {
        const auto& d=input.draws[di];
        if (uint64_t(d.first_vertex)+d.vertex_count>input.vertices.size() ||
            uint64_t(d.first_index)+d.index_count>input.indices.size() || d.vertex_count>65535 ||
            d.material_index < -1 || d.material_index>=int64_t(input.materials.size()) ||
            d.lightmap_index < -1 || d.lightmap_index>=int64_t(input.lightmaps.size())) {
            if(error)*error="invalid scene draw for batching";return false;
        }
        const auto* m=d.material_index<0?nullptr:&input.materials[size_t(d.material_index)];
        const auto* lm=d.lightmap_index<0?nullptr:&input.lightmaps[size_t(d.lightmap_index)];
        const uint32_t flags=m?m->flags:0;
        // Blending is distance sorted per original draw; merging it would
        // change the centroid and hence alpha/modulate ordering.
        const bool blended=flags&(kMaterialTranslucent|kMaterialAdditive|kMaterialModulate);
        Key key={m?m->texture_index:-1,int64_t(flags),int64_t(d.flags),d.binding_index,
                 lm?lm->texture_index:-1,lm?lm->directional_texture_index:-1,
                 blended?int64_t(di)+1:0};
        auto found=keys.find(key);
        size_t gi=found==keys.end()?groups.size():found->second;
        if(gi==groups.size() || uint64_t(groups[gi].vertices)+d.vertex_count>65535) {
            gi=groups.size();groups.push_back({d,{},0});keys[key]=gi;
        }
        groups[gi].source.push_back(&d);groups[gi].vertices+=d.vertex_count;
    }
    std::vector<SceneLightScale> values;values.reserve(input.vertices.size());
    for(auto& group:groups) {
        auto d=group.draw;d.first_vertex=uint32_t(result.vertices.size());
        d.first_index=uint32_t(result.indices.size());d.vertex_count=group.vertices;d.index_count=0;
        uint32_t base=0;
        for(const auto* src:group.source) {
            SceneLightScale scale;
            if(src->lightmap_index>=0) {
                const auto& lm=input.lightmaps[size_t(src->lightmap_index)];
                for(int k=0;k<3;++k) {
                    scale.color[k]=lm.color_scale[k];
                    if(lm.directional_texture_index>=0)scale.direction[k]=lm.directional_scale[k]/3.0f;
                }
            }
            for(int k=0;k<3;++k)if(!std::isfinite(scale.color[k])||!std::isfinite(scale.direction[k])) {
                if(error)*error="nonfinite lightmap scale";return false;
            }
            result.vertices.insert(result.vertices.end(),input.vertices.begin()+src->first_vertex,
                                    input.vertices.begin()+src->first_vertex+src->vertex_count);
            values.insert(values.end(),src->vertex_count,scale);
            for(uint32_t j=0;j<src->index_count;++j) {
                const uint32_t index=input.indices[src->first_index+j];
                if(index>=src->vertex_count){if(error)*error="invalid local batching index";return false;}
                result.indices.push_back(uint16_t(base+index));
            }
            base+=src->vertex_count;d.index_count+=src->index_count;
        }
        result.draws.push_back(d);
    }
    *output=std::move(result);*scales=std::move(values);return true;
}
}}
