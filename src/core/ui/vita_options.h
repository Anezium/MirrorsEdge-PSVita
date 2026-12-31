#pragma once

#include "core/ui/ui.h"

namespace amr::ui {

// Adapt the live copies only. The title and pause have different parents for GameSettingsButton.
void add_vita_button(Runtime& r, Object* scene);
bool open_vita_options(Runtime& r, Object* button);
void leave_vita_options(Runtime& r, Object* scene);
bool vita_options_key(Runtime& r, Object* scene, const InputEvent& event);
const char* vita_description(Runtime& r, Object* label, const std::string& markup);

}  // namespace amr::ui
