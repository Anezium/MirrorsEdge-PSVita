// Our side of the PC function bench (bench.py): reads the inputs of a case, calls our function once for each row, and
// writes the values that the case compares. An exception ends the program: a missing field must not become a zero.
//
// Two guards watch our function, and write a "note:" that makes the case red:
//  - a field that it writes and that the case does not compare, or an event that it fires and that the case does not name;
//  - a field that it reads and that the case does not name. All the rows run again with other values in the unnamed fields
//    (numbers and flags first, then an object in each empty reference). A result that changes gives the field away.
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/me_parkour.h"
#include "core/me_training.h"
#include "core/natives_engine.h"
#include "core/vm.h"
#include "host.h"

using namespace amr;

namespace pcbench {
namespace {
Bench* current = nullptr;
std::set<std::string> fired;  // events that the case does not name
}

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

void Bench::event(const std::string& name) {
    auto it = loose_.find("event." + name);
    if (it == loose_.end()) fired.insert(name);
    else ++it->second;
    if (on_event) on_event(name);
}

void Bench::arguments(Object* self, const std::string& name, const std::function<void(Function*, uint8_t*)>& in) {
    const std::string start = "event." + name + ".";
    auto it = loose_.lower_bound(start);
    if (it == loose_.end() || it->first.compare(0, start.size(), start)) return;
    auto* fn = world.linker().find_function(self->cls, names().make(name.c_str()));
    if (!fn || !in) throw std::runtime_error("no arguments of " + name);
    std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
    in(fn, parms.data());
    for (; it != loose_.end() && !it->first.compare(0, start.size(), start); ++it) {
        const std::string key = it->first.substr(start.size()), field = key.substr(0, key.find('+'));
        const auto* prop = fn->find_prop(names().make(field.c_str()));
        if (!prop) throw std::runtime_error(name + " has no argument " + field);
        it->second = 0;
        std::memcpy(&it->second, parms.data() + prop->offset + (field == key ? 0 : std::stoi(key.substr(field.size() + 1))), prop->pk == PropKind::Byte ? 1 : 4);
    }
}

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
    size_t size() const { return word ? 0 : kind == 'y' ? 1 : kind == 'r' ? sizeof(Object*) : 4; }
    uint32_t mask() const { return kind == 'b' ? prop->bool_mask : ~0u; }
};

// A curve is a structure around its points: the case names the curve alone.
const Property* points_of(const Property* p, uint8_t*& at) {
    if (!p || p->pk != PropKind::Struct || !prop_struct_type(p)) return p;
    const auto* points = prop_struct_type(p)->find_prop(names().make("Points"));
    if (!points || points->pk != PropKind::Array) return p;
    at += points->offset;
    return points;
}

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
    if (bracket != std::string::npos) p.prop = points_of(p.prop, p.at);
    auto pk = p.prop->pk;
    if (bracket != std::string::npos) {
        const int n = std::stoi(key.substr(bracket + 1));
        if (pk == PropKind::Array) {
            auto& a = *reinterpret_cast<ScriptArray*>(p.at);
            if (n >= a.num) throw std::runtime_error("short array " + key);
            pk = prop_inner(p.prop)->pk;
            p.at = static_cast<uint8_t*>(a.data) + n * prop_element_stride(prop_inner(p.prop));
            // A field of a structure in the array: self.Children[2].Weight
            if (const auto member = key.find("].", bracket); member != std::string::npos) {
                auto* type = prop_struct_type(prop_inner(p.prop));
                p.prop = type ? type->find_prop(names().make(key.substr(member + 2).c_str())) : nullptr;
                if (!p.prop) throw std::runtime_error("no such member " + key);
                p.at += p.prop->offset;
                pk = p.prop->pk;
            }
        } else p.at += n * p.prop->elem_size;
    }
    if (plus != std::string::npos) p.at += std::stoi(key.substr(plus + 1));
    if ((p.kind == 'b') != (pk == PropKind::Bool) || (p.kind == 'y') != (pk == PropKind::Byte))
        throw std::runtime_error("another kind of field: " + key);
    if (p.kind == 'r' && kind.size() > 2) p.target = b.object(kind.substr(2));
    return p;
}

