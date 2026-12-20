#include "me_navigation.h"

#include "linker.h"
#include "world.h"

#include <algorithm>
#include <cstdint>

namespace amr {
namespace {
// A package can omit an intra-level next reference where a streamed chain
// was stripped (Edge_p). The v536 ULevel footer preserves the first and last
// nodes even then. Its last array contains the cross-level actor references.
Object* level_list_start(Object* level, const std::vector<Object*>& starts,
                         const std::unordered_set<Object*>& nodes) {
    auto& pkg = *level->package;
    if (level->export_index < 0 || size_t(level->export_index) >= pkg.exports().size()) return nullptr;
    const auto& ex = pkg.exports()[level->export_index];
    if (ex.serial_size < 20 || ex.serial_offset < 0) return nullptr;
    const size_t words = std::min(size_t(ex.serial_size / 4), 5 + pkg.exports().size());
    std::vector<uint8_t> footer(words * 4);
    if (!pkg.read_range(uint64_t(ex.serial_offset) + ex.serial_size - footer.size(),
                        footer.data(), footer.size())) return nullptr;
    for (size_t count = 0; count <= words - 5; ++count) {
        Reader r(footer.data() + (words - 5 - count) * 4, 20, false);
        const int32_t first = r.i32(), last = r.i32();
        r.skip(8);  // cover list endpoints
        if (r.i32() != int32_t(count) || first <= 0 || last <= 0) continue;
        for (auto* start : starts) {
            if (start->export_index + 1 != first) continue;
            for (auto* end : nodes)
                if (end->export_index + 1 == last) return start;
        }
    }
    return nullptr;
}
}  // namespace

void me_link_navigation(World& w, Object* level, const std::vector<Object*>& actors) {
    if (!level || !level->package || !level->package->summary().is_me()) return;
    auto* nav = w.linker().find_class("Engine.NavigationPoint");
    if (!nav || !w.world_info()) return;
    std::unordered_set<Object*> nodes, incoming;
    for (auto* a : actors) {
        if (!a || a->outer != level || !a->is_a(nav) || !w.is_live(a)) continue;
        nodes.insert(a);
        if (auto* next = w.get_object(a, "nextNavigationPoint")) incoming.insert(next);
    }
    if (nodes.empty()) return;
    std::vector<Object*> starts;
    for (auto* a : actors)
        if (nodes.count(a) && !incoming.count(a)) starts.push_back(a);
    if (starts.empty()) return;
    if (starts.size() > 1) {
        auto* head = level_list_start(level, starts, nodes);
        auto first = std::find(starts.begin(), starts.end(), head);
        if (first != starts.end()) std::iter_swap(starts.begin(), first);
    }

    // PC 00B82C80 prepends each new level. Preserve the cooked links inside
    // a level, including the order consumed by the AI manager's rolling scan.
    auto* old = w.get_object(w.world_info(), "NavigationPointList");
    // A streaming notification can also append non-navigation actors
    // to an already mounted level. Never prepend its list twice.
    for (auto* p = old; p; p = w.get_object(p, "nextNavigationPoint"))
        if (p->outer == level) return;
    Object* tail = nullptr;
    for (auto* start : starts) {
        if (!nodes.count(start)) continue;
        if (tail) w.set_object(tail, "nextNavigationPoint", start);
        for (auto* p = start; nodes.erase(p); p = w.get_object(p, "nextNavigationPoint")) tail = p;
    }
    if (tail) {
        w.set_object(tail, "nextNavigationPoint", old);
        w.set_object(w.world_info(), "NavigationPointList", starts.front());
    }
}

void me_unlink_navigation(World& w, const std::unordered_set<Object*>& removed) {
    if (!w.world_info() || removed.empty()) return;
    // 00B82D20. Unlink before VM reference cleanup would cut the chain
    // shared by the remaining levels. A batch can span several levels.
    auto* owner = w.world_info();
    const char* field = "NavigationPointList";
    for (auto* p = w.get_object(owner, field); p;) {
        auto* next = w.get_object(p, "nextNavigationPoint");
        if (removed.count(p)) {
            w.set_object(owner, field, next);
        } else {
            owner = p;
            field = "nextNavigationPoint";
        }
        p = next;
    }
}
}  // namespace amr
