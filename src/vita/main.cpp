// PS Vita: run the same world scenario as the host amr_world and write the
// measurements to ux0:data/amr/amr.log. Loads the nine packages, links them,
// instantiates their objects, applies Coalesced_INT.bin, adopts the two level
// packages, routes BeginPlay and ticks 900 frames of 1/30 s. No rendering.
//
// Memory reservations. Newlib allocates one fixed memblock for malloc at
// startup; the size comes from this symbol (default 128 MiB in VitaSDK).
// AliceGame.upk alone is 77,112,250 bytes. The app loads the packages with the
// streaming loader (Package::load_file with Mode::kStream): the summary and the
// tables are read at open, and an export body only when a parser asks for it,
// up to the end of its tagged property list. That keeps the whole set at about
// 24 MB of reads and 15 MB of resident bodies instead of 104 MB of raw images,
// so the 256 MiB request is now well above what the load phase needs. The
// bodies are still released once instantiation is done (Package::release_bytes).
// The main thread stack is raised from the SDK default to 1 MiB; linking and
// instantiation recurse and the reservation is cheap next to the heap.
extern "C" {
unsigned int _newlib_heap_size_user = 256u * 1024u * 1024u;
unsigned int sceUserMainThreadStackSize = 1u * 1024u * 1024u;
}

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <exception>
#include <iterator>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include <malloc.h>
#include <psp2/ctrl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>

#include "core/config.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/world.h"

