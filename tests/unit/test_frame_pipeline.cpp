#include "test.h"
#include "vita/frame_pipeline.h"
#include <atomic>
#include <stdexcept>
#include <thread>
using amr::vita::FramePipeline;
TEST(frame_pipeline_owner_handoff_and_bounded_slots) {
    FramePipeline p(true);
    const auto game = std::this_thread::get_id();
    auto owner = p.call([] { return std::this_thread::get_id(); });
    CHECK(owner != game);
    int slots[2] = {}, consumed = 0;
    for (int i=1; i<=1000; ++i) {
        p.wait();
        slots[i&1] = i;
        p.submit([&, i] { CHECK(std::this_thread::get_id()==owner); CHECK(slots[i&1]==i); consumed=i; });
    }
    p.wait(); CHECK(consumed==1000);
}
TEST(frame_pipeline_propagates_failure_and_remains_usable) {
    FramePipeline p(true);
    p.submit([] { throw std::runtime_error("render failed"); });
    bool caught=false;
    try { p.wait(); } catch (const std::runtime_error&) { caught=true; }
    CHECK(caught); CHECK(p.call([] { return 42; })==42);
}
TEST(frame_pipeline_off_stays_on_calling_thread) {
    FramePipeline p(false);
    const auto game=std::this_thread::get_id();
    CHECK(p.call([] { return std::this_thread::get_id(); })==game);
    int n=0; p.submit([&] { n=1; }); CHECK(n==1);
}
