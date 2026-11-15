#include "vita/skin_workers.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include "core/detmath.h"
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace amr { namespace vita {
namespace {
class Signal {
public:
#ifdef __vita__
    Signal() : id_(sceKernelCreateSema("amr_skin_signal", 0, 0, 1, nullptr)) {}
    ~Signal() { if (id_ >= 0) sceKernelDeleteSema(id_); }
    bool valid() const { return id_ >= 0; }
    void post() { sceKernelSignalSema(id_, 1); }
    void wait() { sceKernelWaitSema(id_, 1, nullptr); }
private:
    SceUID id_;
#else
    bool valid() const { return true; }
    void post() { std::lock_guard<std::mutex> lock(mutex_); set_ = true; cv_.notify_one(); }
    void wait() {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [&] { return set_; }); set_ = false;
    }
private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool set_ = false;
#endif
};
uint16_t half_bits(float f) {
    uint32_t x = 0;
    std::memcpy(&x, &f, sizeof x);
    const uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = int32_t((x >> 23) & 0xff) - 127;
    uint32_t mant = x & 0x7fffffu;
    if (exp > 15) return uint16_t(sign | 0x7c00u);
    if (exp < -24) return uint16_t(sign);
    if (exp < -14) {
        mant |= 0x800000u;
        const int shift = -14 - exp;
        uint32_t h = mant >> (13 + shift);
        if ((mant >> (12 + shift)) & 1u) ++h;
        return uint16_t(sign | h);
    }
    uint32_t h = (uint32_t(exp + 15) << 10) | (mant >> 13);
    if ((mant >> 12) & 1u) ++h;
    return uint16_t(sign | h);
}
} // namespace

struct SkinWorkers::Impl {
    enum class Mode { kAlice, kNpc };
    struct Worker {
        Impl* pool = nullptr;
        unsigned index = 0;
        Signal wake, done;
        std::atomic<bool> ready{false}, finished{false}, stop{false};
#ifdef __vita__
        SceUID thread = -1;
        static int entry(SceSize, void* args) {
            Worker* self = *static_cast<Worker**>(args); self->loop(); return 0;
        }
#else
        std::thread thread;
#endif
        void loop() {
            detmath::configure_fp();
            for (;;) {
                wake.wait();
                if (stop.load(std::memory_order_acquire)) break;
                // Release/acquire edges also cover the native semaphore backend.
                if (!ready.exchange(false, std::memory_order_acquire)) continue;
                pool->range(index);
                finished.store(true, std::memory_order_release);
                done.post();
            }
        }
    };
    Worker workers[2];
    unsigned lanes = 1;
    const SkelMesh* mesh = nullptr;
    const SkelMesh* bind_mesh = nullptr;
    std::vector<BoneXform> bind;
    std::vector<Mat4> inverse_bind, palette, outfit_inverse_bind;
    // The body's positions take the actor matrix after the skin; its normals
    // rotate with it, so they use the palette the actor transform already
    // includes (the same product alice_skin_palette builds).
    std::vector<Mat4> body_normal_palette;
    std::vector<float> body_normal_rot;  // byte-space palette (alice_normal_palette)
    const AliceMesh* outfit_body = nullptr;
    const AliceMesh* body_mesh = nullptr;  // the AliceMesh the body loop draws
    size_t body_normals = 0;               // vertices with a cached bind normal
    Mat4 world;
    AliceDrawVertex* dst = nullptr;
    size_t body_count = 0, total = 0;
    bool write_normals = true;
    std::vector<OutfitState>* outfits = nullptr;
    // Level actors (docs/NPC.md): one dispatch per frame over whole instances.
    Mode mode = Mode::kAlice;
    const std::vector<NpcSkinJob>* npc_jobs = nullptr;
    std::vector<unsigned> npc_order;      // job indices, largest mesh first
    std::vector<unsigned> npc_lane_items[3];  // per-lane job lists, in that order
    // Per-lane pose/palette scratch: lanes never share these.
    std::vector<BoneXform> npc_pose[3];
    std::vector<Mat4> npc_palette[3];
    std::vector<float> npc_normal_rot[3];

    explicit Impl(unsigned requested) {
        requested = std::max(1u, std::min(3u, requested));
        for (unsigned i = 0; i + 1 < requested; ++i) {
            Worker& w = workers[i]; w.pool = this; w.index = i + 1;
            if (!w.wake.valid() || !w.done.valid()) break;
#ifdef __vita__
            // Let the scheduler use all three user cores. The main/audio threads
            // retain their existing affinity; no system-reserved core is used.
            w.thread = sceKernelCreateThread("amr_skin", Worker::entry, 0x10000100,
                                            64 * 1024, 0, SCE_KERNEL_CPU_MASK_USER_ALL, nullptr);
            if (w.thread < 0) break;
            Worker* arg = &w;
            if (sceKernelStartThread(w.thread, sizeof arg, &arg) < 0) {
                sceKernelDeleteThread(w.thread); w.thread = -1; break;
            }
#else
            try { w.thread = std::thread([&w] { w.loop(); }); }
            catch (const std::system_error&) { break; }
#endif
            ++lanes;
        }
    }
    ~Impl() {
        for (unsigned i = 0; i + 1 < lanes; ++i) {
            Worker& w = workers[i]; w.stop.store(true, std::memory_order_release); w.wake.post();
        }
        for (unsigned i = 0; i + 1 < lanes; ++i) {
            Worker& w = workers[i];
#ifdef __vita__
            sceKernelWaitThreadEnd(w.thread, nullptr, nullptr); sceKernelDeleteThread(w.thread);
#else
            w.thread.join();
#endif
        }
    }
    void range(unsigned lane) {
        if (mode == Mode::kNpc) { npc_range(lane); return; }
        const size_t begin = total * lane / lanes, end = total * (lane + 1) / lanes;
        const AliceMesh* body = body_normals ? body_mesh : nullptr;
        const bool normals = body && write_normals && !body_normal_rot.empty();
        const size_t bones = body_normal_rot.size() / 9;
        for (size_t i = begin; i < std::min(end, body_count); ++i) {
            const SkelVertex& v = mesh->vertices[i];
            // Keep the two transforms separate: precombining matrices changes rounding.
            const Vec3 p = mat4_point(world, skin_vertex_position(v, palette));
            dst[i].x = p.x; dst[i].y = p.y; dst[i].z = p.z;
            dst[i].u = half_bits(v.u); dst[i].v = half_bits(v.v);
            if (!normals || i >= body_normals) continue;
            // Positions come from the tree's SkelMesh, the bind normals from the
            // AliceMesh built out of it (same order, same bones, same weights).
            int sum = 0;
            for (int k = 0; k < 4; ++k) sum += v.weight[k];
            alice_skin_normal(body->vertices[i], body->bind_normals.data() + i * 4, sum,
                              body_normal_rot.data(), bones, &dst[i].nx, &dst[i].ny, &dst[i].nz);
        }
        size_t offset = body_count;
        for (OutfitState& outfit : *outfits) {
            if (!outfit.ok) continue;
            const size_t n = outfit.vertices.size();
            if (end > offset && begin < offset + n)
                alice_skin_vertices_range(outfit.mesh, outfit.palette, outfit.normal_rot,
                    outfit.vertices.data(), begin > offset ? begin - offset : 0,
                    std::min(end - offset, n), write_normals);
            offset += n;
        }
    }
    // Whole instances per lane, so a lane's pose/palette scratch is private and
    // no second barrier is needed between posing and skinning. Within one
    // instance the serial loop and this one run exactly the same calls.
    void npc_range(unsigned lane) {
        const std::vector<NpcSkinJob>& jobs = *npc_jobs;
        std::vector<BoneXform>& pose = npc_pose[lane];
        std::vector<Mat4>& palette = npc_palette[lane];
        std::vector<float>& normal_rot = npc_normal_rot[lane];
        for (unsigned k : npc_lane_items[lane]) {
            const NpcSkinJob& job = jobs[k];
            const AliceMesh& mesh = *job.mesh;
            const std::vector<BoneXform>* src = job.bind;
            if (job.clip) {
                alice_pose(mesh, *job.clip, job.time, true, false, &pose);
                if (pose.size() == mesh.bones.size()) src = &pose;
            }
            if (!src || src->size() != mesh.bones.size()) {
                // No clip and no caller bind pose: the mesh's reference pose.
                pose.resize(mesh.bones.size());
                for (size_t i = 0; i < pose.size(); ++i) pose[i] = mesh.bones[i].ref;
                src = &pose;
            }
            alice_skin_palette(mesh, *src, job.world, &palette);
            const bool normals = job.write_normals;
            if (normals) alice_normal_palette(palette, &normal_rot);
            else normal_rot.clear();
            alice_skin_vertices_range(mesh, palette, normal_rot, job.dst, 0,
                                      mesh.vertices.size(), normals);
        }
    }
};

SkinWorkers::SkinWorkers(unsigned n) : impl_(new Impl(n)) {}
SkinWorkers::~SkinWorkers() = default;
unsigned SkinWorkers::participants() const { return impl_->lanes; }

void outfit_attach(const AliceMesh& body, OutfitState* outfit) {
    outfit->attach.assign(outfit->mesh.bones.size(), -1);
    if (body.bind_world.empty() || outfit->mesh.bind_world.empty()) return;
    for (size_t i = 0; i < outfit->mesh.bones.size(); ++i) {
        const Vec3 p = outfit->mesh.bind_world[i].pos;
        int best = -1; float best_d2 = 1e30f;
        for (size_t j = 0; j < body.bones.size(); ++j) {
            const Vec3 q = body.bind_world[j].pos;
            const float dx = p.x - q.x, dy = p.y - q.y, dz = p.z - q.z;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < best_d2) { best_d2 = d2; best = int(j); }
        }
        outfit->attach[i] = best;
    }
}

