#pragma once
// pthread-embedded's returning native-thread detach path. Unlike the exit
// variant it lets the kernel entry return normally; the owner still waits and
// deletes the kernel handle. Run only after all entry-local C++ objects die.
#ifdef __vita__
extern "C" int pte_thread_detach_np(void);
#endif
namespace amr {
inline void release_native_tls() {
#ifdef __vita__
    (void)pte_thread_detach_np();
#endif
}
class NativeThreadScope {
public:
    explicit NativeThreadScope(void (*release)() = release_native_tls) : release_(release) {}
    ~NativeThreadScope() { release_(); }
    NativeThreadScope(const NativeThreadScope&) = delete;
    NativeThreadScope& operator=(const NativeThreadScope&) = delete;
private:
    void (*release_)();
};
} // namespace amr
