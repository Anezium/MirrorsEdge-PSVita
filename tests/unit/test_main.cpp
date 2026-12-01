#include <cstdio>
#include <cstring>

#include "test.h"

namespace amrtest {
std::vector<Case>& registry() {
    static std::vector<Case> r;
    return r;
}
int g_failures = 0;
}  // namespace amrtest

int main(int argc, char** argv) {
    // Unbuffered: a crash mid-suite must show its own PASS/FAIL site instead
    // of losing the last buffered block of output.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int run = 0, failed_cases = 0;
    for (auto& c : amrtest::registry()) {
        if (filter && !std::strstr(c.name, filter)) continue;
        int before = amrtest::g_failures;
        c.fn();
        ++run;
        bool ok = amrtest::g_failures == before;
        if (!ok) ++failed_cases;
        std::printf("%s %s\n", ok ? "PASS" : "FAIL", c.name);
    }
    std::printf("%d cases, %d failed, %d checks failed\n", run, failed_cases, amrtest::g_failures);
    return failed_cases ? 1 : 0;
}