void SkinWorkers::draw(const SkelMesh* mesh, const std::vector<BoneXform>& pose,
                       const AliceMesh& body, const Mat4& world, AliceDrawVertex* dst,
                       size_t count, std::vector<OutfitState>* outfits, bool write_normals) {
    Impl& s = *impl_;
    s.mode = Impl::Mode::kAlice;
    s.mesh = mesh; s.world = world; s.dst = dst; s.outfits = outfits;
    s.write_normals = write_normals;
    s.body_mesh = &body;
    s.body_normals = std::min(body.vertices.size(), body.bind_normals.size() / 4);
    s.body_count = mesh && dst && pose.size() == mesh->bones.size() ?
        std::min(count, mesh->vertices.size()) : 0;
    if (s.body_count) {
        if (s.bind_mesh != mesh) {
            skel_bind_world(*mesh, &s.bind);
            s.inverse_bind.resize(s.bind.size());
            for (size_t i = 0; i < s.bind.size(); ++i)
                s.inverse_bind[i] = mat4_rigid_inverse(mat4_from_xform(s.bind[i]));
            s.bind_mesh = mesh;
        }
        s.palette.resize(pose.size());
        for (size_t i = 0; i < pose.size(); ++i)
            s.palette[i] = mat4_mul(mat4_from_xform(pose[i]), s.inverse_bind[i]);
        if (s.body_normals) {
            s.body_normal_palette.resize(s.palette.size());
            for (size_t i = 0; i < s.palette.size(); ++i)
                s.body_normal_palette[i] = mat4_mul(world, s.palette[i]);
            if (write_normals) alice_normal_palette(s.body_normal_palette, &s.body_normal_rot);
            else s.body_normal_rot.clear();
        }
    }
    if (s.outfit_body != &body) {
        s.outfit_inverse_bind.resize(body.bind_world.size());
        for (size_t i = 0; i < body.bind_world.size(); ++i)
            s.outfit_inverse_bind[i] = mat4_rigid_inverse(mat4_from_xform(body.bind_world[i]));
        s.outfit_body = &body;
    }
    s.total = s.body_count;
    for (OutfitState& outfit : *outfits) {
        if (!outfit.ok) continue;
        outfit.vertices.resize(outfit.mesh.vertices.size());
        outfit.palette.resize(outfit.mesh.bones.size());
        for (size_t i = 0; i < outfit.palette.size(); ++i) {
            const int j = outfit.attach[i];
            if (pose.size() != body.bind_world.size() || j < 0 || size_t(j) >= pose.size()) {
                outfit.palette[i] = world; continue;
            }
            const Mat4 delta = mat4_mul(mat4_from_xform(pose[size_t(j)]), s.outfit_inverse_bind[size_t(j)]);
            outfit.palette[i] = mat4_mul(world, delta);
        }
        if (write_normals) alice_normal_palette(outfit.palette, &outfit.normal_rot);
        else outfit.normal_rot.clear();
        s.total += outfit.vertices.size();
    }
    if (!s.total) return;
    for (unsigned i = 0; i + 1 < s.lanes; ++i) {
        auto& w = s.workers[i];
        w.finished.store(false, std::memory_order_relaxed);
        w.ready.store(true, std::memory_order_release); w.wake.post();
    }
    s.range(0);
    for (unsigned i = 0; i + 1 < s.lanes; ++i) {
        auto& w = s.workers[i]; w.done.wait();
        // Each frame completes before scratch, inputs, output or GXM can be reused.
        while (!w.finished.load(std::memory_order_acquire)) {}
    }
}

