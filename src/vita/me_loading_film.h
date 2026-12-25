// The film of a load: a thread draws it straight into the picture that the display shows, while the game reads the level.
// It asks nothing of the GPU and of the renderer. docs/engine/rule-films-while-loading.md
#pragma once

#include <psp2/types.h>

#include <atomic>
#include <cstdint>
#include <string>

namespace amr::vita {

class MeLoadingFilm {
public:
    MeLoadingFilm() = default;
    MeLoadingFilm(const MeLoadingFilm&) = delete;
    MeLoadingFilm& operator=(const MeLoadingFilm&) = delete;
    ~MeLoadingFilm() { stop(); }

    // `pixels` is the A8B8G8R8 picture on the display and stays there until stop(). A film that is missing or damaged
    // leaves the picture as it is.
    bool start(const std::string& file, uint32_t* pixels, int width, int height);
    void stop();  // nothing is written after it
    bool runs() const { return thread_ >= 0; }
    // For the log, after stop().
    int shown() const { return shown_; }
    const std::string& why() const { return why_; }

private:
    static int entry(unsigned, void* arg);
    void work();

    std::string file_, why_;
    uint32_t* pixels_ = nullptr;
    int width_ = 0, height_ = 0, shown_ = 0;
    SceUID thread_ = -1;
    std::atomic<bool> stop_{false};
};

}  // namespace amr::vita