namespace {

constexpr const char* kLogPath = "ux0:data/amr/amr.log";
constexpr const char* kListPath = "ux0:data/amr/packages.txt";
// When this file exists the program exits after logging instead of waiting for
// START. Used by tools/vita3k_run.py: Vita3K only writes a log file to the
// host once the guest closes it.
constexpr const char* kAutoExitPath = "ux0:data/amr/autoexit";
constexpr const char* kPackageDir = "ux0:data/amr/packages/";
constexpr const char* kCoalescedPath = "ux0:data/amr/Coalesced_INT.bin";
constexpr size_t kMaxErrorsShown = 20;

// Used when packages.txt is missing. Same set as the host amr_world runs.
const char* const kDefaultPackages[] = {
    "Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame",
    "Chapter1_L1_P", "Chapter1_L1_Doctor_Ins",
};
const char* const kDefaultLevels[] = {"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};

std::FILE* g_log = nullptr;

void log_line(const char* fmt, ...) {
    if (!g_log) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    size_t len = size_t(n);
    if (len >= sizeof buf) len = sizeof buf - 1;  // truncated by vsnprintf
    std::fwrite(buf, 1, len, g_log);
    std::fputc('\n', g_log);
    std::fflush(g_log);
    // Mirror to stdout: Vita3K copies TTY output into its own log as it happens.
    std::fwrite(buf, 1, len, stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

// sceKernelGetFreeMemorySize reports the kernel memblock counters, which is
// what the heap reservation is carved from. Returns are kept in the log so a
// failed call is visible instead of looking like zero free memory.
void log_kernel_memory(const char* when) {
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    int rc = sceKernelGetFreeMemorySize(&mem);
    log_line("memory %s user_free %d cdram_free %d phycont_free %d rc %d", when,
             mem.size_user, mem.size_cdram, mem.size_phycont, rc);
}

// Newlib heap counters. `uordblks` is the space handed out by malloc, `arena`
// what the memblock currently spans, `fordblks` what is still free in it.
void log_heap(const char* when) {
    const struct mallinfo mi = mallinfo();
    log_line("heap %s arena %llu used %llu free %llu", when,
             static_cast<unsigned long long>(mi.arena),
             static_cast<unsigned long long>(mi.uordblks),
             static_cast<unsigned long long>(mi.fordblks));
}

// Microsecond wall clock of the process (sceKernelGetProcessTimeWide).
unsigned long long now_us() {
    return static_cast<unsigned long long>(sceKernelGetProcessTimeWide());
}

double ms_since(unsigned long long t0) {
    return static_cast<double>(now_us() - t0) / 1000.0;
}

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::vector<std::string> default_packages() {
    std::vector<std::string> list;
    for (const char* n : kDefaultPackages) list.push_back(n);
    return list;
}

std::vector<std::string> read_package_list() {
    std::FILE* f = std::fopen(kListPath, "r");
    if (!f) {
        log_line("packages.txt missing, using the default list");
        return default_packages();
    }
    std::vector<std::string> list;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        std::string name = trim(line);
        if (name.empty() || name[0] == '#') continue;
        if (name.size() > 4 && name.compare(name.size() - 4, 4, ".upk") == 0)
            name.resize(name.size() - 4);
        if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) {
            log_line("ignoring package list entry with a path: %s", name.c_str());
            continue;
        }
        list.push_back(name);
    }
    std::fclose(f);
    if (list.empty()) {
        log_line("packages.txt has no entries, using the default list");
        return default_packages();
    }
    return list;
}

long long file_size(const std::string& path) {
    SceIoStat st{};
    if (sceIoGetstat(path.c_str(), &st) < 0) return -1;
    return static_cast<long long>(st.st_size);
}

void wait_for_start() {
    SceIoStat st{};
    if (sceIoGetstat(kAutoExitPath, &st) >= 0) {
        log_line("autoexit file present, exiting without START");
        return;
    }
    log_line("waiting for START");
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    SceCtrlData pad{};
    bool reported_error = false;
    for (;;) {
        int n = sceCtrlPeekBufferPositive(0, &pad, 1);
        if (n > 0 && (pad.buttons & SCE_CTRL_START)) break;
        if (n < 0 && !reported_error) {
            log_line("sceCtrlPeekBufferPositive failed rc %d, still waiting", n);
            reported_error = true;
        }
        sceKernelDelayThread(100 * 1000);
    }
    log_line("START pressed");
}

// The script-error ranking amr_world prints, same format.
void log_script_errors(const amr::World& world, size_t max_errors) {
    std::vector<std::pair<int, std::string>> errs;
    for (const auto& kv : world.event_errors()) errs.emplace_back(kv.second, kv.first);
    std::sort(errs.rbegin(), errs.rend());
    log_line("script error groups %llu",
             static_cast<unsigned long long>(errs.size()));
    for (size_t i = 0; i < errs.size() && i < max_errors; ++i)
        log_line("  %6d  %s", errs[i].first, errs[i].second.c_str());
}

}  // namespace

int main() {
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir("ux0:data/amr", 0777);
    g_log = std::fopen(kLogPath, "w");
    if (!g_log) return 1;

    log_line("amr vita world");
    log_line("build %s %s", __DATE__, __TIME__);
    log_line("heap newlib_request_bytes %u main_stack_bytes %u", _newlib_heap_size_user,
             sceUserMainThreadStackSize);
    log_line("log %s", kLogPath);
    log_kernel_memory("before");
    log_heap("before");

    std::vector<std::string> names;
    try {
        names = read_package_list();
    } catch (const std::exception& e) {
        log_line("package list: out of memory or I/O error: %s", e.what());
        names = default_packages();
    }
    log_line("package list %llu entries", static_cast<unsigned long long>(names.size()));

    std::vector<std::string> levels(std::begin(kDefaultLevels), std::end(kDefaultLevels));
    for (const std::string& level : levels) {
        if (std::find(names.begin(), names.end(), level) == names.end())
            log_line("warning: level package %s is not in the package list", level.c_str());
    }

    amr::Linker linker;
    int loaded = 0;
    int failed = 0;

    unsigned long long t_load = now_us();
    for (const std::string& name : names) {
        const std::string path = std::string(kPackageDir) + name + ".upk";
        const long long size = file_size(path);
        std::string err;
        std::unique_ptr<amr::Package> pkg;

        const unsigned long long t0 = now_us();
        try {
            pkg = amr::Package::load_file(path, amr::Package::Mode::kStream, &err);
        } catch (const std::bad_alloc&) {
            log_line("package %-24s load failed: out of memory", name.c_str());
            ++failed;
            continue;
        } catch (const std::exception& e) {
            err = e.what();
        }
        const unsigned long long load_us = now_us() - t0;

        if (!pkg) {
            log_line("package %-24s load failed file_size %lld load_us %llu error %s",
                     name.c_str(), size, load_us, err.c_str());
            ++failed;
            continue;
        }

        const amr::PackageSummary& s = pkg->summary();
        log_line("package %-24s file_size %lld load_us %llu v%d/%d engine %d cooker %d "
                 "names %llu imports %llu exports %llu heap_used %llu",
                 name.c_str(), size, load_us, s.version, s.licensee, s.engine_version,
                 s.cooker_version, static_cast<unsigned long long>(pkg->name_map().size()),
                 static_cast<unsigned long long>(pkg->imports().size()),
                 static_cast<unsigned long long>(pkg->exports().size()),
                 static_cast<unsigned long long>(mallinfo().uordblks));
        linker.add_package(std::move(pkg));
        ++loaded;
    }
    log_line("phase load: %.1f ms, %d packages loaded %d failed", ms_since(t_load), loaded, failed);
    log_heap("after_load");    if (linker.packages().empty()) {
        log_line("no package loaded, stopping before link");
        log_line("script error groups 0");
        wait_for_start();
        std::fclose(g_log);
        sceKernelExitProcess(1);
        return 1;
    }

    // Link.
    unsigned long long t_phase = now_us();
    bool link_ok = false;
    std::string link_err;
    try {
        link_ok = linker.link();
    } catch (const std::bad_alloc&) {
        link_err = "out of memory";
    } catch (const std::exception& e) {
        link_err = e.what();
    }
    const double link_ms = ms_since(t_phase);
    const amr::LinkStats& st = linker.stats();
    const int linked_objects =
        linker.objects().empty() ? 0 : int(linker.objects().size() - 1);

    log_line("link: %.1f ms, %d objects", link_ms, linked_objects);
    log_line("link result %s%s%s", link_ok ? "ok" : "failed", link_err.empty() ? "" : ": ",
             link_err.c_str());
    log_line("exports %d imports %d unresolved %d synthesized %d", st.exports, st.imports,
             st.imports_unresolved, st.imports_synthesized);
    log_line("fields parsed %d failed %d (classes %d states %d functions %d)",
             st.fields_parsed, st.fields_failed, st.classes, st.states, st.functions);
    log_line("bytecode: %d structs, %d exact, %d failed; %lld B disk -> %lld B memory",
             st.scripts, st.scripts_ok, st.scripts_failed,
             static_cast<long long>(st.script_bytes_disk),
             static_cast<long long>(st.script_bytes_mem));
    log_line("native indices: %llu",
             static_cast<unsigned long long>(linker.natives_by_index().size()));
    log_line("errors %llu", static_cast<unsigned long long>(linker.errors().size()));
    size_t shown = 0;
    for (const std::string& e : linker.errors()) {
        if (shown++ >= kMaxErrorsShown) break;
        log_line("  ! %s", e.c_str());
    }
    if (linker.errors().size() > kMaxErrorsShown)
        log_line("  ... %llu more",
                 static_cast<unsigned long long>(linker.errors().size() - kMaxErrorsShown));
    log_heap("after_link");
    if (!link_ok) {
        log_line("link failed, stopping before instantiate");
        log_line("script error groups 0");
        wait_for_start();
        std::fclose(g_log);
        sceKernelExitProcess(1);
        return 1;
    }

    // Instantiate every object's property storage.
    t_phase = now_us();
    amr::InstanceStats ist;
    bool inst_ok = false;
    std::string inst_err;
    try {
        inst_ok = amr::instantiate_all(linker, &ist);
    } catch (const std::bad_alloc&) {
        inst_err = "out of memory";
    } catch (const std::exception& e) {
        inst_err = e.what();
    }
    const double inst_ms = ms_since(t_phase);
    log_line("instantiate: %.1f ms, %d objects (%d cdos, %d archetypes, %d struct defaults)",
             inst_ms, ist.objects, ist.cdos, ist.archetypes, ist.struct_defaults);
    log_line("tags parsed %d failed %d; unknown props %d, size mismatch %d, type mismatch %d, "
             "unsupported %d, failures %d%s%s",
             ist.tags_parsed, ist.tags_failed, ist.unknown_props, ist.size_mismatch,
             ist.type_mismatch, ist.unsupported_props, ist.failures,
             inst_err.empty() ? "" : ", error ", inst_err.c_str());
    log_line("instantiate result %s", inst_ok && inst_err.empty() ? "ok" : "failed");
    for (const auto& kv : ist.mismatch) log_line("  ! mismatch %s x%d", kv.first.c_str(), kv.second);
    for (const auto& kv : ist.type_mismatch_pairs)
        log_line("  ! tag type %s x%d", kv.first.c_str(), kv.second);
    log_heap("after_instantiate");
    {
        unsigned long long files = 0, io = 0, tables = 0, bodies = 0, export_bytes = 0,
                           export_read = 0;
        unsigned long long exports = 0, opened = 0;
        for (const auto& p : linker.packages()) {
            files += p->file_size();
            io += p->file_bytes_read();
            tables += p->table_bytes_read();
            export_bytes += p->export_bytes_total();
            export_read += p->export_bytes_read();
            exports += static_cast<unsigned long long>(p->exports().size());
            opened += static_cast<unsigned long long>(p->exports_read());
            for (size_t e = 0; e < p->exports().size(); ++e)
                bodies += static_cast<unsigned long long>(p->body_bytes_loaded(e));
        }
        log_line("package reads: mode %s, files %llu B, read %llu B (summary+tables %llu B, "
                 "bodies %llu B)",
                 amr::Package::mode_name(amr::Package::default_mode()), files, io, tables, bodies);
        log_line("export bodies resident %llu B of %llu B; exports opened %llu of %llu",
                 bodies, export_bytes, opened, exports);
        (void)export_read;
    }
    if (!inst_ok || !inst_err.empty()) {
        log_line("instantiate failed, stopping before config");
        log_line("script error groups 0");
        wait_for_start();
        std::fclose(g_log);
        sceKernelExitProcess(1);
        return 1;
    }

    // Config: the coalesced container holds both the ini and the .int files.
    t_phase = now_us();
    amr::ConfigDb cfg;
    std::string cfg_err;
    bool cfg_loaded = false;
    try {
        cfg_loaded = amr::load_coalesced(kCoalescedPath, &cfg, &cfg_err);
    } catch (const std::bad_alloc&) {
        cfg_err = "out of memory";
    } catch (const std::exception& e) {
        cfg_err = e.what();
    }
    const double cfg_load_ms = ms_since(t_phase);
    log_line("config load: %.1f ms, %llu files %d sections %d keys, result %s%s%s",
             cfg_load_ms, static_cast<unsigned long long>(cfg.files.size()), cfg.sections,
             cfg.keys,
             cfg_loaded ? "ok" : "failed", cfg_err.empty() ? "" : ": ", cfg_err.c_str());
    if (cfg_loaded) {
        t_phase = now_us();
        amr::ConfigStats cst;
        std::string apply_err;
        try {
            cst = amr::apply_config(linker, cfg, cfg);
        } catch (const std::bad_alloc&) {
            apply_err = "out of memory";
        } catch (const std::exception& e) {
            apply_err = e.what();
        }
        const double cfg_ms = ms_since(t_phase);
        log_line("config: %.1f ms, %d classes (%d with config, %d with localized, %d with a "
                 "section, %d without a file)",
                 cfg_ms, cst.classes, cst.classes_with_config, cst.classes_with_localized,
                 cst.classes_with_section, cst.classes_without_file);
        log_line("config values: applied %d, inherited %d, no value %d, localized %d "
                 "(inherited %d, no value %d); import failures %d, missing objects %d%s%s",
                 cst.props_applied, cst.props_inherited, cst.props_no_value, cst.localized_applied,
                 cst.localized_inherited, cst.localized_no_value, cst.import_failed,
                 cst.objects_missing, apply_err.empty() ? "" : ", error ", apply_err.c_str());
        for (const auto& kv : cst.failed)
            log_line("  ! config %s x%d: %s", kv.first.c_str(), kv.second,
                     cst.failed_example.count(kv.first) ? cst.failed_example.at(kv.first).c_str() : "");
    } else {
        log_line("config skipped, class defaults keep their package values");
    }
    log_heap("after_config");

    // The streamed bodies are no longer read: linking transcoded the bytecode
    // and instantiation copied the property values. Free them and close the
    // nine package files before the world starts so the heap holds only live
    // data.
    {
        const unsigned long long before_used = mallinfo().uordblks;
        t_phase = now_us();
        for (const auto& p : linker.packages()) p->release_bytes();
        const double free_ms = ms_since(t_phase);
        const unsigned long long after_used = mallinfo().uordblks;
        log_line("release package bodies: %.1f ms, heap used %llu -> %llu",
                 free_ms, before_used, after_used);
    }
    log_heap("after_release");

    // World: same calls as the host amr_world.
    amr::Vm vm(linker);
    vm.register_core_natives();
    amr::World world(linker, vm);
    world.register_natives();
    amr::register_engine_actor_natives(vm, world);
    std::string adopt_err;
    t_phase = now_us();
    bool adopted = false;
    try {
        adopted = world.adopt_levels(levels, &adopt_err);
    } catch (const std::bad_alloc&) {
        adopt_err = "out of memory";
    } catch (const std::exception& e) {
        adopt_err = e.what();
    }
    log_line("adopt levels: %.1f ms, result %s%s%s", ms_since(t_phase),
             adopted ? "ok" : "failed", adopt_err.empty() ? "" : ": ", adopt_err.c_str());
    if (!adopted) {
        log_line("adopt_levels failed, stopping before BeginPlay");
        log_line("script error groups 0");
        wait_for_start();
        std::fclose(g_log);
        sceKernelExitProcess(1);
        return 1;
    }
    log_line("level actors %llu, WorldInfo %s",
             static_cast<unsigned long long>(world.actors().size()),
             world.world_info()->path().c_str());
    log_heap("after_adopt");

    unsigned long long t0 = now_us();
    bool bp_ok = true;
    try {
        world.begin_play();
    } catch (const std::bad_alloc&) {
        log_line("begin play: out of memory");
        bp_ok = false;
    } catch (const amr::VmError& e) {
        log_line("begin play: script error %s", e.message.c_str());
        bp_ok = false;
    } catch (const std::exception& e) {
        log_line("begin play: exception %s", e.what());
        bp_ok = false;
    }
    const unsigned long long steps_bp = vm.stats().steps;    log_line("begin play: %.1f ms, %llu steps, %llu actors live", ms_since(t0), steps_bp,
             static_cast<unsigned long long>(world.actors().size()));
    log_heap("after_beginplay");
    if (!bp_ok) {
        log_line("begin play failed, stopping before the tick loop");
        log_line("script error groups 0");
        wait_for_start();
        std::fclose(g_log);
        sceKernelExitProcess(1);
        return 1;
    }

    const int ticks = 900;
    const float dt = 1.f / 30.f;
    std::vector<double> tick_ms;
    tick_ms.reserve(size_t(ticks));
    double tick_total_ms = 0.0;
    int ticks_done = 0;
    bool ticks_ok = true;
    try {
        for (int i = 0; i < ticks; ++i) {
            const unsigned long long ti = now_us();
            world.tick(dt);
            const double ms = static_cast<double>(now_us() - ti) / 1000.0;
            tick_ms.push_back(ms);
            tick_total_ms += ms;
            ++ticks_done;
        }
    } catch (const std::bad_alloc&) {
        log_line("tick %d of %d: out of memory", ticks_done, ticks);
        ticks_ok = false;
    } catch (const amr::VmError& e) {
        log_line("tick %d of %d: script error %s", ticks_done, ticks, e.message.c_str());
        ticks_ok = false;
    } catch (const std::exception& e) {
        log_line("tick %d of %d: exception %s", ticks_done, ticks, e.what());
        ticks_ok = false;
    }
    if (ticks_done != ticks) log_line("tick loop stopped after %d of %d ticks", ticks_done, ticks);
    const unsigned long long steps_ticks = vm.stats().steps - steps_bp;
    log_line("%d ticks of %.4f s: %.1f ms total, %.3f ms per tick, %llu steps per tick", ticks_done,
             dt, tick_total_ms, ticks_done ? tick_total_ms / ticks_done : 0.0,
             static_cast<unsigned long long>(ticks_done ? steps_ticks / uint64_t(ticks_done) : 0));

    std::vector<double> sorted = tick_ms;
    std::sort(sorted.begin(), sorted.end());
    if (!sorted.empty()) {
        const double median = sorted[sorted.size() / 2];
        log_line("tick ms min %.3f median %.3f max %.3f", sorted.front(), median, sorted.back());
    }

    int in_state = 0, running_code = 0, with_timers = 0;
    for (amr::Object* a : world.actors()) {
        amr::StateFrame& sf = vm.state_of(a);
        if (sf.state) ++in_state;
        if (sf.code_offset >= 0 || sf.latent) ++running_code;
        amr::Property* tp = world.prop("Timers");
        if (tp && reinterpret_cast<amr::ScriptArray*>(a->props + tp->offset)->num > 0)
            ++with_timers;
    }
    log_line("actors %llu: in a state %d, state code pending %d, with timers %d; game time %.3f s",
             static_cast<unsigned long long>(world.actors().size()), in_state, running_code,
             with_timers, world.time());

    log_script_errors(world, 40);
    log_line("vm log lines %llu", static_cast<unsigned long long>(vm.log().size()));
    for (size_t i = 0; i < vm.log().size() && i < 15; ++i)
        log_line("  | %s", vm.log()[i].c_str());
    log_line("vm calls %llu native calls %llu max depth %d",
             static_cast<unsigned long long>(vm.stats().calls),
             static_cast<unsigned long long>(vm.stats().native_calls), vm.stats().max_depth);

    log_kernel_memory("after");
    log_heap("after");
    log_line("objects %d, packages loaded %d failed %d", linked_objects, loaded, failed);

    wait_for_start();
    std::fclose(g_log);
    g_log = nullptr;
    sceKernelExitProcess(0);
    return 0;
}
