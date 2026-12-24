// The start and the end of a session of menus.
#include "core/ui/base.h"
#include "core/ui/data.h"

namespace amr::ui {

void add_base(Runtime& r) {
    add_positions(r);
    add_states(r);
    add_navigation(r);
    add_actions(r);
    add_scenes(r);
    add_natives(r);
    add_bindings(r);
}

bool Runtime::start(std::string* error) {
    if (!bind_layout(error)) return false;
    add_base(*this);
    add_data(*this);
    const auto made = [&](const char* path, Object* outer) {
        auto* type = vm.linker().find_class(path);
        if (!type) *error = std::string("no class ") + path;
        return type ? vm.new_object(type, outer, type->name) : nullptr;
    };
    if (!(interaction = made("Engine.UIInteraction", nullptr))) return false;
    if (!(client = made("TdGame.TdGameUISceneClient", interaction))) return false;
    world.set_object(interaction, "SceneClient", client);
    if (const auto name = apt::property(interaction, "UISkinName"); name.data && name.property->pk == PropKind::Str) {
        const auto path = str_get(*reinterpret_cast<const ScriptArray*>(name.data));
        if (!(skin = vm.linker().find(path))) {
            *error = "no skin " + path;
            return false;
        }
        world.set_object(client, "ActiveSkin", skin);
    }
    if (!start_data(*this, impl_->player, error)) return false;
    world.set_object(interaction, "DataStoreManager", stores);
    world.set_object(client, "DataStoreManager", stores);
    return true;
}

}  // namespace amr::ui
