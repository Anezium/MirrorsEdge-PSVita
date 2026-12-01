#pragma once

#include <cstring>

#include "core/linker.h"
#include "core/props.h"

namespace amr::apt {

inline bool is_a(const Object* object, const char* type) {
    const Name name = names().make(type);
    for (auto* cls = object ? object->cls : nullptr; cls; cls = cls->super_class())
        if (cls->name == name) return true;
    return false;
}

struct Value {
    const Property* property = nullptr;
    const uint8_t* data = nullptr;

    template<class T>
    T as(PropKind kind, T fallback = {}) const {
        if (!property || !data || property->pk != kind || property->elem_size < int(sizeof(T)))
            return fallback;
        T value;
        std::memcpy(&value, data, sizeof value);
        return value;
    }

    bool flag(bool fallback = false) const {
        return property && data && property->pk == PropKind::Bool
            ? bool_get(property, data) : fallback;
    }

    Object* object() const {
        if (!property || !data) return nullptr;
        switch (property->pk) {
        case PropKind::Object: case PropKind::Component: case PropKind::Class:
            return as<Object*>(property->pk);
        default: return nullptr;
        }
    }

    Value field(const char* name) const {
        const auto* structure = property ? prop_struct_type(property) : nullptr;
        const auto* p = structure ? structure->find_prop(names().make(name)) : nullptr;
        return {p, p && data ? data + p->offset : nullptr};
    }

    ScriptArray array() const { return as<ScriptArray>(PropKind::Array); }

    Value element(int32_t index) const {
        const auto* inner = property ? prop_inner(property) : nullptr;
        const ScriptArray a = array();
        if (!inner || !a.data || index < 0 || index >= a.num) return {};
        return {inner, static_cast<const uint8_t*>(a.data) + size_t(index) * prop_element_stride(inner)};
    }
};

inline Value property(const Object* object, const char* name) {
    const auto* p = object && object->cls ? object->cls->find_prop(names().make(name)) : nullptr;
    return {p, p && object->props ? object->props + p->offset : nullptr};
}

inline std::string type_name(const Object* object) {
    return object && object->cls ? names().str(object->cls->name) : std::string();
}

} // namespace amr::apt