void SkinWorkers::skin_npcs(const std::vector<NpcSkinJob>& jobs) {
    Impl& s = *impl_;
    s.npc_jobs = &jobs;
    s.npc_order.clear();
    size_t total = 0;
    for (unsigned i = 0; i < jobs.size(); ++i) {
        const NpcSkinJob& job = jobs[i];
        if (!job.mesh || !job.dst || job.mesh->vertices.empty()) continue;
        s.npc_order.push_back(i);
        total += job.mesh->vertices.size();
    }
    if (!total) { s.npc_jobs = nullptr; return; }
    // Largest first, index as the tie-break, so the split is stable.
    std::stable_sort(s.npc_order.begin(), s.npc_order.end(),
                     [&](unsigned a, unsigned b) {
                         const size_t na = jobs[a].mesh->vertices.size();
                         const size_t nb = jobs[b].mesh->vertices.size();
                         return na > nb;
                     });
    // Largest first onto the least loaded lane: the per-frame split depends only
    // on the visible set, so it is stable frame to frame and lane to lane.
    size_t load[3] = {0, 0, 0};
    for (unsigned lane = 0; lane < s.lanes; ++lane) s.npc_lane_items[lane].clear();
    for (unsigned index : s.npc_order) {
        unsigned best = 0;
        for (unsigned lane = 1; lane < s.lanes; ++lane)
            if (load[lane] < load[best]) best = lane;
        s.npc_lane_items[best].push_back(index);
        load[best] += jobs[index].mesh->vertices.size();
    }
    s.mode = Impl::Mode::kNpc;
    if (s.npc_order.size() == 1) {
        // Nothing to spread: one instance on the calling thread, no wake cost.
        s.range(0);
        s.npc_jobs = nullptr;
        return;
    }
    // A lane with no instance is not woken at all.
    bool woken[2] = {false, false};
    for (unsigned i = 0; i + 1 < s.lanes; ++i) {
        if (s.npc_lane_items[i + 1].empty()) continue;
        auto& w = s.workers[i];
        w.finished.store(false, std::memory_order_relaxed);
        w.ready.store(true, std::memory_order_release); w.wake.post();
        woken[i] = true;
    }
    s.range(0);
    for (unsigned i = 0; i + 1 < s.lanes; ++i) {
        if (!woken[i]) continue;
        auto& w = s.workers[i]; w.done.wait();
        while (!w.finished.load(std::memory_order_acquire)) {}
    }
    s.npc_jobs = nullptr;
}
} }