// One number, flag or reference of an object, inside structures too.
struct Leaf {
    std::string name;
    uint8_t* at;
    const Property* prop;

    size_t size() const { return prop->pk == PropKind::Byte ? 1 : is_reference() ? sizeof(Object*) : 4; }
    bool is_reference() const { return prop->pk == PropKind::Object || prop->pk == PropKind::Component; }
};

void leaves(const Struct* type, uint8_t* base, const std::string& path, std::vector<Leaf>& out) {
    for (const Property* p : type->all_props)
        for (int i = 0; i < p->array_dim; ++i) {
            const std::string name = path + "." + names().str(p->name) + (p->array_dim > 1 ? "[" + std::to_string(i) + "]" : "");
            uint8_t* at = base + p->offset + i * p->elem_size;
            if (p->pk == PropKind::Struct) {
                if (auto* s = prop_struct_type(p)) leaves(s, at, name, out);
            } else if (p->pk == PropKind::Float || p->pk == PropKind::Int || p->pk == PropKind::Byte ||
                       p->pk == PropKind::Bool || p->pk == PropKind::Object || p->pk == PropKind::Component)
                out.push_back({name, at, p});
        }
}

void disturb(World& w, const Leaf& leaf) {
    if (leaf.is_reference()) {
        Object* o;
        std::memcpy(&o, leaf.at, sizeof o);
        if (o) return;
        auto* type = leaf.prop->ref && leaf.prop->ref->kind == ObjKind::Class ? static_cast<Class*>(leaf.prop->ref) : nullptr;
        try {
            if (type) o = w.new_subobject(type, nullptr);
        } catch (...) {}  // a class that cannot be made: the reference stays empty
        std::memcpy(leaf.at, &o, sizeof o);
        return;
    }
    if (leaf.prop->pk == PropKind::Bool) return bool_set(leaf.prop, leaf.at, !bool_get(leaf.prop, leaf.at));
    if (leaf.prop->pk == PropKind::Byte) return void(*leaf.at += 1);
    if (leaf.prop->pk == PropKind::Int) {
        int32_t v;
        std::memcpy(&v, leaf.at, 4);
        v += 3;
        return void(std::memcpy(leaf.at, &v, 4));
    }
    float v;
    std::memcpy(&v, leaf.at, 4);
    v = v * 1.37f + 17.25f;
    std::memcpy(leaf.at, &v, 4);
}

// A native of the scripts, called the way a script calls it.
std::function<void()> native(Bench& b, const std::string& name, const std::vector<std::string>& args) {
    auto* self = b.object("self");
    Function* fn = b.world.linker().find_function(self->cls, names().make(name.c_str()));
    if (!fn) throw std::runtime_error("no script function " + name);
    if (!(fn->func_flags & FUNC_Native)) throw std::runtime_error(name + " is not a native");
    return [&b, self, fn, args] {
        std::vector<uint8_t> parms(size_t(std::max(1, fn->props_size)), 0);
        size_t n = 0;
        const Property* ret = nullptr;
        for (const Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm)) continue;
            if (p->prop_flags & CPF_ReturnParm) { ret = p; continue; }
            uint8_t* at = parms.data() + p->offset;
            const bool reference = p->pk == PropKind::Object || p->pk == PropKind::Component;
            for (int k = 0; k < (reference ? 1 : std::max(1, p->size() / 4)); ++k) {
                if (n >= args.size()) {
                    if (p->prop_flags & CPF_OptionalParm) break;
                    throw std::runtime_error("the script function takes more arguments");
                }
                const std::string& key = args[n++];
                if (reference) {
                    Object* o = key[0] == '&' ? b.object(key.substr(1)) : nullptr;
                    std::memcpy(at, &o, sizeof o);
                } else if (p->pk == PropKind::Bool) bool_set(p, at, b.loose(key));
                else if (p->pk == PropKind::Byte) *at = uint8_t(b.loose(key));
                else std::memcpy(at + 4 * k, &b.loose(key), 4);
            }
        }
        if (n != args.size()) throw std::runtime_error("the script function takes fewer arguments");
        b.vm.call(self, fn, parms.data(), true);
        if (!ret) return;
        const uint8_t* at = parms.data() + ret->offset;
        if (ret->pk == PropKind::Bool) b.loose("ret") = bool_get(ret, at);
        else if (ret->pk == PropKind::Byte) b.loose("ret") = *at;
        else if (ret->pk == PropKind::Object || ret->pk == PropKind::Component) {
            Object* o;
            std::memcpy(&o, at, sizeof o);
            b.loose("ret") = o != nullptr;
            for (auto& [label, object] : b.objects) if (o == object) b.loose("ret=" + label) = 1;
        } else if (ret->size() == 4) std::memcpy(&b.loose("ret"), at, 4);
        else for (int k = 0; k < ret->size(); k += 4) std::memcpy(&b.loose("ret+" + std::to_string(k)), at + k, 4);
    };
}

