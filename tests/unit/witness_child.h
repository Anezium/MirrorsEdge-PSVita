#pragma once
#include "test.h"
#include <cstdlib>
#include <string>
#ifdef _WIN32
#include <process.h>
#else
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

namespace amrtest {
// Start a fresh recorder, including its process initialization and final footer.
inline int witness_child(const char* test, const std::string& path, const char* mode) {
    const auto* old = std::getenv("ME_READ_WITNESS");
    const std::string saved = old ? old : "";
    setenv("ME_READ_WITNESS", path.c_str(), 1);
    setenv("ME_TEST_WITNESS_CHILD", mode, 1);
    const auto* exe = amrtest::executable;
    int code = -1;
#ifdef _WIN32
    code = int(_spawnl(_P_WAIT, exe, "witness", test, nullptr));
#else
    pid_t pid;
    char* args[] = {const_cast<char*>(exe), const_cast<char*>(test), nullptr};
    int status;
    if (!posix_spawnp(&pid, exe, nullptr, nullptr, args, environ) &&
        waitpid(pid, &status, 0) == pid && WIFEXITED(status)) code = WEXITSTATUS(status);
#endif
    unsetenv("ME_TEST_WITNESS_CHILD");
    if (saved.empty()) unsetenv("ME_READ_WITNESS");
    else setenv("ME_READ_WITNESS", saved.c_str(), 1);
    return code;
}
} // namespace amrtest
