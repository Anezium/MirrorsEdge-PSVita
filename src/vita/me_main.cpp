#include <cstdio>
#include <exception>
#include <malloc.h>
#include <string>

#include <psp2/io/stat.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>

#include "core/me_runtime.h"

extern "C" {
unsigned int _newlib_heap_size_user = AMR_VITA_HEAP_MIB * 1024u * 1024u;
unsigned int sceUserMainThreadStackSize = 1024u * 1024u;
}

namespace {
constexpr const char* root = "ux0:data/me";

void report(FILE* file, const std::string& line) {
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    const int rc = sceKernelGetFreeMemorySize(&mem);
    const auto heap = mallinfo();
    std::fprintf(file, "%s\nmemory rc=%d user_free=%d cdram_free=%d phycont_free=%d "
                       "heap_used=%u heap_free=%u arena=%u\n",
                 line.c_str(), rc, mem.size_user, mem.size_cdram, mem.size_phycont,
                 unsigned(heap.uordblks), unsigned(heap.fordblks), unsigned(heap.arena));
    std::fflush(file);
}
}  // namespace

int main() {
    sceIoMkdir(root, 0777);
    FILE* file = std::fopen("ux0:data/me/boot.log", "a");
    if (!file) return 1;
    auto log = [file](const std::string& message) { report(file, message); };
    log("MEDG00001 boot v536/43");
    amr::MeRuntime runtime;
    bool ok = false;
    try {
        ok = runtime.boot(root, "FRA", log);
    } catch (const amr::VmError& error) {
        log("VM error: " + error.message);
    } catch (const std::exception& error) {
        log(std::string("exception: ") + error.what());
    }
    log(ok ? "SP00 loaded" : "SP00 failed");
    std::fclose(file);
    if (!ok) return 1;
    // Keep the world resident for sampling until the user exits the title.
    while (true) sceKernelDelayThread(250000);
}