uint32_t preset(const std::string& key, char kind) {
    if (key.compare(0, 6, "event.") == 0) return 0;
    return kind == 'f' ? 0x42F68000u : kind == 'i' ? 0x5A5A5A5Au : kind == 'y' ? 0x5Au : 0u;
}
}  // namespace
}  // namespace pcbench

// The scripts of the events do not run here: on both sides the case compares which events were fired.
#ifdef __APPLE__  // no --wrap there: host_world.cpp holds the rest of the world and leaves these two to us
#define PC_BENCH_EVENT bool World::event(
#define PC_BENCH_EVENT_PARMS bool World::event_parms(
#else
#define PC_BENCH_EVENT extern "C" bool __wrap__ZN3amr5World5eventEPNS_6ObjectEPKcPFvPNS_8FunctionEPhPKvES9_(World*,
#define PC_BENCH_EVENT_PARMS extern "C" bool __wrap__ZN3amr5World11event_parmsEPNS_6ObjectEPKcRKSt8functionIFvPNS_8FunctionEPhEERKS5_IFvS7_PKhEEb(World*,
#endif
PC_BENCH_EVENT Object*, const char* name, void (*)(Function*, uint8_t*, const void*), const void*) {
    pcbench::current->event(name);
    return true;
}
// The case can answer a script that returns a vector: say.GetBoneLocation+0, +4 and +8.
PC_BENCH_EVENT_PARMS Object* self, const char* name, const std::function<void(Function*, uint8_t*)>& in,
    const std::function<void(Function*, const uint8_t*)>& out, bool) {
    auto& b = *pcbench::current;
    const std::string answer = std::string("say.") + name + "+";
    const std::string yes = std::string("say.") + name;  // or one that returns a flag
    if (!b.has(answer + "0")) {
        b.event(name);
        b.arguments(self, name, in);
        if (!b.has(yes)) return true;
    }
    auto* fn = self ? b.world.linker().find_function(self->cls, names().make(name)) : nullptr;
    if (b.has(yes)) {
        if (!fn || !fn->return_prop || fn->return_prop->pk != PropKind::Bool) throw std::runtime_error(std::string("no flag from ") + name);
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        bool_set(fn->return_prop, parms.data() + fn->return_prop->offset, b.loose(yes) != 0);
        if (out) out(fn, parms.data());
        return true;
    }
    if (!fn || !fn->return_prop || fn->return_prop->size() != 12) throw std::runtime_error(std::string("no vector from ") + name);
    std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
    if (in) in(fn, parms.data());
    for (int k = 0; k < 12; k += 4) std::memcpy(parms.data() + fn->return_prop->offset + k, &b.loose(answer + std::to_string(k)), 4);
    if (out) out(fn, parms.data());
    return true;
}

