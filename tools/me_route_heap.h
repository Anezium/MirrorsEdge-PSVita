#pragma once
#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/world.h"
#include "core/particle_source.h"
#include <cstdlib>
#include <fstream>
#include <map>
#include <tuple>
#include <unordered_set>

namespace amr::vita {
// Sample only after a committed swap. Keep the report independent of the
// gameplay pass/fail table. No object pointer survives a sample.
class RouteHeap {
    std::ofstream out;
    int previous = -1;
public:
    explicit RouteHeap(const std::string& table) {
        if (!std::getenv("ME_ROUTE_HEAP")) return;
        out.open(table + ".heap.tsv");
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << "frame\tzone\tsource\tclass\towner\tcount\tbytes\tlive_actors\tdeleted_actors\n";
    }
    void sample(World& w, int frame, int zone) {
        if (!out.is_open() || previous == zone) return;
        previous = zone;
        using Key = std::tuple<std::string,std::string,std::string>;
        struct Row { uint64_t count = 0, bytes = 0, live = 0, deleted = 0; };
        std::map<Key,Row> rows;
        auto& lk = w.linker();
        const auto clips = animtree_asset_memory(lk);
        const auto* audio = audio_instance();
        const auto graph = lk.memory_report();
        // This build uses the runtime's existing per-package accounting.
        for (const auto& pkg : graph.rows)
            rows[{"linker","-",pkg.package}] = {pkg.object_count, pkg.objects+pkg.props+pkg.values};
        rows[{"cache","names","-"}] = {names().size(),names().memory().total()};
        rows[{"cache","audio","-"}] = {audio ? uint64_t(audio->stats().assets_resident) : 0,
                                         audio ? audio->mixer().encoded_bytes() : 0};
        rows[{"cache","clips_packed","-"}] = {clips.sequence.retained, clips.sequence.retained_bytes};
        rows[{"cache","clips_decoded","-"}] = {clips.sequence.decoded, clips.sequence.decoded_bytes};
        rows[{"cache","meshes","-"}] = {clips.mesh.retained, clips.mesh.retained_bytes + clips.mesh.decoded_bytes};
        rows[{"total","linker","-"}] = {graph.object_count,graph.accounted()};
        for (const auto& [key, r] : rows) {
            const auto& [source, cls, owner] = key;
            out << frame << '\t' << zone << '\t' << source << '\t' << cls << '\t' << owner << '\t'
                << r.count << '\t' << r.bytes << '\t' << r.live << '\t' << r.deleted << '\n';
        }
        out.flush();
    }
};
} // namespace amr::vita
