#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/me_hud.h"
#include "vita/scene_file.h"

namespace amr::vita {

class Renderer;

// The render owner updates the display list on HUD changes, after retiring the
// previous frame. The display pass only binds the resulting immutable stream.
class MeHudGxm {
public:
    struct Batch {
        size_t first_quad, quads;
        uint32_t rgba;
        std::array<float, 4> tint;
    };

    // Two 5x68 panels, a 76-character progress line, three runs per 5-bit
    // glyph row, ten rows, plus panels and reticle. Menus are smaller.
    static constexpr size_t max_quads = (2 * 5 * 68 + 76) * 30 + 6;
    static constexpr size_t batch_quads = 512;  // Renderer::build_ui index table

    MeHudGxm() = default;
    ~MeHudGxm() { shutdown(); }
    MeHudGxm(const MeHudGxm&) = delete;
    MeHudGxm& operator=(const MeHudGxm&) = delete;

#ifdef __vita__
    bool init(const Renderer& renderer);
    int draw_frame(const Renderer& renderer) const;
#else
    bool init();
#endif
    bool update(const MeHud& hud);
    bool sync(const MeHud& hud);
    // Stage on the game thread. Only flush touches the mapped GPU stream.
    void stage(const MeHud& hud);
    bool flush();
    bool update(const MeHudRect* rects, size_t count);
    void shutdown();

    size_t batch_count() const { return count_; }
    const Batch& batch(size_t i) const { return batches_[i]; }
    const SceneVertex* vertices() const { return vertices_; }

private:
    // Each extra color run can cost one partially filled batch.
    std::array<Batch, max_quads / batch_quads + 16> batches_{};
    size_t count_ = 0;
    MeHudState displayed_;
    bool displayed_valid_ = false;
    bool pending_ = false;
    std::vector<MeHudRect> spans_;
    SceneVertex* vertices_ = nullptr;
#ifdef __vita__
    const Renderer* renderer_ = nullptr;
    int block_ = -1;
#endif
};

}  // namespace amr::vita
