#include "engine.h"

namespace oracle {
Reflection g_ref;

bool readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION m;
    if (uint32_t(p) < 0x10000 || !VirtualQuery(p, &m, sizeof m)) return false;
    return m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
           uint32_t(p) + n <= uint32_t(m.BaseAddress) + m.RegionSize;
}

std::string Reflection::text(Name n) const {
    const auto& names = *reinterpret_cast<TArrayRaw*>(kNames);
    if (n.index < 0 || n.index >= names.num || !names.data[n.index]) return "?";
    const auto* wide = reinterpret_cast<const wchar_t*>(names.data[n.index] + 0x10);
    std::string s;
    for (int i = 0; i < 128 && wide[i]; ++i) s += char(wide[i]);
    if (n.number) s += "_" + std::to_string(n.number - 1);
    return s;
}
std::string Reflection::name_of(Obj* o) const { return o ? text(at<Name>(o, name)) : "None"; }
std::string Reflection::path_of(Obj* o) const {
    if (!o) return "None";
    std::string s = name_of(o);
    for (Obj* p = at<Obj*>(o, outer); p; p = at<Obj*>(p, outer)) s = name_of(p) + "." + s;
    return s;
}

static Obj* find(const Reflection& r, const char* name, const char* cls) {
    const auto& all = objects();
    for (int i = 0; i < all.num; ++i) {
        auto* o = reinterpret_cast<Obj*>(all.data[i]);
        if (o && r.name_of(o) == name && r.name_of(at<Obj*>(o, r.cls)) == cls) return o;
    }
    return nullptr;
}

bool Reflection::measure() {
    if (objects().num < 1000) return false;
    // Vector { float X, Y, Z } fixes Children, Next and Offset; the class
    // chain Pawn > Actor > Object fixes Super; Actor.bStatic, bHidden,
    // bNoDelete share one word and fix the bit mask.
    Obj* vec = find(*this, "Vector", "ScriptStruct");
    Obj* pawn = find(*this, "Pawn", "Class");
    Obj* actor = find(*this, "Actor", "Class");
    if (!vec || !pawn || !actor) return logf("reflection roots missing %p %p %p", vec, pawn, actor), false;
    // UField data precedes UStruct data, so scan the low offsets only.
    auto named = [&](uint32_t p, const char* want) {
        return readable(reinterpret_cast<void*>(p), 0x40) && !(p & 3) &&
               at<Name>(reinterpret_cast<Obj*>(p), name).number == 0 && name_of(reinterpret_cast<Obj*>(p)) == want;
    };
    for (int s = 0x3c; s < 0x60 && !super; s += 4)
        if (at<Obj*>(pawn, s) == actor && named(at<uint32_t>(actor, s), "Object")) super = s;
    for (int c = 0x3c; c < 0x90 && !children; c += 4) {
        const uint32_t x = at<uint32_t>(vec, c);
        if (!named(x, "X")) continue;
        for (int n = 0x3c; n < 0x60; n += 4) {
            const uint32_t y = at<uint32_t>(reinterpret_cast<Obj*>(x), n);
            if (!named(y, "Y") || !named(at<uint32_t>(reinterpret_cast<Obj*>(y), n), "Z")) continue;
            auto *px = reinterpret_cast<Obj*>(x), *py = reinterpret_cast<Obj*>(y), *pz = reinterpret_cast<Obj*>(at<uint32_t>(py, n));
            for (int o = 0x40; o < 0x90; o += 4)
                if (at<int>(px, o) == 0 && at<int>(py, o) == 4 && at<int>(pz, o) == 8) { children = c; next = n; offset = o; break; }
        }
    }
    if (!super || !children) return logf("reflection layout not found super %x children %x", super, children), false;
    ready = true;
    auto prop_object = [&](const char* p) -> Obj* {
        for (Obj* f = at<Obj*>(actor, children); f; f = at<Obj*>(f, next)) if (name_of(f) == p) return f;
        return nullptr;
    };
    Obj *a = prop_object("bStatic"), *b = prop_object("bHidden"), *c = prop_object("bNoDelete");
    if (a && b && c)
        for (int m = offset + 4; m < 0xa0 && !mask; m += 4)
            if (at<uint32_t>(a, m) == 1 && at<uint32_t>(b, m) == 2 && at<uint32_t>(c, m) == 4) mask = m;
    logf("reflection next %x super %x children %x offset %x boolmask %x", next, super, children, offset, mask);
    // Only bool properties need the mask, and no recorded field is one.
    return true;
}

bool Reflection::is_a(Obj* o, const char* want) const {
    for (Obj* c = o ? at<Obj*>(o, cls) : nullptr; c; c = at<Obj*>(c, super)) if (name_of(c) == want) return true;
    return false;
}
int Reflection::prop(Obj* o, const char* want, uint32_t* bit) const {
    for (Obj* c = o ? at<Obj*>(o, cls) : nullptr; c; c = at<Obj*>(c, super))
        for (Obj* f = at<Obj*>(c, children); f; f = at<Obj*>(f, next))
            if (name_of(f) == want) {
                const std::string kind = name_of(at<Obj*>(f, cls));
                if (kind.size() < 8 || kind.substr(kind.size() - 8) != "Property") continue;
                if (bit) *bit = kind == "BoolProperty" ? at<uint32_t>(f, mask) : 0;
                return at<int>(f, offset);
            }
    return -1;
}
}  // namespace oracle
