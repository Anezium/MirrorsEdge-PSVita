#include "vita/me_mark_draw.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>

#include "core/me_decal_marks.h"
#include "core/mesh.h"
#include "core/world.h"

namespace amr::vita {

bool MeMarkDraw::load(World& w, const std::string& dir, std::string& error) {
    auto* marks = w.decal_marks();
    if (!marks || no_bullet_marks) return error = "marks are off", false;
    std::ifstream in(dir + "/marks.tsv");
    if (!in) return error = "no marks.tsv", false;
    std::string line, path;
    int cells = 0;
    marks->pictures.clear();
    while (std::getline(in, line)) {
        std::istringstream row(line);
        int cell = -1;
        if (!std::getline(row, path, '\t') || !(row >> cell)) return error = "marks.tsv: " + line, false;
        if (path == "sheet") {
            across_ = cell;
            if (across_ < 1 || across_ > 64 || !(row >> brightens_)) return error = "marks.tsv: " + line, false;
        } else {
            if (cell >= across_ * across_) return error = "marks.tsv: " + line, false;
            cells += cell >= 0;
            marks->pictures[path] = cell;
        }
    }
    return cells ? true : (error = "marks.tsv names no picture", false);
}

void MeMarkDraw::capture(const World& w) {
    const auto* marks = w.decal_marks();
    hidden_ = !marks;
    if (!marks || revision_ == marks->revision()) return;
    revision_ = marks->revision();
    ++serial_;
    now_.clear();
    left_out_ = 0;
    const float cell = 1.f / float(across_);
    // The factors multiply, so the order does not show. It says who stays without room.
    for (auto mark = marks->marks().rbegin(); mark != marks->marks().rend(); ++mark) {
        if (mark->picture < 0 || !mark->shown) continue;
        if (now_.size() + mark->corners.size() > kCorners) {
            ++left_out_;
            continue;
        }
        const float left = float(mark->picture % across_), top = float(mark->picture / across_);
        for (const auto& c : mark->corners) {
            SceneVertex v;
            v.x = c.at.x, v.y = c.at.y, v.z = c.at.z;
            v.u = float_to_half((left + std::min(1.f, std::max(0.f, c.u))) * cell);
            v.v = float_to_half((top + std::min(1.f, std::max(0.f, c.v))) * cell);
            static const uint16_t white[4] = {0x3C00, 0x3C00, 0x3C00, 0x3C00};
            std::memcpy(&v.nx, white, sizeof white);
            now_.push_back(v);
        }
    }
}

size_t MeMarkDraw::write(unsigned bank, SceneVertex* out) {
    if (hidden_ || !out) return 0;
    if (bank_serial_[bank & 1] != serial_ && !now_.empty()) std::memcpy(out, now_.data(), now_.size() * sizeof(SceneVertex));
    bank_serial_[bank & 1] = serial_;
    return now_.size();
}

}  // namespace amr::vita
