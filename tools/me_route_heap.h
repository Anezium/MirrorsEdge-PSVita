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
        auto* actor = lk.find_class("Engine.Actor");
        std::unordered_set<const Object*> live;
        for (auto* a : w.actors()) if (a && w.is_live(a)) live.insert(a);
        auto add = [&](const Object& o, bool script) {
            const auto cls = o.cls ? names().str(o.cls->name) : "-";
            std::string owner = "-";
            if (script && o.outer) {
                owner = o.outer->cls ? names().str(o.outer->cls->name) : "?";
                const Object* outer = o.outer;
                while (outer && !outer->package) {
                    if (actor && outer->is_a(actor)) {
                        if (outer != o.outer) owner += "/" + names().str(outer->cls->name);
                        if (apt::property(outer,"bDeleteMe").flag()) owner += "(deleted)";
                        else if (live.count(outer)) owner += "(live)";
                    }
                    outer = outer->outer;
                }
                if (outer) owner += "@" + outer->package->name();
            } else if (o.package) owner = o.package->name();
            auto& row = rows[{script ? "vm" : "linker",cls,owner}];
            ++row.count;
            row.bytes += Linker::instance_bytes(o);
            if (actor && o.is_a(actor)) {
                if (live.count(&o)) ++row.live;
                if (apt::property(&o,"bDeleteMe").flag()) ++row.deleted;
            }
        };
        for (auto* object : lk.objects()) if (object) add(*object,false);
        w.vm().visit_created([&](const Object& o) { add(o,true); });
        const auto clips = animtree_asset_memory(lk);
        const auto* audio = audio_instance();
        const auto graph = lk.memory_report();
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
