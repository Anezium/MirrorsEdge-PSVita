// Draws the list of an interface scene into a picture, on the host only.
#pragma once

#include <string>

#include "core/ui/ui.h"

namespace amr {
// Writes `file` (binary PPM) over a grey ground. `game` is the folder of the PC game, for the textures. A quad whose
// texture cannot be read is drawn in magenta, half through, and named on stderr.
bool write_ui_picture(const ui::DrawList& list, int width, int height, const std::string& game, const std::string& file);
}  // namespace amr
