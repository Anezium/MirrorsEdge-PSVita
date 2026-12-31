#pragma once

#include "core/props.h"
#include "core/vm.h"

namespace amr::ui {

// get_ref can copy a value into the scratch buffer even when it returns
// a borrowed lvalue. Only the buffer belongs to this native.
class ArrayRoom {
    ScriptArray copy{};
    Property* property = nullptr;

public:
    enum Elements { Plain, Strings };
    explicit ArrayRoom(Elements kind = Plain) : elements(kind) {}
    ArrayRoom(const ArrayRoom&) = delete;
    ArrayRoom& operator=(const ArrayRoom&) = delete;

    ScriptArray* at(Vm& vm, Frame& f) {
        void* address = vm.get_ref(f, reinterpret_cast<uint8_t*>(&copy), &property);
        return static_cast<ScriptArray*>(address);
    }
    ScriptArray* output(Vm& vm, Frame& f) {
        auto* address = at(vm, f);
        return address == &copy ? nullptr : address;
    }
    ~ArrayRoom() {
        if (property && property->pk == PropKind::Array)
            prop_destroy(property, reinterpret_cast<uint8_t*>(&copy));
        else {
            // An expression or omitted argument may have no property metadata.
            if (elements == Strings)
                for (int32_t i = 0; i < copy.num; ++i) array_free(static_cast<ScriptArray*>(copy.data)[i]);
            array_free(copy);
        }
    }

private:
    Elements elements;
};

template <size_t N> class StructRoom {
    alignas(8) uint8_t bytes[N] = {};
    Property* property = nullptr;

public:
    StructRoom() = default;
    StructRoom(const StructRoom&) = delete;
    StructRoom& operator=(const StructRoom&) = delete;

    // A discarded output needs no new fields allocated by the native.
    uint8_t* output(Vm& vm, Frame& f) {
        auto* address = vm.get_ref(f, bytes, &property);
        return address == bytes ? nullptr : address;
    }
    ~StructRoom() {
        if (property && property->pk == PropKind::Struct) prop_destroy(property, bytes);
    }
};

}  // namespace amr::ui