int main() try {
    using namespace pcbench;
    // `long double` keeps 53 bits on the console, and the game sets the same on the PC.
    [[maybe_unused]] const uint16_t control = 0x027F;
#ifdef __x86_64__
    asm volatile("fldcw %0" : : "m"(control));
#endif
    const char* data = std::getenv("PC_BENCH_DATA");
    MeRuntime runtime;
    if (!runtime.boot(data ? data : "/home/gates/wave1-bundle-stage/legacy/sp00", "INT", [](const auto&) {}))
        throw std::runtime_error("cannot read the scripts of the game");
    World world(runtime.linker, *runtime.vm);
    runtime.vm->world = &world;
    // As MeWorld does it, without the level and the sound.
    register_kismet_natives(*runtime.vm, world);
    world.register_natives();
    register_engine_actor_natives(*runtime.vm, world);
    register_anim_natives(*runtime.vm, world);
    register_me_pc_startup_natives(*runtime.vm);
    register_me_gameplay_natives(*runtime.vm);
    register_me_player_natives(*runtime.vm);
    register_me_parkour_natives(world, *runtime.vm);
    Bench b{world, *runtime.vm};
    current = &b;
    std::string line, word, fn;
    std::vector<std::string> args;
    std::vector<Place> in, out;
    std::vector<std::pair<Place, uint32_t>> fresh;  // records and returns, set again before each row
    std::set<std::string> given_keys;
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
            const Property* p = world.prop_of(object, a.substr(dot + 1).c_str());
            uint8_t* at = p ? object->props + p->offset : nullptr;
            p = points_of(p, at);
            if (!p || p->pk != PropKind::Array) throw std::runtime_error("no array " + a);
            auto& array = *reinterpret_cast<ScriptArray*>(at);
            array_resize(array, 0, prop_element_stride(prop_inner(p)));
            array_resize(array, std::stoi(c), prop_element_stride(prop_inner(p)));
        } else if (word == "ref") place(b, a, "r:" + c).put(1);
        else if (word == "outer") b.object(a)->outer = b.object(c);
        else if (word == "arg") args.push_back(a);
        else if (word == "in") { in.push_back(place(b, a, c)); given_keys.insert(a); }
        else if (word == "out") {
            out.push_back(place(b, a, c));
            if (out.back().word && !given_keys.count(a)) fresh.push_back({out.back(), preset(a, c[0])});
        } else if (word == "rows") rows = std::stoul(a);
        else throw std::runtime_error("cannot read " + line);
    }
    // Proof of the comparison: one wrong bit, in one value, on the last row (selftest.py).
    const bool flip = fn.size() > 5 && fn.compare(fn.size() - 5, 5, "~flip") == 0;
    fn = fn.substr(0, fn.find('~'));
    std::function<void()> call;
    if (fn.compare(0, 7, "native:") == 0) call = native(b, fn.substr(7), args);
    else {
        auto it = makers().find(fn);
        if (it == makers().end()) throw std::runtime_error("no function " + fn);
        call = it->second(b);
    }

    std::vector<uint32_t> given(in.size() * rows);
    if (!std::cin.read(reinterpret_cast<char*>(given.data()), std::streamsize(given.size() * 4)))
        throw std::runtime_error("short input");
    const auto run = [&](size_t r, uint32_t* got, const std::function<void()>& ready) {
        for (auto& [p, v] : fresh) p.put(v);
        for (size_t i = 0; i < in.size(); ++i) in[i].put(given[r * in.size() + i]);
        if (given_keys.count("seed")) core_natives_seed(b.loose("seed"));  // the numbers drawn by chance
        if (ready) ready();
        try {
            call();
        } catch (const std::exception& e) {
            throw std::runtime_error("row " + std::to_string(r) + ": " + e.what());
        } catch (const VmError& e) {
            throw std::runtime_error("row " + std::to_string(r) + ": " + e.message);
        }
        for (size_t i = 0; i < out.size(); ++i) got[i] = out[i].get();
    };

    std::vector<Leaf> all;
    for (auto& [label, object] : b.objects) leaves(object->cls, object->props, label, all);
    // Take away what the case names.
    std::vector<Place> named = in;
    named.insert(named.end(), out.begin(), out.end());
    const auto is_named = [&](const Leaf& leaf) {
        for (const auto& p : named)
            if (!p.word && p.at < leaf.at + leaf.size() && leaf.at < p.at + p.size() &&
                (p.kind != 'b' || leaf.prop->pk != PropKind::Bool || (p.mask() & leaf.prop->bool_mask))) return true;
        return false;
    };
    all.erase(std::remove_if(all.begin(), all.end(), is_named), all.end());

    // The rows of the case, and the fields that our function writes on the side.
    std::vector<uint32_t> base(out.size() * rows);
    std::set<std::string> written;
    std::vector<uint32_t> before(all.size());
    const auto word_of = [](const Leaf& l) {
        uint32_t v = 0;
        std::memcpy(&v, l.at, std::min<size_t>(4, l.size()));
        return l.prop->pk == PropKind::Bool ? v & l.prop->bool_mask : v;
    };
    for (size_t r = 0; r < rows; ++r) {
        run(r, &base[r * out.size()], [&] { for (size_t i = 0; i < all.size(); ++i) before[i] = word_of(all[i]); });
        for (size_t i = 0; i < all.size(); ++i)
            if (word_of(all[i]) != before[i]) {
                written.insert(all[i].name);
                std::memcpy(all[i].at, &before[i], std::min<size_t>(4, all[i].size()));
            }
    }
    if (flip) base[(rows - 1) * out.size()] ^= 1;
    std::fwrite(base.data(), 4, base.size(), stdout);
    std::fflush(stdout);
    if (flip) std::_Exit(0);
    for (const auto& name : written) std::fprintf(stderr, "note: ours writes %s, which the case does not compare\n", name.c_str());
    for (const auto& name : fired) std::fprintf(stderr, "note: ours fires %s, which the case does not name\n", name.c_str());

    // The same rows with other values in the unnamed fields, in a child that may crash.
    struct Shared { size_t row; };
    auto* shared = static_cast<Shared*>(mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
    const auto changes = [&](const std::vector<const Leaf*>& which, size_t from, size_t to) {
        shared->row = rows;
        const pid_t child = fork();
        if (child < 0) throw std::runtime_error("cannot fork");
        if (!child) {
            std::fclose(stderr);
            std::vector<uint32_t> got(out.size());
            try {
                for (auto* leaf : which) disturb(world, *leaf);
                std::vector<uint32_t> held(which.size());
                for (size_t r = from; r < to; ++r) {
                    shared->row = r;
                    run(r, got.data(), {});
                    if (std::memcmp(got.data(), &base[r * out.size()], out.size() * 4)) std::_Exit(3);
                }
            } catch (...) { std::_Exit(4); }
            shared->row = rows;
            std::_Exit(0);
        }
        int status = 0;
        waitpid(child, &status, 0);
        return !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    };
    // An object that ends the program when it is made says nothing about our function.
    const auto cannot_be_made = [&](const Leaf* leaf) {
        const pid_t child = fork();
        if (!child) {
            std::fclose(stderr);
            try { disturb(world, *leaf); } catch (...) { std::_Exit(4); }
            std::_Exit(0);
        }
        int status = 0;
        waitpid(child, &status, 0);
        return !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    };
    for (const bool references : {false, true}) {
        std::vector<const Leaf*> which;
        for (const auto& leaf : all) if (leaf.is_reference() == references && !written.count(leaf.name)) which.push_back(&leaf);
        bool changed = changes(which, 0, rows);
        if (changed && references && shared->row == rows) {  // it ended before the first row
            which.erase(std::remove_if(which.begin(), which.end(), cannot_be_made), which.end());
            changed = changes(which, 0, rows);
        }
        if (!changed) continue;
        const size_t row = std::min(shared->row, rows - 1);  // past the end: an object could not even be put in its place
        std::string seen;
        // Halve the list until single fields are left.
        std::vector<std::vector<const Leaf*>> todo{which};
        while (!todo.empty()) {
            auto part = std::move(todo.back());
            todo.pop_back();
            if (part.empty() || !changes(part, row, row + 1)) continue;
            if (part.size() == 1) { seen += " " + part[0]->name; continue; }
            todo.emplace_back(part.begin(), part.begin() + long(part.size() / 2));
            todo.emplace_back(part.begin() + long(part.size() / 2), part.end());
        }
        std::fprintf(stderr, "note: ours reads what the case does not name (row %zu):%s\n", row,
                     seen.empty() ? " a mix of fields" : seen.c_str());
    }
    std::fflush(stderr);
    std::_Exit(0);
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
} catch (const amr::VmError& e) {
    std::fprintf(stderr, "script machine: %s\n", e.message.c_str());
    return 1;
}
