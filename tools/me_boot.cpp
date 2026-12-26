#include "core/vfs.h"
#include <algorithm>
#include <cinttypes>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string_view>
#ifdef __linux__
#include <malloc.h>
#include <sys/resource.h>
#endif

#include "core/activation_timing.h"
#include "core/body_blob.h"
#include "core/cache_hash.h"
#include "core/me_runtime.h"
#include "core/props.h"

namespace {
using namespace amr;

// Compare two boots on the same host without hashing addresses or heap slack.
// The checkpoint writer omits delegates/interfaces and limits array lengths.
struct BootDigest {
    Sha256 hash;
    template<class T> void add(T v) { hash.update(&v, sizeof v); }
    void ref(const Object* o) { add(o ? o->id : 0u); }
    void bytes(const void* data, size_t n) {
        add(uint64_t(n));
        if (n) hash.update(data, n);
    }
    void fields(const Struct* type, const uint8_t* data) {
        if (!type || !data) return;
        for (auto* p : type->all_props) {
            ref(p);
            for (int i = 0; i < p->array_dim; ++i)
                element(p, data + p->offset + size_t(i) * prop_element_stride(p));
        }
    }
    void element(const Property* p, const uint8_t* v) {
        switch (p->pk) {
        case PropKind::Str: case PropKind::Array: {
            ScriptArray a;
            std::memcpy(&a, v, sizeof a);
            if (p->pk == PropKind::Str) { bytes(a.data, a.num); break; }
            add(a.num);
            auto* inner = prop_inner(p);
            for (int i = 0; i < a.num; ++i)
                element(inner, static_cast<const uint8_t*>(a.data) + size_t(i) * prop_element_stride(inner));
            break;
        }
        case PropKind::Struct: fields(prop_struct_type(p), v); break;
        case PropKind::Object: case PropKind::Component: case PropKind::Class:
        case PropKind::Interface: case PropKind::Delegate: {
            Object* target;
            std::memcpy(&target, v, sizeof target);
            ref(target);
            if (p->pk == PropKind::Delegate) hash.update(v + offsetof(ScriptDelegate, function), sizeof(Name));
            break;
        }
        default: hash.update(v, prop_element_stride(p)); break;
        }
    }
    std::string run(const Linker& linker) {
        for (size_t i = 0; i < names().size(); ++i) {
            const auto& text = names().text(uint32_t(i));
            bytes(text.data(), text.size());
        }
        for (const auto& p : linker.packages()) {
            for (int i = 1; i <= p->summary().import_count; ++i) ref(linker.resolve(p.get(), -i));
            for (int i = 1; i <= p->summary().export_count; ++i) ref(linker.resolve(p.get(), i));
        }
        for (const Object* o : linker.objects()) {
            ref(o);
            if (!o) continue;
            add(o->kind); add(o->name); add(o->flags);
            ref(o->outer); ref(o->cls); ref(o->archetype);
            if (const auto* s = dynamic_cast<const Struct*>(o)) {
                ref(s->super);
                bytes(s->script.data(), s->script.size());
            }
            if (const auto* ss = dynamic_cast<const ScriptStruct*>(o); ss && !ss->defaults.empty())
                fields(ss, ss->defaults.data());
            add(o->props_size);
            fields(o->cls, o->props);
        }
        return sha256_hex(hash.digest());
    }
};

// Take splits at the real MeRuntime boundaries, not in a copy of its pipeline.
struct Profile {
    IoCounters initial = io_counters(), last = initial;
    uint64_t start = activation_clock(), previous = start, heap_max = 0;

