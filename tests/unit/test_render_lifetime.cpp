#include "test.h"
#include "vita/render_lifetime.h"

#include <cstdlib>
#include <string>

namespace {
using namespace amr::vita;

std::vector<std::string> events;
int unmap_rc, free_rc;
void log_error(const char* line) { events.emplace_back(line); }
int unmap(void* base, const char* kind) {
    events.emplace_back(std::string(kind) + static_cast<const char*>(base));
    return unmap_rc;
}
const BlockOps ops{
    [](void* base) { return unmap(base, "memory "); },
    [](void* base) { return unmap(base, "vertex "); },
    [](void* base) { return unmap(base, "fragment "); },
    [](int uid) { events.emplace_back("free " + std::to_string(uid)); return free_rc; }
};

struct Program { void* data = nullptr; };
struct Owner {
    GpuBlock fragment_usse_ring_, patcher_vertex_usse_, patcher_fragment_usse_;
    void *context_host_mem_ = nullptr, *context_ = nullptr, *patcher_ = nullptr;
    Program prog_tex_lit_v_, prog_tex_lit_f_, mirror;

    void free_block(GpuBlock* b) { ops.release(*b, log_error); }
    void shutdown() {
        if (context_) {
            events.emplace_back("finish");
            events.emplace_back("drain");
        }
        if (mirror.data) {
            events.emplace_back("unregister mirror");
            RenderLifetime::release_program(mirror);
        }
        if (prog_tex_lit_v_.data) events.emplace_back("unregister v");
        if (prog_tex_lit_f_.data) events.emplace_back("unregister f");
        RenderLifetime::release(*this, [](void*) { events.emplace_back("destroy patcher"); },
            [this](void*) {
                // GXM can still access hostMem during destruction.
                CHECK(context_host_mem_);
                if (context_host_mem_) *static_cast<volatile char*>(context_host_mem_) = 1;
                events.emplace_back("destroy context");
            });
    }
};

GpuBlock block(int uid, const char* name) {
    return {uid, const_cast<char*>(name), 4096, BlockMap::None, false, name};
}

// Stop at every acquisition boundary, including the two allocated but
// unmapped patcher blocks and host memory without a live context.
bool start(Owner& r, int step) {
    InitRollback<Owner> rollback{&r};
    if (step == 0) return false;
    r.fragment_usse_ring_ = block(0, "amr_fusse");
    if (!r.fragment_usse_ring_.mapped(BlockMap::FragmentUsse, step == 1 ? -1 : 0)) return false;
    if (step == 2) return false;
    r.context_host_mem_ = std::malloc(2048);
    if (step == 3) return false;
    r.context_ = &r;
    if (step == 4) return false;
    r.patcher_vertex_usse_ = block(1, "amr_patch_v");
    if (step == 5) return false;
    r.patcher_fragment_usse_ = block(2, "amr_patch_f");
    if (!r.patcher_vertex_usse_.mapped(BlockMap::VertexUsse, step == 6 ? -1 : 0)) return false;
    if (!r.patcher_fragment_usse_.mapped(BlockMap::FragmentUsse, step == 7 ? -1 : 0)) return false;
    if (step == 8) return false;
    r.patcher_ = &r;
    if (step == 9) return false;
    r.prog_tex_lit_v_.data = std::malloc(380);
    if (step == 10) return false;
    r.prog_tex_lit_f_.data = std::malloc(872);
    if (step == 11) return false;
    r.mirror.data = std::malloc(16);
    if (step == 12) return false;
    rollback.owner = nullptr;
    return true;
}

TEST(render_lifetime_rollback) {
    unmap_rc = free_rc = 0;
    for (int step = 0; step <= 13; ++step) {
        events.clear();
        Owner r;
        const bool ok = start(r, step);
        CHECK(ok == (step == 13));
        if (ok) {
            CHECK(events.empty());
            r.shutdown();
        }
        std::vector<std::string> expected;
        if (step >= 4) expected = {"finish", "drain"};
        if (step >= 12) expected.emplace_back("unregister mirror");
        if (step >= 10) expected.emplace_back("unregister v");
        if (step >= 11) expected.emplace_back("unregister f");
        if (step >= 9) expected.emplace_back("destroy patcher");
        if (step >= 4) expected.emplace_back("destroy context");
        if (step >= 8) expected.emplace_back("fragment amr_patch_f");
        if (step >= 6) expected.emplace_back("free 2");
        if (step >= 7) expected.emplace_back("vertex amr_patch_v");
        if (step >= 5) expected.emplace_back("free 1");
        if (step >= 2) expected.emplace_back("fragment amr_fusse");
        if (step >= 1) expected.emplace_back("free 0");
        CHECK(events == expected);
        CHECK(!r.context_host_mem_);
        CHECK(!r.prog_tex_lit_v_.data);
        CHECK(!r.prog_tex_lit_f_.data);
        CHECK(!r.mirror.data);
        r.shutdown();
        CHECK(events == expected);
    }
}

TEST(render_lifetime_handover) {
    auto b = block(9, "display");
    CHECK(b.mapped(BlockMap::Memory, 0));
    events.clear();
    unmap_rc = -2;
    free_rc = 0;
    CHECK(!ops.unmap(b, log_error));
    CHECK(b.uid == 9 && b.mapping == BlockMap::Memory);
    unmap_rc = 0;
    CHECK(ops.unmap(b, log_error));
    CHECK(b.uid == 9 && b.mapping == BlockMap::None);
    ops.release(b, log_error);
    const std::vector<std::string> expected{"memory display", "render: unmap display uid=9 rc=0xfffffffe",
                                            "memory display", "free 9"};
    CHECK(events == expected);

    // At the SP03 return a reader still held the old display after GXM drained.
    constexpr int busy = static_cast<int>(0x80024703u);
    for (bool held : {true, false}) {
        b = block(17, "amr_display");
        CHECK(b.mapped(BlockMap::Memory, 0));
        events.clear();
        free_rc = busy;
        static bool persistent;
        persistent = held;
        ops.release(b, log_error, [] {
            events.emplace_back("wait");
            if (!persistent) free_rc = 0;
        });
        CHECK(events[0] == "memory amr_display");
        CHECK(events[1] == "free 17");
        CHECK(events.size() == (held ? 11u : 5u));
        CHECK(events.back() == (held ? "render: free amr_display uid=17 rc=0x80024703"
                                     : "render: display released uid=17 waits=1"));
        CHECK(b.uid == -1);
    }
    b = block(18, "amr_display");
    events.clear();
    free_rc = -3;
    ops.release(b, log_error, [] { events.emplace_back("unexpected wait"); });
    CHECK(events.size() == 2 && events.back() == "render: free amr_display uid=18 rc=0xfffffffd");
    free_rc = 0;
}

TEST(render_lifetime_errors) {
    for (auto kind : {BlockMap::None, BlockMap::Memory, BlockMap::VertexUsse, BlockMap::FragmentUsse}) {
        for (int errors = 0; errors < 4; ++errors) {
            auto b = block(73, "buffer");
            if (kind != BlockMap::None) CHECK(b.mapped(kind, 0));
            unmap_rc = errors & 1 ? -2 : 0;
            free_rc = errors & 2 ? -3 : 0;
            events.clear();
            ops.release(b, log_error);
            ops.release(b, log_error);
            CHECK(b.uid == -1 && !b.base && b.mapping == BlockMap::None);
            std::vector<std::string> expected;
            if (kind != BlockMap::None) {
                expected.emplace_back(kind == BlockMap::Memory ? "memory buffer" :
                    kind == BlockMap::VertexUsse ? "vertex buffer" : "fragment buffer");
                if (unmap_rc) expected.emplace_back("render: unmap buffer uid=73 rc=0xfffffffe");
            }
            expected.emplace_back("free 73");
            if (free_rc) expected.emplace_back("render: free buffer uid=73 rc=0xfffffffd");
            CHECK(events == expected);
        }
    }
}
}  // namespace
