#include "me_cache_model.h"
#include "core/perf.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <vector>

#ifndef ME_CACHE_MODEL
namespace cache_model {
bool built() { return false; }
void begin() {}
void end() {}
void save(const std::string&, int) {}
}
#else
#include <mach-o/dyld.h>

namespace {
// Cortex-A9: 32 KB, 4 ways, 32-byte lines. The shared second level has 2 MB.
// ME_CACHE_L2_KB tries the part that the other cores leave.
struct Level {
    uint32_t sets = 0, ways = 0;
    std::vector<uint64_t> tags;  // newest first in each set
    void shape(uint32_t bytes, uint32_t w) {
        ways = w;
        sets = bytes / 32 / w;
        tags.assign(size_t(sets) * w, ~0ull);
    }
    bool hit(uint64_t line) {
        uint64_t* set = tags.data() + (line % sets) * ways;
        uint32_t i = 0;
        while (i + 1 < ways && set[i] != line) ++i;
        const bool found = set[i] == line;
        for (; i; --i) set[i] = set[i - 1];
        set[0] = line;
        return found;
    }
};
struct Site {
    uint64_t pc = 0;
    // [collision][accesses, L1 misses, L2 misses]
    std::array<std::array<uint32_t, 3>, 2> count{};
};
struct Model {
    Level l1, l2;
    std::vector<Site> sites = std::vector<Site>(1u << 18);
    std::vector<uint32_t> seen = std::vector<uint32_t>(1u << 20);  // distinct lines of one tick, by hash
    uint32_t tick = 0;
    uint64_t distinct[2]{};
};
Model* model = nullptr;
thread_local bool active = false;

void touch(uintptr_t address, unsigned size, uint64_t pc) {
    Model& m = *model;
    const bool collision = amr::perf::root_tick && (amr::perf::root_tick->active & (1u << amr::perf::RootCollision));
    Site* site = &m.sites[(pc * 0x9e3779b97f4a7c15ull) >> 46];
    while (site->pc != pc) {
        if (!site->pc) { site->pc = pc; break; }
        if (++site == m.sites.data() + m.sites.size()) site = m.sites.data();
    }
    auto& count = site->count[collision];
    for (uint64_t line = address >> 5; line <= (address + size - 1) >> 5; ++line) {
        ++count[0];
        if (m.l1.hit(line)) continue;
        ++count[1];
        if (!m.l2.hit(line)) ++count[2];
        // A line that is still in L1 was counted when it came in.
        auto& mark = m.seen[(line * 0x9e3779b97f4a7c15ull) >> 44];
        const uint32_t now = m.tick * 2 + collision;
        if (mark != now) { mark = now; ++m.distinct[collision]; }
    }
}
}

#define SITE (uint64_t(uintptr_t(__builtin_return_address(0)) & 0x7fffffffffffull) - 4)
#define CALLBACKS(kind, bytes) \
    extern "C" void __sanitizer_cov_##kind##bytes(void* p) { \
        if (active) touch(uintptr_t(p), bytes, SITE); \
    }
CALLBACKS(load, 1) CALLBACKS(load, 2) CALLBACKS(load, 4) CALLBACKS(load, 8) CALLBACKS(load, 16)
CALLBACKS(store, 1) CALLBACKS(store, 2) CALLBACKS(store, 4) CALLBACKS(store, 8) CALLBACKS(store, 16)
extern "C" void __sanitizer_cov_8bit_counters_init(char*, char*) {}

namespace cache_model {
bool built() { return true; }
void begin() {
    if (!model) {
        model = new Model;
        const char* kb = std::getenv("ME_CACHE_L2_KB");
        model->l1.shape(32 * 1024, 4);
        model->l2.shape((kb ? unsigned(std::atoi(kb)) : 2048u) * 1024, 8);
    }
    ++model->tick;
    active = true;
}
void end() { active = false; }
void save(const std::string& path, int ticks) {
    if (!model) return;
    std::unique_ptr<FILE, decltype(&std::fclose)> out(std::fopen(path.c_str(), "w"), std::fclose);
    if (!out) throw std::runtime_error("cannot open " + path);
    std::fprintf(out.get(), "slide\t%lx\t%d\t%llu\t%llu\n", static_cast<unsigned long>(_dyld_get_image_vmaddr_slide(0)), ticks,
                 static_cast<unsigned long long>(model->distinct[0]), static_cast<unsigned long long>(model->distinct[1]));
    for (const auto& s : model->sites)
        if (s.pc)
            std::fprintf(out.get(), "%llx\t%u\t%u\t%u\t%u\t%u\t%u\n", static_cast<unsigned long long>(s.pc), s.count[0][0],
                         s.count[0][1], s.count[0][2], s.count[1][0], s.count[1][1], s.count[1][2]);
}
}
#endif
