// Our side of the PC function bench (bench.py): reads the inputs of a case, calls our function once for each row, and
// writes the values that the case compares. An exception ends the program: a missing field must not become a zero.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

#include "host.h"

using namespace amr;

namespace pcbench {
std::map<std::string, Maker>& makers() {
    static std::map<std::string, Maker> all;
    return all;
}
Register::Register(const char* name, Maker make) { makers()[name] = std::move(make); }

Object* Bench::object(const std::string& label) const {
    auto it = objects.find(label);
    if (it == objects.end()) throw std::runtime_error("no object " + label);
    return it->second;
}

uint32_t& Bench::loose(const std::string& key) { return loose_[key]; }

namespace {
struct Place {
    uint8_t* at = nullptr;
    const Property* prop = nullptr;
    char kind = 0;
    Object* target = nullptr;
    uint32_t* word = nullptr;

    void put(uint32_t v) const {
        if (word) *word = v;
        else if (kind == 'b') bool_set(prop, at, v & 1);
        else if (kind == 'y') *at = uint8_t(v);
        else if (kind == 'r') { Object* o = v ? target : nullptr; std::memcpy(at, &o, sizeof o); }
        else std::memcpy(at, &v, 4);
    }
    uint32_t get() const {
        uint32_t v = 0;
        if (word) return *word;
        if (kind == 'b') return bool_get(prop, at);
        if (kind == 'y') return *at;
        if (kind == 'r') { Object* o; std::memcpy(&o, at, sizeof o); return o != nullptr; }
        std::memcpy(&v, at, 4);
        return v;
    }
};

Place place(Bench& b, const std::string& key, const std::string& kind) {
    const auto plus = key.find('+'), bracket = key.find('['), dot = key.find('.');
    const std::string path = key.substr(0, std::min(plus, bracket)), label = path.substr(0, dot);
    Place p;
    p.kind = kind[0];
    if (!b.objects.count(label)) {
        p.word = &b.loose(key);
        return p;
    }
    auto* object = b.object(label);
    const std::string name = path.substr(dot + 1);
    p.prop = b.world.prop_of(object, name.c_str());
    if (!p.prop) throw std::runtime_error("our class has no field " + key);
    p.at = object->props + p.prop->offset;
    if (bracket != std::string::npos) {
        const int n = std::stoi(key.substr(bracket + 1));
        if (p.prop->pk == PropKind::Array) {
            auto& a = *reinterpret_cast<ScriptArray*>(p.at);
            if (n >= a.num) throw std::runtime_error("short array " + key);
            p.at = static_cast<uint8_t*>(a.data) + n * prop_element_stride(prop_inner(p.prop));
        } else p.at += n * p.prop->elem_size;
    }
    if (plus != std::string::npos) p.at += std::stoi(key.substr(plus + 1));
    const auto pk = p.prop->pk;
    if ((p.kind == 'b') != (pk == PropKind::Bool) || (p.kind == 'y' && pk != PropKind::Byte))
        throw std::runtime_error("another kind of field: " + key);
    if (p.kind == 'r' && kind.size() > 2) p.target = b.object(kind.substr(2));
    return p;
}
}  // namespace
}  // namespace pcbench

int main() try {
    using namespace pcbench;
    const char* data = std::getenv("PC_BENCH_DATA");
    MeRuntime runtime;
    if (!runtime.boot(data ? data : "/home/gates/wave1-bundle-stage/legacy/sp00", "INT", [](const auto&) {}))
        throw std::runtime_error("cannot read the scripts of the game");
    World world(runtime.linker, *runtime.vm);
    runtime.vm->world = &world;
    Bench b{world};
    std::string line, word, fn;
    std::vector<Place> in, out;
    size_t rows = 0;
    while (!rows && std::getline(std::cin, line)) {
        std::istringstream text(line);
        std::string a, c;
        text >> word >> a >> c;
        if (word == "fn") fn = a;
        else if (word == "obj") {
            auto* cls = world.linker().find_class("TdGame." + c);
            if (!cls) cls = world.linker().find_class("Engine." + c);
            if (!cls) throw std::runtime_error("no class " + c);
            b.objects[a] = world.new_subobject(cls, nullptr);
        } else if (word == "arr") {
            const auto dot = a.find('.');
            auto* object = b.object(a.substr(0, dot));
            auto* p = world.prop_of(object, a.substr(dot + 1).c_str());
            if (!p || p->pk != PropKind::Array) throw std::runtime_error("no array " + a);
            array_resize(*reinterpret_cast<ScriptArray*>(object->props + p->offset), std::stoi(c),
                         prop_element_stride(prop_inner(p)));
        } else if (word == "ref") place(b, a, "r:" + c).put(1);
        else if (word == "in") in.push_back(place(b, a, c));
        else if (word == "out") out.push_back(place(b, a, c));
        else if (word == "rows") rows = std::stoul(a);
        else throw std::runtime_error("cannot read " + line);
    }
    auto it = makers().find(fn.substr(0, fn.find('~')));
    if (it == makers().end()) throw std::runtime_error("no function " + fn);
    const auto call = it->second(b);
    // Proof of the comparison: one wrong bit, in one value, on the last row (selftest.py).
    const bool flip = fn.size() > 5 && fn.compare(fn.size() - 5, 5, "~flip") == 0;
    std::vector<uint32_t> given(in.size()), got(out.size());
    for (size_t r = 0; r < rows; ++r) {
        if (!std::cin.read(reinterpret_cast<char*>(given.data()), std::streamsize(given.size() * 4)))
            throw std::runtime_error("short input");
        for (size_t i = 0; i < in.size(); ++i) in[i].put(given[i]);
        try {
            call();
        } catch (const std::exception& e) {
            throw std::runtime_error("row " + std::to_string(r) + ": " + e.what());
        } catch (const VmError& e) {
            throw std::runtime_error("row " + std::to_string(r) + ": " + e.message);
        }
        for (size_t i = 0; i < out.size(); ++i) got[i] = out[i].get();
        if (flip && r + 1 == rows) got[0] ^= 1;
        std::fwrite(got.data(), 4, got.size(), stdout);
    }
    std::fflush(stdout);
    std::_Exit(0);
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
} catch (const amr::VmError& e) {
    std::fprintf(stderr, "script machine: %s\n", e.message.c_str());
    return 1;
}
