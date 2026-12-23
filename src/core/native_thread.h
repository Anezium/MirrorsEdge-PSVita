#pragma once
#ifdef __vita__
#include <cstdlib>
#include <psp2/kernel/threadmgr.h>
#include <pthread.h>
#include <vitasdk/utils.h>

// The Vita pthread-embedded OS layer exports these but omits their prototypes
// from the public header. pte_osInit returns PTE_OS_OK (0) on success.
extern "C" int pte_osInit(void);
extern "C" int pte_thread_detach_np(void);

namespace amr {
// For a wait of a fraction of a millisecond. A yield alone would not let a thread of lower priority run.
inline void short_wait() { sceKernelDelayThread(20); }
}
#else
#include <thread>

namespace amr {
inline void short_wait() { std::this_thread::yield(); }
}
#endif

namespace amr {
namespace detail {
template<class Self>
bool attach_native_pte(void* const* slot, int (*initialize)(), Self self) {
    // The implicit pthread handle made by pthread_self is separate from the
    // Vita OS record used by pte_osThreadDelete. Install the latter first.
    return (*slot || initialize() == 0) && self();
}
} // namespace detail

inline void attach_native_tls() {
#ifdef __vita__
    auto* slot = static_cast<void* const*>(vitasdk_get_pthread_data(0));
    // Fail closed on allocation failure: a worker that silently returns here
    // could strand an owner waiting for it to service a queue.
    if (!detail::attach_native_pte(slot, pte_osInit, pthread_self)) std::abort();
#endif
}

// Run after all entry-local C++ objects die. The Vita port dispatches TSD
// destructors, frees TLS and newlib state, and attempts a kernel deletion.
// The running thread cannot be deleted here. Its owner still waits and deletes.
inline void release_native_tls() {
#ifdef __vita__
    (void)pte_thread_detach_np();
#endif
}

class NativeThreadScope {
public:
    NativeThreadScope() : NativeThreadScope(release_native_tls) { attach_native_tls(); }
    explicit NativeThreadScope(void (*release)()) : release_(release) {}
    ~NativeThreadScope() { release_(); }
    NativeThreadScope(const NativeThreadScope&) = delete;
    NativeThreadScope& operator=(const NativeThreadScope&) = delete;
private:
    void (*release_)();
};
} // namespace amr
