// Labels, buttons and images: what each class gives to its components, the script functions of those components, and
// the walk over the scenes that makes the list of what to draw.
#include <algorithm>

#include "core/ui/widget_objects.h"
#include "core/ui/widget_style.h"
#include "core/ui/widget_values.h"

namespace amr::ui {
namespace {

Runtime* running = nullptr;

Object* text_part(Runtime& r, Object* o) { return r.world.get_object(o, "StringRenderComponent"); }
Object* background_part(Runtime& r, Object* o) { return r.world.get_object(o, "BackgroundImageComponent"); }
const WidgetOps& plain(Runtime& r) { return r.impl().widget_tables.at("Engine.UIObject"); }

// ---- UILabel and UILabelButton ----
void text_invalidate(Runtime& r, Object* o, Face face) {  // 0x00c5b320, 0x00c5b770, 0x0126a7c0
    plain(r).invalidate_position(r, o, face);
    auto* text = text_part(r, o);
    if (!text || (face & 1)) return;  // 0x00c8d6a0: only a move of the left or of the right
    if (!drawn(r).strings[text].waiting) relayout_text(r, text);
}
void text_formatting(Runtime& r, Object* o) {  // 0x00c56870, 0x00c56a20
    if (auto* text = text_part(r, o)) relayout_text(r, text);
}
void text_resolve(Runtime& r, Object* o, Face face) {  // 0x00c56820, 0x00c569d0
    plain(r).resolve_face(r, o, face);
    if (auto* text = text_part(r, o)) resolve_text(r, text);
}
bool text_docking_node(Runtime& r, Object* o, std::vector<DockingNode>& stack, Face face) {  // 0x00c5fe20, 0x00c5ff60
    auto* text = text_part(r, o);
    if (!text) return plain(r).add_docking_node(r, o, stack, face);
    return text_docking(r, text, stack, face);
}
std::string source_text(Object* o, const char* name) {
    const auto markup = apt::property(o, name).field("MarkupString");
    return markup.data ? str_get(*reinterpret_cast<const ScriptArray*>(markup.data)) : std::string();
}
void label_show(Runtime& r, Object* o) {  // 0x00c655a0
    if (auto* text = text_part(r, o)) set_text(r, text, source_text(o, "DataSource"));
}
void button_show(Runtime& r, Object* o) {  // 0x00c65bc0
    if (auto* text = text_part(r, o)) set_text(r, text, source_text(o, "CaptionDataSource"));
}

void label_render(Runtime& r, Object* o, DrawList& out) {  // 0x00c5b350
    if (auto* back = r.world.get_object(o, "LabelBackground")) draw_image(r, back, widget_box(bounds_of(r, o)), out.alpha, out);
    if (auto* text = text_part(r, o)) draw_string(r, text, out.alpha, out);
}
void button_render(Runtime& r, Object* o, DrawList& out) {  // 0x00c5b630
    if (auto* back = background_part(r, o)) draw_image(r, back, widget_box(bounds_of(r, o)), out.alpha, out);
}
void label_button_render(Runtime& r, Object* o, DrawList& out) {  // 0x00c5b7a0
    button_render(r, o, out);
    if (auto* text = text_part(r, o)) draw_string(r, text, out.alpha, out);
}
void image_render(Runtime& r, Object* o, DrawList& out) {  // 0x00c5b4f0
    if (auto* image = r.world.get_object(o, "ImageComponent")) draw_image(r, image, widget_box(bounds_of(r, o)), out.alpha, out);
}
// 0x00c65810: the picture that the store holds. Without one the picture stays.
void image_show(Runtime& r, Object* o) {
    auto* image = r.world.get_object(o, "ImageComponent");
    const auto source = source_text(o, "ImageDataSource");
    FieldValue value;
    if (image && !source.empty() && r.read(source, scene_of(r, o), value) && value.image) set_image(r, image, value.image);
}

void button_names(Runtime&, Object*, std::vector<Name>& out) { out.push_back(names().make("Clicked")); }  // 0x00c6cef0

// ---- the functions of the scripts ----
void changed(Object* component) {
    if (apt::is_a(component, "UIComp_DrawString")) restyle_text(*running, component);
}
StyleOverride* custom_of(Object* component) {
    const auto text = apt::property(component, "TextStyleCustomization");
    const auto own = text.data ? text : apt::property(component, "StyleCustomization");
    return reinterpret_cast<StyleOverride*>(const_cast<uint8_t*>(own.data));
}
void SetOpacity(Vm& vm, Frame& f, Object* self, uint8_t*) {  // 0x00c92530, 0x00c8daf0
    const float value = vm.get_float(f);
    vm.finish(f);
    auto* own = custom_of(self);
    if (!own || ((own->flags & 2) && own->opacity == value)) return;
    own->opacity = value;
    own->flags |= 2;
    changed(self);
}
void SetImage(Vm& vm, Frame& f, Object* self, uint8_t*) {  // 0x00c8f5d0
    auto* picture = vm.get_object(f);
    vm.finish(f);
    set_image(*running, self, picture);
}
void GetImage(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    auto* reference = running->world.get_object(self, "ImageRef");
    if (out) put_object(out, reference ? running->world.get_object(reference, "ImageTexture") : nullptr);
}
void SetValue(Vm& vm, Frame& f, Object* self, uint8_t*) {  // 0x00c99b90
    const auto text = vm.get_str(f);
    vm.finish(f);
    set_text(*running, self, text);
}
void GetValue(Vm& vm, Frame& f, Object* self, uint8_t* out) {  // 0x00c93c80
    bool processed = vm.get_bool(f);
    if (!vm.last_parm_given()) processed = true;
    vm.finish(f);
    if (out) put_str(out, text_of(*running, self, processed));
}
// UILabelButton.SetCaption 0x00c5ff80: nothing when it is the same text.
void SetCaption(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const auto text = vm.get_str(f);
    vm.finish(f);
    auto* part = text_part(*running, self);
    if (part && text_of(*running, part, true) != text) set_text(*running, part, text);
}

void CosineInterp(Vm& vm, Frame& f, Object*, uint8_t* out) {
    const float from = vm.get_float(f), to = vm.get_float(f), part = vm.get_float(f);
    vm.finish(f);
    if (out) put_float(out, cosine_blend(from, to, part));
}

// ---- the walk ----
void render_widget(Runtime& r, Object* o, DrawList& out) {  // 0x00c77ed0
    const float before = out.alpha;
    out.alpha = r.world.get_float(o, "Opacity") * before;
    const auto& ops = r.ops(o);
    if (ops.render) ops.render(r, o, out);
    if (ops.render_children) ops.render_children(r, o, out);
    out.alpha = before;
}
void render_children(Runtime& r, Object* o, DrawList& out) {  // 0x00c79a70
    const auto& list = children_of(r, o);
    std::vector<Object*> children(static_cast<Object**>(list.data), static_cast<Object**>(list.data) + list.num);
    // The one with the focus goes over the others.
    const auto focus = apt::property(o, "FocusControls");
    for (int32_t i = 0; i < focus.array().num; ++i) {
        auto* one = focus.element(i).field("FocusedControl").object();
        const auto it = std::find(children.begin(), children.end(), one);
        if (one && it != children.end()) std::rotate(it, it + 1, children.end());
    }
    for (auto* child : children)
        if (child && !r.world.get_bool(child, "bHidden")) render_widget(r, child, out);
}

}  // namespace

void Runtime::draw(DrawList& out) {  // 0x011e6eb0
    if (!client) return;
    const auto active = apt::property(client, "ActiveScenes").array();
    std::vector<Object*> scenes;  // 0x00c230c0
    bool below = true;
    for (int32_t i = active.num; i-- > 0;) {
        auto* scene = static_cast<Object**>(active.data)[i];
        if (!scene) continue;
        if (below || world.get_bool(scene, "bAlwaysRenderScene")) scenes.insert(scenes.begin(), scene);
        if (!world.get_bool(scene, "bRenderParentScenes")) below = false;
    }
    std::vector<float> shades(scenes.size(), 1.f);
    float shade = 1.f;
    for (size_t i = scenes.size(); i-- > 0;) {
        if (!world.get_bool(scenes[i], "bAlwaysRenderScene")) shades[i] = shade;
        // The scenes under one that shows its parents are dimmed, 0x00c55a80. No scene has the delegate of it.
        if (world.get_bool(scenes[i], "bRenderParentScenes")) shade *= world.get_float(client, "OverlaySceneAlphaModulation");
    }
    for (size_t i = 0; i < scenes.size(); ++i) {
        auto* scene = scenes[i];
        if (world.get_bool(scene, "bHidden")) continue;
        const float before = out.alpha;
        out.alpha = world.get_float(scene, "Opacity") * (shades[i] * before);  // 0x00c5f770
        if (const auto& table = ops(scene); table.render_children) table.render_children(*this, scene, out);
        out.alpha = before;
    }
}

void add_widgets(Runtime& r) {
    running = &r;
    WidgetOps every;
    every.render_children = render_children;
    widget_class(r, "Engine.UIScreenObject", every);

    WidgetOps label;
    label.invalidate_position = text_invalidate;
    label.refresh_formatting = text_formatting;
    label.resolve_face = text_resolve;
    label.add_docking_node = text_docking_node;
    label.show_value = label_show;
    label.render = label_render;
    widget_class(r, "Engine.UILabel", label);

    WidgetOps button;
    button.render = button_render;
    button.action_names = button_names;
    widget_class(r, "Engine.UIButton", button);
    WidgetOps label_button = label;
    label_button.show_value = button_show;
    label_button.render = label_button_render;
    widget_class(r, "Engine.UILabelButton", label_button);

    WidgetOps image;
    image.render = image_render;
    image.show_value = image_show;
    widget_class(r, "Engine.UIImage", image);

    add_choices(r);

    r.vm.register_native("Engine.UIComp_DrawImage.SetOpacity", SetOpacity);
    r.vm.register_native("Engine.UIComp_DrawString.SetOpacity", SetOpacity);
    r.vm.register_native("Engine.UIComp_DrawImage.SetImage", SetImage);
    r.vm.register_native("Engine.UIComp_DrawImage.GetImage", GetImage);
    r.vm.register_native("Engine.UIComp_DrawString.SetValue", SetValue);
    r.vm.register_native("Engine.UIComp_DrawString.GetValue", GetValue);
    r.vm.register_native("Engine.UILabelButton.SetCaption", SetCaption);
    r.vm.register_native("TdGame.TdUtils.CosineInterp", CosineInterp);
}

}  // namespace amr::ui
