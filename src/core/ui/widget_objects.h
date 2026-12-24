// The components of the widgets, UIComp_DrawString and UIComp_DrawImage, between the objects of the scripts and the
// rules of widget_text, widget_image and widget_style. Only widget_*.cpp includes this.
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "core/ui/base.h"
#include "core/ui/widget_image.h"
#include "core/ui/widget_style.h"
#include "core/ui/widget_text.h"

namespace amr::ui {

// A font of the packages, and the pictures of its pages.
struct LoadedFont {
    Font font;
    std::vector<Object*> pages;  // Textures, Texture2D
};

// What the PC keeps in the UIString of a component.
struct StringState {
    std::u16string value;             // with its markup
    std::vector<TextNode> source;     // Nodes before the layout
    std::vector<StyleValue> looks;    // for each of them
    std::vector<Object*> pictures;    // for each of them, for a node that is a picture
    std::vector<TextNode> nodes;      // laid out
    StyleValue style;                 // of the whole text
    TextBox box;
    Extent extent;
    bool parsed = false;
    bool waiting = true;              // to be laid out at the next pass over the positions
};

// Lives as long as Runtime.
struct Drawn {
    std::unordered_map<const Object*, StringState> strings;
    std::unordered_map<const Object*, LoadedFont> fonts;
};
Drawn& drawn(Runtime& r);

// For a bench: true when it takes the call that a widget makes to its component.
bool told(Runtime& r, Object* component, const std::string& what);
bool told(Runtime& r, Object* component, const char* what, int number);

const LoadedFont* load_font(Runtime& r, const Object* font);

// ---- UIComp_DrawString ----
void set_text(Runtime& r, Object* component, const std::string& value);     // 0x00c99b90
std::string text_of(Runtime& r, Object* component, bool processed);         // 0x00c93c80
void restyle_text(Runtime& r, Object* component);                           // 0x00c8d960
void relayout_text(Runtime& r, Object* component);                          // 0x00c90090
void parse_text(Runtime& r, Object* component, const StyleValue& style);    // 0x00cae8c0, the pieces of its value
void resolve_text(Runtime& r, Object* component);                           // 0x00c8fa20, after a face of the widget
// Where a text that is laid out goes, with all that decides it.
struct StringPlan {
    StyleValue style;
    StringPlace place;
    TextRules rules;
    TextBox box;                       // at the origin of the text
    bool whole = false;                // on whole pixels
    bool shadow = false;               // the drop shadow of Mirror's Edge, 0x0127bac0
    StyleValue shadow_style;
    float parts[2] = {};
    TextBox under;
};
bool plan_string(Runtime& r, Object* component, StringPlan& out);
void draw_string(Runtime& r, Object* component, float alpha, DrawList& out);  // 0x00c93600
bool text_docking(Runtime& r, Object* component, std::vector<DockingNode>& stack, Face face);  // 0x00c92790

// ---- UIComp_DrawImage ----
void set_image(Runtime& r, Object* component, Object* picture);             // 0x00c8f5d0
void draw_image(Runtime& r, Object* component, const ImageBox& box, float alpha, DrawList& out);  // 0x00c92710

void write_caption(Runtime& r, Object* button, const std::string& text);  // 0x00c5ff80: nothing when it is the same text
void add_choices(Runtime& r);  // widget_choice.cpp: the option button and the slider

}  // namespace amr::ui
