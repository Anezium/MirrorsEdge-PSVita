#include "vita/gpu_scenes.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#ifdef __vita__
#include <psp2/kernel/processmgr.h>

#include "core/native_thread.h"
#include "core/thread_layout.h"
#endif
namespace amr { namespace vita {
const char* GpuScene::name(int id) {
    static const char* const names[Count] = {"world", "haze", "glare", "glare_across", "glare_down", "cheap_haze", "cheap_glow",
        "cheap_blur", "cheap_join", "lens", "lens_across", "lens_down", "cheap_lens", "cheap_lens_blur", "cheap_lens_join",
        "taser_field", "last", "empty"};
    return id >= 0 && id < Count ? names[id] : "?";
}

bool GpuFrames::write(const std::string& path, const std::string& scene, const std::string& checkpoint) {
    const uint64_t end = count();
    if (!on() || end <= written_) return true;
    const uint64_t first = std::max(written_, end > records_.size() ? end - records_.size() : 0);
    struct Header {
        char magic[4];
        uint32_t version, record_bytes, records, lost, scenes;
        char scene[64], checkpoint[40], names[32][16];
    } header{{'M', 'E', 'G', 'S'}, 1, sizeof(GpuFrame), uint32_t(end - first), uint32_t(first - written_), GpuScene::Count, {}, {}, {}};
    static_assert(sizeof header == 640 && GpuScene::Count <= 32, "tools/gpu_scenes.py reads this layout");
    const auto name = scene.substr(scene.find_last_of("/\\") + 1);
    std::strncpy(header.scene, name.c_str(), sizeof header.scene - 1);
    std::strncpy(header.checkpoint, checkpoint.c_str(), sizeof header.checkpoint - 1);
    for (int i = 0; i < GpuScene::Count; ++i) std::strncpy(header.names[i], GpuScene::name(i), 15);
    std::FILE* file = std::fopen(path.c_str(), "ab");
    if (!file) return false;
    bool ok = std::fwrite(&header, sizeof header, 1, file) == 1;
    for (uint64_t at = first; ok && at < end;) {
        const size_t offset = size_t(at % records_.size());
        const size_t n = size_t(std::min<uint64_t>(end - at, records_.size() - offset));
        ok = std::fwrite(&records_[offset], sizeof(GpuFrame), n, file) == n;
        at += n;
    }
    ok = !std::fclose(file) && ok;
    if (ok) lost_ += first - written_, written_ = end;
    return ok;
}

#ifdef __vita__
bool GpuScenes::init(GpuFrames* frames) {
    auto* region = sceGxmGetNotificationRegion();
    if (!region || !frames || !frames->on()) return false;
    frames_ = frames;
    // GpuTiming, which is not there together with this, has the first two.
    for (int i = 0; i < GpuFrame::kMost; ++i) {
        notes_[i] = {{region + 2 + 2 * i, 0}, {region + 3 + 2 * i, 0}};
        *notes_[i].vertex.address = *notes_[i].fragment.address = 0;
    }
    wake_ = sceKernelCreateSema("amr_scenes_wake", 0, 0, GpuFrame::kMost + 1, nullptr);
    done_ = sceKernelCreateSema("amr_scenes_done", 0, 0, 1, nullptr);
    if (wake_ >= 0 && done_ >= 0) thread_ = create_thread(ThreadRole::GpuTime, entry, 16 * 1024);
    auto* self = this;
    if (thread_ >= 0 && sceKernelStartThread(thread_, sizeof self, &self) >= 0) return true;
    if (thread_ >= 0) sceKernelDeleteThread(thread_);
    thread_ = -1;
    shutdown();
    return false;
}

int GpuScenes::entry(unsigned int, void* arg) {
    NativeThreadScope cleanup;
    auto& self = **static_cast<GpuScenes**>(arg);
    // Above the game, the drawing, the skin and the mixer: it sleeps but for a few microseconds in a scene.
    sceKernelChangeThreadPriority(sceKernelGetThreadId(), 0x48);
    const auto see = [&](const SceGxmNotification& note, uint32_t& time, uint32_t bit) {
        if (*note.address != note.value) self.now_.waited |= bit;
        sceGxmNotificationWait(&note);
        time = uint32_t(sceKernelGetProcessTimeWide() - self.now_.begin);
    };
    for (int k = 0;;) {
        sceKernelWaitSema(self.wake_, 1, nullptr);
        if (self.stop_) return 0;
        see(self.notes_[k].vertex, self.now_.vertex[k], 1u << k);
        see(self.notes_[k].fragment, self.now_.fragment[k], 1u << (16 + k));
        if (self.last_[k]) {
            k = 0;
            sceKernelSignalSema(self.done_, 1);
        } else {
            ++k;
        }
    }
}

void GpuScenes::begin(uint32_t frame) {
    if (!on()) return;
    collect();
    if (const auto wait = pace_.wait(sceKernelGetProcessTimeWide())) sceKernelDelayThread(SceUInt(wait));
    ++serial_;
    now_ = {};
    now_.frame = frame;
    now_.begin = sceKernelGetProcessTimeWide();
}

const GpuScenes::Notes& GpuScenes::next() {
    auto& notes = notes_[now_.scenes];
    notes.vertex.value = notes.fragment.value = serial_;
    return notes;
}

void GpuScenes::ended(GpuScene::Id id, bool last) {
    const int k = now_.scenes++;
    now_.submit[k] = uint32_t(sceKernelGetProcessTimeWide() - now_.begin);
    now_.scene[k] = id;
    now_.made |= 1u << id;
    last_[k] = last;
    pending_ = last;
    sceKernelSignalSema(wake_, 1);
}

void GpuScenes::collect() {
    if (!pending_) return;
    sceKernelWaitSema(done_, 1, nullptr);
    pending_ = false;
    if (now_.frame) frames_->add(now_);
}

void GpuScenes::shutdown() {
    collect();
    if (thread_ >= 0) {
        stop_ = true;
        sceKernelSignalSema(wake_, 1);
        sceKernelWaitThreadEnd(thread_, nullptr, nullptr);
        sceKernelDeleteThread(thread_);
        thread_ = -1;
    }
    for (auto* sema : {&wake_, &done_}) {
        if (*sema >= 0) sceKernelDeleteSema(*sema);
        *sema = -1;
    }
}
#endif
} }
