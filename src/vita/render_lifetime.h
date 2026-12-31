#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace amr::vita {

enum class BlockMap : uint8_t { None, Memory, VertexUsse, FragmentUsse };

struct GpuBlock {
    int uid = -1;
    void* base = nullptr;
    size_t size = 0;
    BlockMap mapping = BlockMap::None;
    bool cdram = false;
    const char* name = "";  // allocation names are string literals

    bool mapped(BlockMap kind, int rc) {
        if (rc < 0) return false;
        mapping = kind;
        return true;
    }
};

struct BlockOps {
    using Log = void (*)(const char*);
    int (*memory)(void*);
    int (*vertex)(void*);
    int (*fragment)(void*);
    int (*free_uid)(int);

    static bool check(int rc, const char* op, const char* name, int uid, Log log) {
        if (rc >= 0) return true;
        char line[128];
        std::snprintf(line, sizeof line, "render: %s %s uid=%d rc=0x%08x", op, name, uid, unsigned(rc));
        if (log) log(line);
        else std::fprintf(stderr, "%s\n", line);
        return false;
    }

    bool unmap(GpuBlock& b, Log log) const {
        int rc = 0;
        switch (b.mapping) {
        case BlockMap::None: return true;
        case BlockMap::Memory: rc = memory(b.base); break;
        case BlockMap::VertexUsse: rc = vertex(b.base); break;
        case BlockMap::FragmentUsse: rc = fragment(b.base); break;
        }
        if (!check(rc, "unmap", b.name, b.uid, log)) return false;
        b.mapping = BlockMap::None;
        return true;
    }

    bool handover(GpuBlock& b, int& uid, void*& base, size_t& size, Log log) const {
        if (uid >= 0 || b.uid < 0 || !unmap(b, log)) return false;
        uid = b.uid;
        base = b.base;
        size = b.size;
        b = {};
        return true;
    }

    void release(GpuBlock& b, Log log) const {
        if (b.uid < 0) return;
        unmap(b, log);
        check(free_uid(b.uid), "free", b.name, b.uid, log);
        b = {};
    }
};

template<class Owner>
struct InitRollback {
    Owner* owner;
    ~InitRollback() { if (owner) owner->shutdown(); }
};

// Called after draining GXM and unregistering the programs. A failed
// creation can leave allocated backing storage without a live owner.
struct RenderLifetime {
    template<class Program>
    static void release_program(Program& program) {
        std::free(program.data);
        program = {};
    }

    template<class Owner, class DestroyPatcher, class DestroyContext>
    static void release(Owner& r, DestroyPatcher destroy_patcher, DestroyContext destroy_context) {
        if (r.patcher_) {
            destroy_patcher(r.patcher_);
            r.patcher_ = nullptr;
        }
        release_program(r.prog_tex_lit_v_);
        release_program(r.prog_tex_lit_f_);
        if (r.context_) {
            destroy_context(r.context_);
            r.context_ = nullptr;
        }
        std::free(r.context_host_mem_);
        r.context_host_mem_ = nullptr;
        r.free_block(&r.patcher_fragment_usse_);
        r.free_block(&r.patcher_vertex_usse_);
        r.free_block(&r.fragment_usse_ring_);
    }
};

}  // namespace amr::vita
