#include "test.h"
#include "core/native_thread.h"
#include "core/native_probe.h"
#include "core/scenario.h"
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
using namespace amr;
namespace {
int released = 0, locals_destroyed = 0;
void teardown() { CHECK_EQ(locals_destroyed, 1); ++released; }
struct Local { ~Local() { ++locals_destroyed; } };
struct Probe {
    int* destroyed;
    ~Probe() { ++*destroyed; }
};
struct Ops {
    std::string fail;
    std::vector<std::string> calls, failures;
    Probe* argument = nullptr;
    bool ended = false;
    int create() { return fail == "create" ? -1 : 7; }
    int start(int, Probe** p) { if (fail == "start") return -2; argument = *p; return 0; }
    int wait(int) { if (fail == "wait") return -3; ended = true; return 0; }
    int remove(int) { CHECK(ended || fail == "start"); return fail == "delete" ? -4 : 0; }
    void result(const char* op, int rc) { calls.push_back(op); if (rc < 0) failures.push_back(op); }
    bool isolated(const Probe&) { return fail != "isolation"; }
};
}
TEST(native_thread_teardown_after_locals_on_return_and_exception) {
    for (bool throws : {false, true}) {
        released = locals_destroyed = 0;
        std::thread worker([=] {
            try {
                NativeThreadScope cleanup(teardown);
                Local local;
                if (throws) throw std::runtime_error("test");
            } catch (const std::runtime_error&) {}
        });
        worker.join();
        CHECK_EQ(released, 1); CHECK_EQ(locals_destroyed, 1);
    }
}
TEST(native_probe_logs_all_rc_and_retains_argument_after_failed_wait) {
    for (const char* failure : {"", "create", "start", "wait", "delete", "isolation"}) {
        int destroyed = 0; Ops ops; ops.fail = failure;
        const bool ok = run_native_probe(std::unique_ptr<Probe>(new Probe{&destroyed}), ops);
        CHECK_EQ(ok, ops.fail.empty());
        if (ops.fail == "wait") {
            CHECK_EQ(destroyed, 0); CHECK(!ops.ended);
            CHECK(ops.calls.back() == "wait");
            // Simulate eventual process/thread termination, then reclaim test storage.
            ops.ended = true; delete ops.argument;
        }
        CHECK_EQ(destroyed, 1);
        CHECK_EQ(ops.failures.size(), ops.fail.empty() || ops.fail == "isolation" ? 0u : 1u);
        if (ops.fail.empty() || ops.fail == "delete" || ops.fail == "isolation") {
            CHECK_EQ(ops.calls.size(), 4u);
            CHECK(ops.calls == std::vector<std::string>({"create", "start", "wait", "delete"}));
        }
    }
}
TEST(native_loader_cycle_config_is_opt_in_and_bounded) {
    RunConfig config; std::string error;
    CHECK_EQ(config.loader_cycles, 0);
    CHECK(parse_run_config("loader_cycles 50\n", &config, &error));
    CHECK_EQ(config.loader_cycles, 50);
    CHECK(!parse_run_config("loader_cycles 51\n", &config, &error));
    CHECK(!parse_run_config("loader_cycles -1\n", &config, &error));
}
