// The marks that shots leave on the walls, for the picture: core/me_decal_marks.h knows where they lie, one draw shows all.
// docs/engine/rule-bullet-marks.md
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "vita/scene_file.h"

namespace amr {
class World;
}

namespace amr::vita {

class MeMarkDraw {
public:
    // Corners of one picture, three a triangle. The newest marks come first when there are more.
    static constexpr size_t kCorners = 4096;

    // marks.tsv: `sheet`, the cells of a row, 1 when it brightens; then the path of a material and its cell.
    // False without it, with the reason. The cells go to the world.
    bool load(World& w, const std::string& dir, std::string& error);
    // On the game thread.
    void capture(const World& w);
    void hide() { hidden_ = true; }
    // On the thread that draws. Writes the bank only when it does not hold these marks yet. The number of corners.
    size_t write(unsigned bank, SceneVertex* out);

    bool brightens() const { return brightens_; }
    size_t corners() const { return hidden_ ? 0 : now_.size(); }
    size_t left_out() const { return left_out_; }  // marks without room

private:
    std::vector<SceneVertex> now_;
    size_t left_out_ = 0;
    uint32_t revision_ = 0, serial_ = 1, bank_serial_[2]{};
    int across_ = 1;
    bool brightens_ = false, hidden_ = true;
};

}  // namespace amr::vita
