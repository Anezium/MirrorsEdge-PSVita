// How long the game thread waited for a lock of the C library: the heap, the open files. All threads share
// them, and they have no priority of their own: a reader that holds one can be off its core meanwhile.
// me_vita links with --wrap=sceKernelLockLwMutex. A lock that is free costs what it did, with no clock read.
#pragma once
#include <cstdint>

namespace amr::vita {

struct LockWaits {
    uint64_t us = 0, heap_us = 0, longest_us = 0;
    unsigned count = 0;
    bool longest_heap = false;
    const char* holder = nullptr;  // of the longest wait, when its number stands in the lock
};

// Call it on the game thread, whose waits it counts from then on.
void count_lock_waits();
// The waits since the last call.
LockWaits take_lock_waits();

}  // namespace amr::vita