    void split(const char* stage, uint64_t nested = 0) {
        const auto now = activation_clock();
        const auto io = io_delta(last);
        last = io_counters();
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
        const auto m = mallinfo2();
        heap_max = std::max(heap_max, uint64_t(m.uordblks + m.hblkhd));
#endif
        std::printf("stage=%s wall_us=%" PRIu64 " nested_us=%" PRIu64 " reads=%" PRIu64
                    " disk=%" PRIu64 " seek_read_us=%" PRIu64 " jumps=%" PRIu64 "\n",
                    stage, now - previous, nested, io.reads, io.disk_bytes, io.read_us, io.jump_reads);
        previous = now;
    }
    void mark(std::string_view line, const Linker::BootTiming& timing) {
        if (line.find("config sources=") == 0) split("ini");
        else if (line.find("stream tables=") == 0) split("tables");
        else if (line.find("link exports=") == 0) split("link", timing.transcode_us);
        else if (line.find("CDO applied=") == 0) split("defaults", timing.apply_config_us);
        else if (line.find("instances=") == 0) split("instances");
        else if (line.find("IO reads=") == 0) split("release");
    }
    void finish(const Linker& linker) {
        split("vm");
        const auto io = io_delta(initial);
        long rss = 0;
#ifdef __linux__
        rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) == 0) rss = usage.ru_maxrss;
#endif
        std::printf("boot_us=%" PRIu64 " mean_read=%.2f heap_sample_max=%" PRIu64 " rss_peak_kib=%ld histogram=%s\n",
                    previous - start, io.reads ? double(io.disk_bytes) / io.reads : 0,
                    heap_max, rss, io_histogram(io).c_str());
        const auto b = body_blob_counters();
        std::printf("amb1=%" PRIu64 " bodies=%" PRIu64 " decode_cpu_us=%" PRIu64 " misses=%s\n",
                    b.used, b.bodies, b.decode_us[0] + b.decode_us[1] + b.decode_us[2], b.misses.c_str());
        std::printf("graph_sha256=%s\n", BootDigest{}.run(linker).c_str());
    }
};
}  // namespace

int main(int argc, char** argv) {
    const bool profile = argc > 1 && std::strcmp(argv[argc - 1], "--profile") == 0;
    if (profile) --argc;
    if (argc < 2 || argc > 3) {
        std::fprintf(stderr, "usage: me_boot <data root> [INT|FRA] [--profile]\n");
        return 2;
    }
    const auto base = std::string(argv[1])+"/base.mepak";
    if (amr::vfs::exists(base) && !amr::vfs::mount_pack(base,argv[1])) return 1;
    amr::MeRuntime runtime;
    runtime.linker.boot_timing.enabled = profile;
    Profile times;
    const bool ok = runtime.boot(argv[1], argc > 2 ? argv[2] : "FRA", [&](const std::string& line) {
        if (profile) times.mark(line, runtime.linker.boot_timing);
        std::puts(line.c_str());
    });
    int n = 0;
    for (const auto& pair : runtime.applied.missing_objects) {
        if (n++ == 10) break;
        std::printf("missing %dx %s\n", pair.second, pair.first.c_str());
    }
    if (!ok) return 1;
    // Independent checks against the unmodified 41238 inputs, not runtime
    // constants: the configuration may be edited on the target.
    const auto& stats = runtime.linker.stats();
    if (stats.exports != 116490 || stats.imports != 4717 || stats.scripts_ok != 11820 ||
        runtime.instances.cdos != 2086 || runtime.instances.objects != 62417 ||
        runtime.instances.tags_parsed != 475176 || runtime.applied.props_applied != 1500 ||
        runtime.config.sources !=
            (argc > 2 && amr::NameTable::lower(argv[2]) == "int" ? 89 : 140)) {
        std::fprintf(stderr, "unexpected GOG 41238 closure or config tree\n");
        return 1;
    }
    struct Expected { const char* type; const char* name; float value; };
    for (auto check : {Expected{"TdGame.TdMove_Jump", "BaseJumpZ", 630.0f},
                       Expected{"TdGame.TdMove_MeleeCrouch", "MeleeDamage", 33.5f}}) {
        auto* cls = runtime.linker.find_class(check.type);
        auto* prop = cls ? cls->find_prop(amr::names().make(check.name)) : nullptr;
        if (!prop || prop->pk != amr::PropKind::Float || !cls->cdo || !cls->cdo->props) return 1;
        float value;
        std::memcpy(&value, cls->cdo->props + prop->offset, sizeof value);
        if (value != check.value) {
            std::fprintf(stderr, "unexpected CDO %s.%s: %g\n", check.type, check.name, value);
            return 1;
        }
    }
    if (profile) times.finish(runtime.linker);
    return 0;
}
