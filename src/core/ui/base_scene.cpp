// Scenes: made ready, opened on the stack of the client, left.
#include "core/ui/base.h"

namespace amr::ui {

bool scene_active(Runtime& r, Object* scene) {  // UIScene.IsSceneActive 0x00c5f6d0
    const auto list = apt::property(r.client, "ActiveScenes").array();
    for (int32_t i = 0; i < list.num; ++i)
        if (static_cast<Object**>(list.data)[i] == scene) return true;
    return false;
}

void Runtime::sound(Name, int32_t) {}

}  // namespace amr::ui
