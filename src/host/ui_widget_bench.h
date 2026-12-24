#pragma once

#include <cstdint>

namespace amr {
class Linker;
class ConfigDb;

// Random labels, buttons, images, sliders and option buttons, random calls to them, and what each call did: what
// their components were told, what changed in them. tools/ui_tree_bench/widgets.py gives the same to the PC program.
int ui_widget_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count);
}  // namespace amr
