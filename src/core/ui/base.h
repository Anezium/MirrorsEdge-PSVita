// What the files of the base share. Widgets may use the geometry too.
#pragma once

#include "core/ui/ui.h"
#include "core/vm.h"
#include "core/world.h"

namespace amr::ui {

// Byte offsets of the properties that every frame reads, taken from the linked classes.
struct Fields {
    int32_t position = 0, children = 0;                                                       // UIScreenObject
    int32_t owner = 0, owner_scene = 0, dock = 0, bounds = 0, vertices = 0;                   // UIObject
    int32_t client = 0, viewport = 0;                                                         // UIScene
    const Property* docking = nullptr;  // the bUpdate... flags of a scene
    const Property* positions = nullptr;
    const Property* navigation = nullptr;
    const Property* primitives = nullptr;
    const Property* styles = nullptr;
    const Property* formatting = nullptr;
    const Property* pre_rendered = nullptr;
    const Property* resolving = nullptr;
};

struct Runtime::Impl {
    Class* widget_type = nullptr;  // Engine.UIObject
    Class* scene_type = nullptr;   // Engine.UIScene
    Fields fields;
    std::unordered_map<std::string, WidgetOps> widget_tables;  // as the parts gave them
    std::unordered_map<std::string, StoreOps> store_tables;
    std::unordered_map<const Class*, std::unique_ptr<WidgetOps>> widgets;  // merged with the super classes
    std::unordered_map<const Class*, std::unique_ptr<StoreOps>> data;
    std::unordered_map<const Object*, std::vector<DockingNode>> docking;  // UIScene.DockingStack
};

inline bool is_widget(Runtime& r, const Object* o) { return o && o->is_a(r.impl().widget_type); }
inline Bounds& position_of(Runtime& r, Object* o) {
    return *reinterpret_cast<Bounds*>(o->props + r.impl().fields.position);
}
inline DockingSet& dock_of(Runtime& r, Object* widget) {
    return *reinterpret_cast<DockingSet*>(widget->props + r.impl().fields.dock);
}
inline float* bounds_of(Runtime& r, Object* widget) {
    return reinterpret_cast<float*>(widget->props + r.impl().fields.bounds);
}
inline ScriptArray& children_of(Runtime& r, Object* o) {
    return *reinterpret_cast<ScriptArray*>(o->props + r.impl().fields.children);
}
inline Object* child_of(Runtime& r, Object* o, int32_t i) {
    return static_cast<Object**>(children_of(r, o).data)[i];
}
Object* scene_of(Runtime& r, Object* o);   // 178: the scene of a widget, a scene itself
Object* parent_of(Runtime& r, Object* o);  // 170: the owner, else the scene, null for a scene

inline Face opposite(Face face) { return Face((face + 2) & 3); }  // 0x00c54200

// UIScreenObject.GetPosition, GetBounds, SetPosition. A position in pixels has the origin of the viewport,
// which is always zero here: there is one player and no split screen.
float get_position(Runtime& r, Object* o, Face face, Scale scale, bool zero_origin = false, bool no_padding = false);
float get_extent(Runtime& r, Object* o, bool vertical, Scale scale, bool no_padding = false);
void set_position(Runtime& r, Object* o, float value, Face face, Scale scale, bool zero_origin = false);
bool viewport_size(Runtime& r, Object* o, float* size);
// The value of a padding of a docked face, in this unit.
float get_padding(Runtime& r, Object* widget, Face face, PadScale scale = PadScale::Pixels);

// The steps of UIScene 19C that concern the positions.
void rebuild_docking(Runtime& r, Object* scene);     // 0x00c5f7f0
void resolve_positions(Runtime& r, Object* scene);   // 0x00c7d040
bool faces_resolved(Runtime& r, Object* o, Face face);  // 1C8
void set_scene_flag(Object* scene, const Property* flag, bool on);
bool scene_flag(const Object* scene, const Property* flag);

void add_positions(Runtime& r);

}  // namespace amr::ui
