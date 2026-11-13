// PS Vita M0 probe: link the unpacked packages on the console and write the
// measurements to ux0:data/amr/amr.log. No rendering and no deployment.
//
// Memory reservations. Newlib allocates one fixed memblock for malloc at
// startup; the size comes from this symbol (default 128 MiB in VitaSDK).
// AliceGame.upk alone is 77,112,250 bytes and every package stays resident, so
// the probe asks for 256 MiB. That is the size used by several published Vita
// ports, and the extended-memory attribute in param.sfo (ATTRIBUTE2=12) is the
// community convention for raising the application budget from the normal
// 256 MiB to 365 MiB (reported, not in the SDK headers). The main thread
// stack is raised from the SDK default to 1 MiB; linking is recursive and the
// reservation is cheap next to the heap.
extern "C" {
unsigned int _newlib_heap_size_user = 256u * 1024u * 1024u;
unsigned int sceUserMainThreadStackSize = 1u * 1024u * 1024u;
}

#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include <psp2/ctrl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>

#include "core/linker.h"

namespace {

constexpr const char* kLogPath = "ux0:data/amr/amr.log";
constexpr const char* kListPath = "ux0:data/amr/packages.txt";
// When this file exists the probe exits after logging instead of waiting for
// START. Used by tools/vita3k_run.py: Vita3K only writes a log file to the
// host once the guest closes it.
constexpr const char* kAutoExitPath = "ux0:data/amr/autoexit";
constexpr const char* kPackageDir = "ux0:data/amr/packages/";
constexpr size_t kMaxErrorsShown = 20;

// Used when packages.txt is missing. Same set as the host amr_inspect runs.
const char* const kDefaultPackages[] = {
    "Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame",
};

std::FILE* g_log = nullptr;

void log_line(const char* fmt, ...) {
    if (!g_log) return;
    char buf[512];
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
void log_memory(const char* when) {
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    int rc = sceKernelGetFreeMemorySize(&mem);
    log_line("memory %s user_free %d cdram_free %d phycont_free %d rc %d", when,
             mem.size_user, mem.size_cdram, mem.size_phycont, rc);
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

}  // namespace

int main() {
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir("ux0:data/amr", 0777);
    g_log = std::fopen(kLogPath, "w");
    if (!g_log) return 1;

    log_line("amr vita probe");
    log_line("build %s %s", __DATE__, __TIME__);
    log_line("heap newlib_request_bytes %u main_stack_bytes %u", _newlib_heap_size_user,
             sceUserMainThreadStackSize);
    log_line("log %s", kLogPath);
    log_memory("before");

    std::vector<std::string> names;
    try {
        names = read_package_list();
    } catch (const std::exception& e) {
        log_line("package list: out of memory or I/O error: %s", e.what());
        names = default_packages();
    }
    log_line("package list %llu entries", static_cast<unsigned long long>(names.size()));

    amr::Linker linker;
    int loaded = 0;
    int failed = 0;
    for (const std::string& name : names) {
        const std::string path = std::string(kPackageDir) + name + ".upk";
        const long long size = file_size(path);
        std::string err;
        std::unique_ptr<amr::Package> pkg;

        const SceUInt64 t0 = sceKernelGetProcessTimeWide();
        try {
            pkg = amr::Package::load_file(path, &err);
        } catch (const std::bad_alloc&) {
            log_line("package %-24s load failed: out of memory", name.c_str());
            ++failed;
            continue;
        } catch (const std::exception& e) {
            err = e.what();
        }
        const SceUInt64 t1 = sceKernelGetProcessTimeWide();
        const unsigned long long load_us = static_cast<unsigned long long>(t1 - t0);

        if (!pkg) {
            log_line("package %-24s load failed file_size %lld load_us %llu error %s",
                     name.c_str(), size, load_us, err.c_str());
            ++failed;
            continue;
        }

        const amr::PackageSummary& s = pkg->summary();
        log_line("package %-24s file_size %lld load_us %llu v%d/%d engine %d cooker %d "
                 "names %llu imports %llu exports %llu",
                 name.c_str(), size, load_us, s.version, s.licensee, s.engine_version,
                 s.cooker_version, static_cast<unsigned long long>(pkg->name_map().size()),
                 static_cast<unsigned long long>(pkg->imports().size()),
                 static_cast<unsigned long long>(pkg->exports().size()));
        linker.add_package(std::move(pkg));
        ++loaded;
    }

    if (linker.packages().empty()) {
        log_line("link skipped: no package loaded");
    } else {
        bool ok = false;
        std::string err;
        const SceUInt64 t0 = sceKernelGetProcessTimeWide();
        try {
            ok = linker.link();
        } catch (const std::bad_alloc&) {
            err = "out of memory";
        } catch (const std::exception& e) {
            err = e.what();
        }
        const SceUInt64 t1 = sceKernelGetProcessTimeWide();
        const double ms = static_cast<double>(t1 - t0) / 1000.0;
        const amr::LinkStats& st = linker.stats();
        const size_t objects = linker.objects().empty() ? 0 : linker.objects().size() - 1;

        log_line("link: %.1f ms, %llu objects", ms,
                 static_cast<unsigned long long>(objects));
        log_line("link result %s%s%s", ok ? "ok" : "failed", err.empty() ? "" : ": ",
                 err.c_str());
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
    }

    log_memory("after");
    log_line("packages loaded %d failed %d", loaded, failed);

    wait_for_start();
    std::fclose(g_log);
    g_log = nullptr;
    sceKernelExitProcess(0);
    return 0;
}
