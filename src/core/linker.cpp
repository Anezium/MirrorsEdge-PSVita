#include "linker.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <string_view>

#include "activation_timing.h"
#include "perf.h"
#include "props.h"
#include "removal_filter.h"
#include "script.h"

namespace amr {

namespace {

// Name key -> slot. The table is per Struct and built once at link time; no
// global cache and no generation counter, so a new Linker cannot see a
// previous table's entries.
inline uint32_t prop_slot_hash(uint64_t key) {
    key ^= key >> 33;
    key *= 0xff51afd7ed558ccdull;
    key ^= key >> 33;
    return uint32_t(key);
}

void build_prop_index(Struct* s) {
    if (s->all_props.size() <= 16) return;
    size_t cap = 16;
    while (cap < s->all_props.size() * 2) cap <<= 1;
    s->prop_index.assign(cap, PropSlot{});
    const size_t mask = cap - 1;
    // Reverse order: a subclass property that shadows a superclass one is
    // later in all_props and must win, as it did in the derived-first scan.
    for (size_t i = s->all_props.size(); i-- > 0;) {
        Property* p = s->all_props[i];
        if (!p) continue;
        const uint64_t key = name_key(p->name);
        size_t slot = prop_slot_hash(key) & mask;
        while (s->prop_index[slot].prop) {
            if (s->prop_index[slot].key == key) break;
            slot = (slot + 1) & mask;
        }
        if (!s->prop_index[slot].prop) s->prop_index[slot] = PropSlot{key, p};
    }
}

}  // namespace

const char* prop_kind_name(PropKind k) {
    switch (k) {
    case PropKind::Byte: return "ByteProperty";
    case PropKind::Int: return "IntProperty";
    case PropKind::Bool: return "BoolProperty";
    case PropKind::Float: return "FloatProperty";
    case PropKind::Object: return "ObjectProperty";
    case PropKind::Class: return "ClassProperty";
    case PropKind::Component: return "ComponentProperty";
    case PropKind::Name: return "NameProperty";
    case PropKind::Str: return "StrProperty";
    case PropKind::Struct: return "StructProperty";
    case PropKind::Array: return "ArrayProperty";
    case PropKind::Map: return "MapProperty";
    case PropKind::Delegate: return "DelegateProperty";
    case PropKind::Interface: return "InterfaceProperty";
    default: return "None";
    }
}

PropKind prop_kind_from_class(const std::string& c) {
    static const struct { const char* n; PropKind k; } table[] = {
        {"ByteProperty", PropKind::Byte},       {"IntProperty", PropKind::Int},
        {"BoolProperty", PropKind::Bool},       {"FloatProperty", PropKind::Float},
        {"ObjectProperty", PropKind::Object},   {"ClassProperty", PropKind::Class},
        {"ComponentProperty", PropKind::Component}, {"NameProperty", PropKind::Name},
        {"StrProperty", PropKind::Str},         {"StructProperty", PropKind::Struct},
        {"ArrayProperty", PropKind::Array},     {"MapProperty", PropKind::Map},
        {"DelegateProperty", PropKind::Delegate}, {"InterfaceProperty", PropKind::Interface},
    };
    for (const auto& e : table)
        if (c == e.n) return e.k;
    return PropKind::None;
}

std::string Object::path() const {
    // Collect the outer chain first and append once: the old form rebuilt the
    // whole string for every level ("A.B.C" cost three allocations per path).
    const Object* chain[64];
    int depth = 0;
    for (const Object* o = this; o && depth < 64; o = o->outer) chain[depth++] = o;
    std::string out;
    for (int i = depth - 1; i >= 0; --i) {
        if (!out.empty()) out.push_back('.');
        out += names().str(chain[i]->name);
    }
    return out;
}

// The lower-case "Package.Outer.Name" key PathIndex stores, written into a
// reused buffer: register_paths() builds one per export of the game.
void Linker::lowered_path(const Object* o, std::string* out) {
    const Object* chain[64];
    int depth = 0;
    for (const Object* c = o; c && depth < 64; c = c->outer) chain[depth++] = c;
    out->clear();
    for (int i = depth - 1; i >= 0; --i) {
        if (!out->empty()) out->push_back('.');
        const Name name = chain[i]->name;
        const auto append = [&](const std::string& part) {
            for (char c : part) out->push_back(c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c);
        };
        if (!name.number && name.index < names().size()) append(names().text(name.index));
        else append(names().str(name));
    }
}

bool Object::is_a(const Class* c) const {
    for (const Class* k = cls; k; k = k->super_class())
        if (k == c) return true;
    return false;
}

Property* Struct::find_prop(Name n) const {
    if (perf::on) perf::bump(perf::kFindProp);
    // Structs with more than 16 properties carry an open-addressed table built
    // by build_prop_index at link time: two cache lines and one key compare in
    // the common case, instead of a scan over the inherited property list.
    if (!prop_index.empty()) {
        const uint64_t key = name_key(n);
        const size_t mask = prop_index.size() - 1;
        size_t slot = prop_slot_hash(key) & mask;
        for (;;) {
            const PropSlot& e = prop_index[slot];
            if (!e.prop) return nullptr;
            if (e.key == key) return e.prop;
            slot = (slot + 1) & mask;
        }
    }
    for (const Struct* s = this; s; s = s->super)
        for (Property* p : s->own_props)
            if (p->name == n) return p;
    return nullptr;
}

Linker::Linker() { objects_.push_back(nullptr); }  // id 0 = None
namespace {
uint64_t g_linker_generation = 0;
}
uint64_t linker_generation() { return g_linker_generation; }

Linker::~Linker() {
    animation_cache_.reset();
    // Destroy values while all class/struct layouts are still live. The
    // object shells are deleted in a separate pass by owned_'s destructor.
    for (const auto& o : owned_) {
        if (o->props) {
            struct_destroy(o->cls, o->props);
            std::free(o->props);
            o->props = nullptr;
            o->props_size = 0;
        }
        if (o->kind == ObjKind::ScriptStruct) {
            auto* ss = static_cast<ScriptStruct*>(o.get());
            if (!ss->defaults.empty()) struct_destroy(ss, ss->defaults.data());
        }
    }
    perf::native_slot.clear();
    ++g_linker_generation;
}

Class* Linker::own_class_shim(std::unique_ptr<Class> shim) {
    Class* cls = shim.get();
    owned_.push_back(std::move(shim));
    return cls;
}

// ---------------------------------------------------------------------------
// PathIndex
// ---------------------------------------------------------------------------
namespace {

uint64_t path_hash(std::string_view s) {
    uint64_t h = 1469598103934665603ull;  // FNV-1a
    for (char c : s) {
        h ^= uint64_t(static_cast<unsigned char>(c));
        h *= 1099511628211ull;
    }
    return h;
}

}  // namespace

PathIndex::~PathIndex() {
    for (Entry& e : entries_) delete[] e.more;
}

void PathIndex::reserve(size_t paths) {
    entries_.reserve(paths);
    if (paths * 2 > slots_.size()) rehash(paths * 2);
}

// Reuse the miss slot for insertion. The table is always at most half full.
size_t PathIndex::find_slot(const std::string& path, uint64_t hash) const {
    const size_t mask = slots_.size() - 1;
    size_t slot = hash & mask;
    while (slots_[slot]) {
        const Entry& e = entries_[slots_[slot] - 1];
        if (std::strcmp(text_.data() + e.text, path.c_str()) == 0) break;
        slot = (slot + 1) & mask;
    }
    return slot;
}

void PathIndex::rehash(size_t capacity) {
    // Power of two, at least twice the entries (0.5 load).
    size_t cap = 1024;
    while (cap < capacity) cap *= 2;
    slots_.assign(cap, 0);
    const size_t mask = cap - 1;
    for (size_t i = 0; i < entries_.size(); ++i) {
        const uint64_t h = path_hash(text_.data() + entries_[i].text);
        size_t probe = 0;
        while (slots_[(h + probe) & mask] != 0) ++probe;
        slots_[(h + probe) & mask] = uint32_t(i + 1);
    }
}

void PathIndex::add(const std::string& path, Object* object) {
    if (slots_.empty()) rehash(1);
    const uint64_t hash = path_hash(path);
    size_t slot = find_slot(path, hash);
    if (slots_[slot]) {
        Entry* e = &entries_[slots_[slot] - 1];
        if (e->count == 1) {
            Object** more = new Object*[2];
            more[0] = e->first;
            more[1] = object;
            e->first = nullptr;
            e->more = more;
            e->count = 2;
        } else {
            Object** more = new Object*[e->count + 1];
            for (uint32_t i = 0; i < e->count; ++i) more[i] = e->more[i];
            more[e->count] = object;
            delete[] e->more;
            e->more = more;
            ++e->count;
        }
        return;
    }
    if (entries_.size() * 2 >= slots_.size()) {
        rehash((entries_.size() + 1) * 2);
        slot = find_slot(path, hash);
    }
    Entry e;
    e.text = uint32_t(text_.size());
    e.count = 1;
    e.first = object;
    text_.insert(text_.end(), path.begin(), path.end());
    text_.push_back('\0');
    entries_.push_back(e);
    slots_[slot] = uint32_t(entries_.size());
}

Object* const* PathIndex::lookup(const std::string& path, size_t* count) const {
    if (slots_.empty()) return nullptr;
    const uint32_t index = slots_[find_slot(path, path_hash(path))];
    if (!index) return nullptr;
    const Entry* e = &entries_[index - 1];
    if (count) *count = e->count;
    return e->count == 1 ? &e->first : e->more;
}

PathIndex::Memory PathIndex::memory() const {
    Memory m;
    m.text = text_.capacity();
    m.entries = entries_.capacity() * sizeof(Entry);
    m.slots = slots_.capacity() * sizeof(uint32_t);
    m.duplicates = 0;
    for (const Entry& e : entries_)
        if (e.count > 1) m.duplicates += uint64_t(e.count) * sizeof(Object*);
    return m;
}

void PathIndex::compact() {
    text_.shrink_to_fit();
    entries_.shrink_to_fit();
}

void Linker::error(const std::string& msg) {
    if (errors_.size() < 2000) errors_.push_back(msg);
}

void Linker::add_package(std::unique_ptr<Package> p) {
    if (!p) {
        error("add_package: null package");
        return;
    }
    p->link_slot_ = packages_.size();
    packages_.push_back(std::move(p));
    links_.emplace_back();
}

Object* Linker::make_object(ObjKind kind, PropKind pk) {
    std::unique_ptr<Object> o;
    switch (kind) {
    case ObjKind::Class: o.reset(new Class()); break;
    case ObjKind::ScriptStruct: o.reset(new ScriptStruct()); break;
    case ObjKind::State: o.reset(new State()); break;
    case ObjKind::Function: o.reset(new Function()); break;
    case ObjKind::Enum: o.reset(new Enum()); break;
    case ObjKind::Const: o.reset(new Const()); break;
    case ObjKind::Property: {
        auto* p = new Property();
        p->pk = pk;
        o.reset(p);
        break;
    }
    default: o.reset(new Object()); break;
    }
    o->kind = kind;
    o->id = allocate_object_id(o.get());
    owned_.push_back(std::move(o));
    return owned_.back().get();
}

uint32_t Linker::allocate_object_id(Object* object) {
    if (free_object_ids_.empty()) {
        const auto id = uint32_t(objects_.size());
        objects_.push_back(object);
        return id;
    }
    const auto id = free_object_ids_.back();
    free_object_ids_.pop_back();
    objects_[id] = object;
    return id;
}

bool Linker::open_particle_image(const Package& package, PackageLinks& links, std::string* error) {
    if (particle_directory_.empty()) return true;
    const auto& exports = package.exports();
    for (size_t i = 0; i < exports.size(); ++i) {
        if (exports[i].object_flags & RF_ClassDefaultObject ||
            package.class_name_of_export(i) != "ParticleSystem") continue;
        auto image = std::make_shared<apt::Image>();
        if (!image->open(particle_directory_ + "/" + package.name() + ".apt", package, error))
            return false;
        links.omitted_ids.reserve(image->count(apt::Omitted));
        links.particles = std::move(image);
        break;
    }
    return true;
}

bool Linker::configure_particle_cook(std::string directory, std::string* error) {
    particle_directory_ = std::move(directory);
    for (size_t i = 0; i < packages_.size(); ++i)
        if (!open_particle_image(*packages_[i], links_[i], error)) return false;
    return true;
}

const apt::Image* Linker::particle_image(const Package* package) const {
    for (size_t i = 0; i < packages_.size(); ++i)
        if (packages_[i].get() == package) return links_[i].particles.get();
    return nullptr;
}

std::shared_ptr<const apt::Image> Linker::share_particle_image(const Package* package) const {
    for (size_t i = 0; i < packages_.size(); ++i)
        if (packages_[i].get() == package) return links_[i].particles;
    return {};
}

bool Linker::omit_particle_export(PackageLinks& links, size_t index) {
    if (!links.particles || !links.particles->omits(uint32_t(index + 1))) return false;
    // Keep dense VM operand IDs for all surviving exports. Streamed holes
    // return to the same free list as the other slots upon package unload.
    links.omitted_ids.push_back(allocate_object_id(nullptr));
    return true;
}

static ObjKind kind_from_class_name(const std::string& c, PropKind* pk) {
    *pk = prop_kind_from_class(c);
    if (*pk != PropKind::None) return ObjKind::Property;
    if (c == "Class") return ObjKind::Class;
    if (c == "Function") return ObjKind::Function;
    if (c == "State") return ObjKind::State;
    if (c == "ScriptStruct") return ObjKind::ScriptStruct;
    if (c == "Enum") return ObjKind::Enum;
    if (c == "Const") return ObjKind::Const;
    if (c == "Package") return ObjKind::Package;
    return ObjKind::Object;
}

ObjKind Linker::ExportKinds::get(const Package& package, size_t index, PropKind* pk) {
    auto [it, added] = kinds.try_emplace(package.exports()[index].class_index);
    auto& kind = it->second;
    if (added) kind.first = kind_from_class_name(package.class_name_of_export(index), &kind.second);
    *pk = kind.second;
    return kind.first;
}

void Linker::create_shells() {
    size_t count = 0;
    for (const auto& pkg : packages_) count += pkg->exports().size();
    objects_.reserve(objects_.size() + count + packages_.size());
    owned_.reserve(owned_.size() + count + packages_.size());
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        // One package object per file.
        std::string key = NameTable::lower(p->name());
        if (!package_objects_.count(key)) {
            Object* po = make_object(ObjKind::Package, PropKind::None);
            po->name = p->fname();
            package_objects_[key] = po;
        }
        auto& L = links_[pi];
        ExportKinds kinds;
        L.exports.resize(p->exports().size());
        for (size_t e = 0; e < p->exports().size(); ++e) {
            if (omit_particle_export(L, e)) continue;
            PropKind pk;
            ObjKind k = kinds.get(*p, e, &pk);
            L.has_fields |= k != ObjKind::Object && k != ObjKind::Package;
            Object* o = make_object(k, pk);
            const ExportEntry& ex = p->exports()[e];
            o->name = ex.name;
            o->flags = ex.object_flags;
            o->package = p;
            o->export_index = int32_t(e);
            L.exports[e] = o;
        }
        stats_.exports += int(p->exports().size());
        stats_.imports += int(p->imports().size());
    }
    // A loose file's top-level groups still belong to the file. Only a
    // forced package represents another package's root in a cooked map.
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        auto& L = links_[pi];
        Object* pkg_obj = package_objects_[NameTable::lower(p->name())];
        for (size_t e = 0; e < p->exports().size(); ++e) {
            const ExportEntry& ex = p->exports()[e];
            Object* o = L.exports[e];
            if (!o) continue;
            if (ex.outer > 0)
                o->outer = L.exports[size_t(ex.outer - 1)];
            else if (o->kind == ObjKind::Package && ex.outer == 0 && ex.forced_export())
                o->outer = nullptr;
            else
                o->outer = pkg_obj;  // outer < 0 (import outer) fixed in resolve_imports
        }
    }
}

// Core classes that are implemented natively and never exported by Core.u.
void Linker::create_intrinsics() {
    static const char* const intrinsic[] = {
        "Class", "Function", "State", "Struct", "ScriptStruct", "Field", "Enum", "Const",
        "Property", "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty",
        "ObjectProperty", "ClassProperty", "ComponentProperty", "NameProperty", "StrProperty",
        "StructProperty", "ArrayProperty", "MapProperty", "DelegateProperty",
        "InterfaceProperty", "Package", "TextBuffer", "Linker", "LinkerLoad", "LinkerSave",
        "MetaData", "ObjectRedirector",
    };
    std::string core = "core";
    if (!package_objects_.count(core)) {
        Object* po = make_object(ObjKind::Package, PropKind::None);
        po->name = names().make("Core");
        package_objects_[core] = po;
    }
    Object* core_pkg = package_objects_[core];
    for (const char* n : intrinsic) {
        std::string path = std::string("core.") + NameTable::lower(n);
        // Core.MetaData also names a metadata instance in the PC package.
        if (find_class(path)) continue;
        Class* c = static_cast<Class*>(make_object(ObjKind::Class, PropKind::None));
        c->name = names().make(n);
        c->outer = core_pkg;
        c->intrinsic = true;
        c->parsed = true;
        c->linked = true;
        by_path_.add(path, c);
    }
}

void Linker::register_paths() {
    if (profile() == GameProfile::MirrorsEdge)
        by_path_.reserve(objects_.size() + size_t(stats_.imports));
    for (auto& kv : package_objects_) by_path_.add(kv.first, kv.second);
    std::string key;
    for (auto& L : links_)
        for (Object* o : L.exports) {
            if (!o) continue;
            lowered_path(o, &key);
            by_path_.add(key, o);
        }
}

static const char* kind_class_name(const Object* o) {
    switch (o->kind) {
    case ObjKind::Class: return "Class";
    case ObjKind::Function: return "Function";
    case ObjKind::State: return "State";
    case ObjKind::ScriptStruct: return "ScriptStruct";
    case ObjKind::Enum: return "Enum";
    case ObjKind::Const: return "Const";
    case ObjKind::Package: return "Package";
    case ObjKind::Property: return prop_kind_name(static_cast<const Property*>(o)->pk);
    default: return nullptr;
    }
}

Object* Linker::find(const std::string& path, const char* class_name) const {
    size_t count = 0;
    Object* const* list = by_path_.lookup(NameTable::lower(path), &count);
    if (!list || count == 0) return nullptr;
    if (!class_name || count == 1) return list[0];
    for (size_t i = 0; i < count; ++i) {
        Object* o = list[i];
        const char* k = kind_class_name(o);
        if (k ? NameTable::lower(k) == NameTable::lower(class_name)
              : (o->cls && NameTable::lower(names().str(o->cls->name)) ==
                               NameTable::lower(class_name)))
            return o;
    }
    return list[0];
}

Class* Linker::find_class(const std::string& path) const {
    Object* o = find(path, "Class");
    return o && o->kind == ObjKind::Class ? static_cast<Class*>(o) : nullptr;
}

Object* Linker::find_import(const Package& source, const ImportEntry& im,
                            const std::string& path) const {
    // PC CreateImport (0x1124944, 0x11249e6) resolves a positive outer
    // through the export table and looks up both words of the FName.
    // A cooked import can name a local forced export as its outer. Its
    // counterpart in a loose file has a different outer pointer, but the
    // same sequence of FNames. Classes have not yet been linked at startup.
    if (im.outer <= 0) return find(path, names().str(im.class_name).c_str());
    size_t count = 0;
    Object* const* list = by_path_.lookup(NameTable::lower(path), &count);
    Object* owner = nullptr;
    Object* alias = nullptr;
    for (size_t i = 0; i < count; ++i) {
        Object* o = list[i];
        if (!o->package || o->export_index < 0 || o->name != im.name) continue;
        const Package& p = *o->package;
        const auto& ex = p.exports()[size_t(o->export_index)];
        const int32_t cls = ex.class_index;
        if (cls == 0) {
            if (im.class_name != names().make("Class") || im.class_package != names().make("Core"))
                continue;
        } else {
            if (p.index_name(cls) != im.class_name) continue;
            const int32_t class_outer = p.index_outer(cls);
            if ((class_outer ? p.index_name(class_outer) : p.fname()) != im.class_package) continue;
        }

        const Object* outer = o->outer;
        int32_t index = im.outer;
        for (int depth = 0; depth < 64 && index && outer; ++depth) {
            if (source.index_name(index) != outer->name) break;
            index = source.index_outer(index);
            outer = outer->outer;
        }
        if (index || outer) continue;

        // Several maps may carry forced copies of one qualified object.
        // Prefer its defining file and reject competing definitions.
        if (ex.forced_export()) {
            if (!alias) alias = o;
        } else {
            if (owner && owner != o) return nullptr;
            owner = o;
        }
    }
    return owner ? owner : alias;
}

void Linker::resolve_imports() {
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        auto& L = links_[pi];
        L.imports.assign(p->imports().size(), nullptr);
        // Imports can reference later imports as outers: iterate to a fixed point
        // and report what is still unresolved on the last pass.
        for (int pass = 0; pass < 8; ++pass) {
        bool progress = false, last = pass == 7;
        for (size_t i = 0; i < p->imports().size(); ++i) {
            if (L.imports[i]) continue;
            const ImportEntry& im = p->imports()[i];
            std::string path = p->path_of(-int32_t(i) - 1);
            Object* o = find_import(*p, im, path);
            if (!o && im.outer == 0) {
                // A package we did not load: give it a placeholder package object.
                std::string key = NameTable::lower(path);
                auto pit = package_objects_.find(key);
                if (pit == package_objects_.end()) {
                    Object* po = make_object(ObjKind::Package, PropKind::None);
                    po->name = im.name;
                    package_objects_[key] = po;
                    by_path_.add(key, po);
                    o = po;
                } else {
                    o = pit->second;
                }
            }
            if (!o) {
                // Native-only engine objects (classes registered in C++, and the
                // properties those classes declare natively): synthesize a
                // placeholder under the resolved outer. Touching one at run
                // time is reported by the VM.
                Object* outer = im.outer < 0 ? L.imports[size_t(-im.outer - 1)] : nullptr;
                if (outer) {
                    PropKind pk;
                    ObjKind k = kind_from_class_name(names().str(im.class_name), &pk);
                    o = make_object(k, pk);
                    o->name = im.name;
                    o->outer = outer;
                    o->synthesized = true;
                    o->parsed = true;
                    if (k == ObjKind::Class) {
                        auto* c = static_cast<Class*>(o);
                        c->intrinsic = true;
                        c->linked = true;
                    }
                    by_path_.add(NameTable::lower(path), o);
                    ++stats_.imports_synthesized;
                }
            }
            if (!o && last) {
                ++stats_.imports_unresolved;
                error(p->name() + ": unresolved import " + path + " (" +
                      names().str(im.class_name) + ")");
            }
            if (o) progress = true;
            L.imports[i] = o;
        }
        if (!progress && !last) pass = 6;  // nothing changed: go straight to reporting
        }
        // Exports whose outer is an import.
        for (size_t e = 0; e < p->exports().size(); ++e) {
            int32_t outer = p->exports()[e].outer;
            if (outer < 0 && L.exports[e]) L.exports[e]->outer = L.imports[size_t(-outer - 1)];
        }
    }
}

Object* Linker::find_export_child(const Object* outer, Name base_class) const {
    if (!outer) return nullptr;
    if (outer == last_outer_ && base_class == last_child_class_) return last_child_;
    Object* first = nullptr;
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        const auto& links = links_[pi];
        if (packages_[pi].get() != outer->package &&
            std::find(links.imports.begin(), links.imports.end(), outer) == links.imports.end())
            continue;
        for (Object* child : links.exports) {
            if (!child || child->outer != outer || (first && child->id >= first->id)) continue;
            for (const Class* cls = child->cls; cls; cls = cls->super_class()) {
                if (cls->name != base_class) continue;
                first = child;
                break;
            }
        }
    }
    last_outer_ = outer;
    last_child_class_ = base_class;
    last_child_ = first;
    return first;
}

std::vector<Object*> Linker::export_children(const Object* outer, const Class* base) const {
    std::vector<Object*> children;
    if (!outer || !outer->package) return children;
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        const auto& links = links_[pi];
        // An external child can only name its outer through a resolved import.
        if (packages_[pi].get() != outer->package &&
            std::find(links.imports.begin(), links.imports.end(), outer) == links.imports.end())
            continue;
        for (Object* child : links.exports)
            if (child && child->outer == outer && (!base || child->is_a(base))) children.push_back(child);
    }
    // Streaming can reuse slots, so export order alone is insufficient.
    std::sort(children.begin(), children.end(),
              [](const Object* a, const Object* b) { return a->id < b->id; });
    return children;
}

Object* Linker::resolve(const Package* p, int32_t index) const {
    if (!index || !p || p->link_slot_ >= packages_.size() ||
        packages_[p->link_slot_].get() != p) return nullptr;
    const auto& L = links_[p->link_slot_];
    if (index > 0) return size_t(index) <= L.exports.size() ? L.exports[size_t(index - 1)] : nullptr;
    const size_t i = size_t(-(index + 1));
    return i < L.imports.size() ? L.imports[i] : nullptr;
}

void Linker::resolve_classes() {
    Class* class_class = find_class("Core.Class");
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        auto& L = links_[pi];
        for (size_t e = 0; e < p->exports().size(); ++e) {
            const ExportEntry& ex = p->exports()[e];
            Object* o = L.exports[e];
            if (!o) continue;
            if (ex.class_index == 0) {
                o->cls = class_class;
            } else {
                Object* c = resolve(p, ex.class_index);
                if (c && c->kind == ObjKind::Class) o->cls = static_cast<Class*>(c);
                else error(o->path() + ": class does not resolve to a Class");
            }
            o->archetype = resolve(p, ex.archetype);
        }
    }
}

// ---------------------------------------------------------------------------
// Field bodies. GOG retains editor metadata even in cooked script packages.
// ---------------------------------------------------------------------------
bool Linker::parse_field(Package* p, size_t e, Object* o) {
    Reader r = p->export_reader(e);
    const bool me = p->summary().is_me();
    auto obj = [&](int32_t idx) { return resolve(p, idx); };
    std::string why;

    // UObject: state frame, net index, tagged properties (none for fields).
    if (p->summary().has_state_frame(o->flags)) {
        r.i32();          // Node
        r.i32();          // StateNode
        r.u64();          // ProbeMask (QWORD before v691)
        r.skip(p->summary().latent_bytes());
        int32_t n = r.i32();
        if (n < 0 || n > 64) r.fail();
        r.skip(size_t(n > 0 ? n : 0) * 12);  // StateStack: State, Node, Offset
        // Offset follows only when Node != 0; re-read Node to know.
        Reader peek = p->export_reader(e);
        int32_t node = peek.i32();
        if (node != 0) r.i32();
    }
    r.i32();  // NetIndex
    if (o->kind != ObjKind::Class) {
        Name none = p->read_name(r);
        if (!none.none()) {
            why = "unexpected tagged property " + names().str(none);
            r.fail();
        }
    }

    // UField.
    Field* f = static_cast<Field*>(o);
    Object* super_field = obj(r.i32());
    f->next = static_cast<Field*>(obj(r.i32()));

    if (o->kind == ObjKind::Enum) {
        auto* en = static_cast<Enum*>(o);
        int32_t n = r.i32();
        if (n < 0 || n > 4096) r.fail();
        for (int32_t i = 0; r.ok() && i < n; ++i) en->values.push_back(p->read_name(r));
    } else if (o->kind == ObjKind::Const) {
        static_cast<Const*>(o)->value = r.fstring();
    } else if (o->kind == ObjKind::Property) {
        auto* pr = static_cast<Property*>(o);
        pr->array_dim = r.i32();
        pr->prop_flags = r.u64();
        if (me) {
            p->read_name(r);  // category
            r.i32();          // legacy property metadata
        }
        if (pr->prop_flags & CPF_Net) pr->rep_offset = r.u16();
        switch (pr->pk) {
        case PropKind::Byte:
        case PropKind::Object:
        case PropKind::Component:
        case PropKind::Interface:
        case PropKind::Struct:
        case PropKind::Array: pr->ref = obj(r.i32()); break;
        case PropKind::Class:
        case PropKind::Map:
        case PropKind::Delegate:
            pr->ref = obj(r.i32());
            pr->ref2 = obj(r.i32());
            break;
        default: break;
        }
        if (pr->array_dim < 1 || pr->array_dim > 4096) {
            why = "bad ArrayDim";
            r.fail();
        }
    } else {
        // UStruct.
        Struct* s = static_cast<Struct*>(o);
        if (super_field && (super_field->kind == ObjKind::Class ||
                            super_field->kind == ObjKind::State ||
                            super_field->kind == ObjKind::ScriptStruct ||
                            super_field->kind == ObjKind::Function))
            s->super = static_cast<Struct*>(super_field);
        else if (super_field)
            why = "SuperField is not a struct";
        if (me) r.i32();  // script text
        s->children = static_cast<Field*>(obj(r.i32()));
        if (me) r.skip(12);  // C++ text, line, text position
        s->script_size_mem = r.i32();
        s->script_size_disk = me ? s->script_size_mem : r.i32();
        if (s->script_size_disk < 0 || size_t(s->script_size_disk) > r.remaining()) r.fail();
        if (r.ok() && s->script_size_disk > 0) {
            ++stats_.scripts;
            std::string err;
#ifndef __vita__
            const uint64_t start = boot_timing.enabled ? activation_clock() : 0;
#endif
            const bool ok = transcode_script(*p, *this, r, s->script_size_disk, s->script, &err);
#ifndef __vita__
            if (boot_timing.enabled) boot_timing.transcode_us += activation_clock() - start;
#endif
            if (!ok) {
                ++stats_.scripts_failed;
                error(o->path() + ": bytecode: " + err);
                return false;
            }
            if (int32_t(s->script.size()) != s->script_size_mem) {
                ++stats_.scripts_failed;
                char buf[128];
                std::snprintf(buf, sizeof buf, ": bytecode memory size %d != stored %d (disk %d)",
                              int(s->script.size()), s->script_size_mem, s->script_size_disk);
                error(o->path() + buf);
            } else {
                ++stats_.scripts_ok;
            }
            stats_.script_bytes_disk += s->script_size_disk;
            stats_.script_bytes_mem += s->script_size_mem;
        }
        switch (o->kind) {
        case ObjKind::ScriptStruct: {
            auto* ss = static_cast<ScriptStruct*>(o);
            ss->struct_flags = r.u32();
            ss->defaults_offset = int32_t(r.pos());
            r.seek(r.size());  // tagged defaults are read after layout
            break;
        }
        case ObjKind::Function: {
            auto* fn = static_cast<Function*>(o);
            fn->inative = r.u16();
            fn->oper_precedence = r.u8();
            fn->func_flags = r.u32();
            if (fn->func_flags & FUNC_Net) fn->rep_offset = r.u16();
            fn->friendly = me ? p->read_name(r) : fn->name;
            ++stats_.functions;
            break;
        }
        case ObjKind::State:
        case ObjKind::Class: {
            auto* st = static_cast<State*>(o);
            st->probe_mask = r.u64();
            st->ignore_mask = r.u64();
            st->label_table_offset = r.u16();
            st->state_flags = r.u32();
            int32_t n = r.i32();
            if (n < 0 || n > 65536) r.fail();
            for (int32_t i = 0; r.ok() && i < n; ++i) {
                Name fname = p->read_name(r);
                st->func_map.emplace_back(fname, obj(r.i32()));
            }
            if (o->kind == ObjKind::State) {
                ++stats_.states;
                break;
            }
            auto* c = static_cast<Class*>(o);
            c->class_flags = r.u32();
            if (me) r.u8();
            c->within = obj(r.i32());
            c->config_name = p->read_name(r);
            auto read_categories = [&] {
                int32_t count = r.i32();
                if (count < 0 || size_t(count) > r.remaining() / 8) r.fail();
                for (int32_t i = 0; r.ok() && i < count; ++i) p->read_name(r);
            };
            if (me) read_categories();
            n = r.i32();
            if (n < 0 || n > 65536) r.fail();
            for (int32_t i = 0; r.ok() && i < n; ++i) {
                Name cn = p->read_name(r);
                c->component_defaults.emplace_back(cn, obj(r.i32()));
            }
            n = r.i32();
            if (n < 0 || n > 4096) r.fail();
            for (int32_t i = 0; r.ok() && i < n; ++i) {
                Object* ic = obj(r.i32());
                c->interfaces.emplace_back(ic, obj(r.i32()));
            }
            if (me) read_categories();
            else c->dll_bind_name = p->read_name(r);
            c->cdo = obj(r.i32());
            ++stats_.classes;
            break;
        }
        default: break;
        }
    }
    if (!r.ok() || r.remaining() != 0) {
        char buf[160];
        std::snprintf(buf, sizeof buf, ": body parse %s (pos %llu of %llu)%s%s",
                      r.ok() ? "left bytes" : "failed",
                      static_cast<unsigned long long>(r.pos()),
                      static_cast<unsigned long long>(r.size()),
                      why.empty() ? "" : ": ", why.c_str());
        error(o->path() + buf);
        return false;
    }
    o->parsed = true;
    return true;
}

void Linker::parse_fields() {
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        auto& L = links_[pi];
        for (size_t e = 0; e < p->exports().size(); ++e) {
            Object* o = L.exports[e];
            if (!o || o->kind == ObjKind::Object || o->kind == ObjKind::Package) continue;
            if (parse_field(p, e, o)) ++stats_.fields_parsed;
            else ++stats_.fields_failed;
        }
    }
}

// ---------------------------------------------------------------------------
// Layout. The runtime chooses its own offsets (natives are reimplemented
// against them), with UE3's packing rules for consecutive bools.
// ---------------------------------------------------------------------------
static int32_t align_up(int32_t v, int32_t a) { return (v + a - 1) / a * a; }

bool Linker::elem_layout(Property* pr, int depth, int32_t* es, int32_t* ea) {
    const int32_t P = int32_t(sizeof(void*));
    switch (pr->pk) {
    case PropKind::Byte: *es = 1; *ea = 1; break;
    case PropKind::Int:
    case PropKind::Float:
    case PropKind::Bool: *es = 4; *ea = 4; break;
    case PropKind::Name: *es = 8; *ea = 4; break;
    case PropKind::Object:
    case PropKind::Class:
    case PropKind::Component:
    case PropKind::Map: *es = P; *ea = P; break;
    case PropKind::Interface: *es = 2 * P; *ea = P; break;
    case PropKind::Str:
    case PropKind::Array: *es = P + 8; *ea = P; break;
    case PropKind::Delegate: *es = align_up(P + 8, P); *ea = P; break;
    case PropKind::Struct: {
        auto* st = pr->ref && pr->ref->kind == ObjKind::ScriptStruct
                       ? static_cast<Struct*>(pr->ref) : nullptr;
        if (!st) { error(pr->path() + ": struct type missing"); return false; }
        if (!link_struct(st, depth + 1)) return false;
        *ea = st->min_align;
        *es = align_up(st->props_size, *ea);
        break;
    }
    default: error(pr->path() + ": unknown property kind"); return false;
    }
    return true;
}

// Array inner properties (and map keys/values) are not in any struct's child
// list; give them an element layout at offset 0.
void Linker::link_inner_props() {
    for (Object* o : objects_) {
        if (!o || o->kind != ObjKind::Property) continue;
        auto* pr = static_cast<Property*>(o);
        if (pr->pk != PropKind::Array && pr->pk != PropKind::Map) continue;
        for (Object* in : {pr->ref, pr->pk == PropKind::Map ? pr->ref2 : nullptr}) {
            if (!in || in->kind != ObjKind::Property) continue;
            auto* ip = static_cast<Property*>(in);
            if (ip->elem_size) continue;
            int32_t es = 0, ea = 1;
            if (!elem_layout(ip, 0, &es, &ea)) continue;
            ip->offset = 0;
            ip->elem_size = es;
            if (ip->pk == PropKind::Bool) ip->bool_mask = 1;
        }
    }
}

bool Linker::link_struct(Struct* s, int depth) {
    if (s->linked) return true;
    if (depth > 64) { error(s->path() + ": layout recursion"); return false; }
    int32_t size = 0, align = 1;
    if (s->super) {
        if (!link_struct(s->super, depth + 1)) return false;
        size = s->super->props_size;
        align = s->super->min_align;
        s->all_props = s->super->all_props;
    }
    Property* prev_bool = nullptr;
    int guard = 0;
    for (Field* f = s->children; f && guard < 100000; f = f->next, ++guard) {
        if (f->kind != ObjKind::Property) continue;
        auto* pr = static_cast<Property*>(f);
        int32_t es = 0, ea = 1;
        if (!elem_layout(pr, depth, &es, &ea)) return false;
        const bool packable = pr->pk == PropKind::Bool && pr->array_dim == 1 &&
                              !(pr->prop_flags & CPF_Parm);
        if (packable && prev_bool && prev_bool->bool_mask != 0x80000000u) {
            pr->offset = prev_bool->offset;
            pr->bool_mask = prev_bool->bool_mask << 1;
            pr->elem_size = 4;
        } else {
            pr->elem_size = es;
            pr->offset = align_up(size, ea);
            if (pr->pk == PropKind::Bool) pr->bool_mask = 1;
            size = pr->offset + es * pr->array_dim;
            align = std::max(align, ea);
        }
        pr->header = HeaderProperty::None;
        const bool pc_object = pr->pk == PropKind::Object && pr->package && pr->package->summary().is_me();
        if ((pr->pk == PropKind::Class || pr->pk == PropKind::Name || pc_object) &&
            pr->outer && pr->outer->path() == "Core.Object") {
            const std::string& field = names().str(pr->name);
            if (pr->pk == PropKind::Class && field == "Class") pr->header = HeaderProperty::Class;
            if (pr->pk == PropKind::Name && field == "Name") pr->header = HeaderProperty::Name;
            if (pc_object && field == "Outer") pr->header = HeaderProperty::Outer;
        }
        prev_bool = packable ? pr : nullptr;
        s->own_props.push_back(pr);
        s->all_props.push_back(pr);
    }
    s->props_size = size;
    s->min_align = align;
    s->linked = true;
    build_prop_index(s);

    if (s->kind == ObjKind::ScriptStruct) {
        auto* ss = static_cast<ScriptStruct*>(s);
        ss->trivial_destroy = true;
        bool contiguous = true;
        int32_t covered = 0;
        for (const Property* p : ss->all_props) {
            ss->trivial_destroy &= !prop_requires_destroy(p);
            bool exact_copy = false;
            switch (p->pk) {
            case PropKind::Byte: exact_copy = p->elem_size == 1; break;
            case PropKind::Int:
            case PropKind::Float: exact_copy = p->elem_size == 4; break;
            case PropKind::Struct: {
                const auto* child = static_cast<const ScriptStruct*>(p->ref);
                exact_copy = child->trivial_copy && p->elem_size == child->props_size;
                break;
            }
            default: break;
            }
            contiguous &= exact_copy && p->offset == covered && p->array_dim > 0;
            covered = p->offset + p->size();
        }
        ss->trivial_copy = contiguous && covered == ss->props_size && covered > 0;
    }

    if (s->kind == ObjKind::Function) {
        auto* fn = static_cast<Function*>(s);
        fn->has_out_parms = false;
        fn->has_owning_locals = false;
        for (Property* pr : s->own_props) {
            const bool out = pr->prop_flags & CPF_OutParm;
            fn->has_out_parms |= out;
            if (!(pr->prop_flags & CPF_ReturnParm) && (!out || (pr->prop_flags & CPF_OptionalParm)))
                fn->has_owning_locals |= prop_requires_destroy(pr);
            if (!(pr->prop_flags & CPF_Parm)) continue;
            ++fn->num_parms;
            fn->parms_size = pr->offset + pr->size();
            if (pr->prop_flags & CPF_ReturnParm) fn->return_prop = pr;
        }
    }
    return true;
}

void Linker::link_structs() {
    for (Object* o : objects_) {
        if (!o) continue;
        if (o->kind == ObjKind::Class || o->kind == ObjKind::State ||
            o->kind == ObjKind::ScriptStruct || o->kind == ObjKind::Function) {
            auto* s = static_cast<Struct*>(o);
            if (s->parsed && !s->linked) link_struct(s);
        }
    }
    // The field vectors were grown by push_back while the graph was built;
    // give the spare capacity back (own_props/all_props are read at runtime,
    // so they keep their contents, just not the doubling slack).
    for (Object* o : objects_) {
        if (!o) continue;
        if (o->kind == ObjKind::Class || o->kind == ObjKind::State ||
            o->kind == ObjKind::ScriptStruct || o->kind == ObjKind::Function) {
            auto* s = static_cast<Struct*>(o);
            s->own_props.shrink_to_fit();
            s->all_props.shrink_to_fit();
            if (s->script.capacity() > s->script.size()) s->script.shrink_to_fit();
            if (o->kind == ObjKind::Class || o->kind == ObjKind::State) {
                auto* st = static_cast<State*>(o);
                st->func_map.shrink_to_fit();
                st->funcs.rehash(0);
            }
            if (o->kind == ObjKind::Class) {
                auto* c = static_cast<Class*>(o);
                c->component_defaults.shrink_to_fit();
                c->interfaces.shrink_to_fit();
            }
        } else if (o->kind == ObjKind::Enum) {
            static_cast<Enum*>(o)->values.shrink_to_fit();
        }
    }
}

void Linker::build_function_tables() {
    for (Object* o : objects_) {
        if (!o) continue;
        if (o->kind == ObjKind::Function) {
            auto* fn = static_cast<Function*>(o);
            if (fn->outer && (fn->outer->kind == ObjKind::State || fn->outer->kind == ObjKind::Class))
                static_cast<State*>(fn->outer)->funcs[name_key(fn->name)] = fn;
            if ((fn->func_flags & FUNC_Native) && fn->inative != 0) {
                auto it = natives_.find(fn->inative);
                if (it != natives_.end() && it->second != fn)
                    error("native index " + std::to_string(fn->inative) + " shared by " +
                          it->second->path() + " and " + fn->path());
                else
                    natives_[fn->inative] = fn;
            }
        }
    }
}

Function* Linker::find_function(const Class* cls, Name name) const {
    for (const Class* c = cls; c; c = c->super_class()) {
        auto it = c->funcs.find(name_key(name));
        if (it != c->funcs.end()) return it->second;
    }
    return nullptr;
}

bool Linker::link() {
    for (const auto& p : packages_) {
        if (p->summary().is_me() != (profile() == GameProfile::MirrorsEdge)) {
            error("mixed game profiles: " + p->name());
            return false;
        }
    }
    create_shells();
    register_paths();
    create_intrinsics();
    resolve_imports();
    resolve_classes();
    parse_fields();
    link_structs();
    link_inner_props();
    build_function_tables();
    by_path_.compact();
    last_outer_ = last_child_ = nullptr;
    ++binding_revision_;
    return true;
}

namespace {

uint64_t object_struct_bytes(const Object* o) {
    switch (o->kind) {
    case ObjKind::Class: return sizeof(Class);
    case ObjKind::ScriptStruct: return sizeof(ScriptStruct);
    case ObjKind::State: return sizeof(State);
    case ObjKind::Function: return sizeof(Function);
    case ObjKind::Enum: return sizeof(Enum);
    case ObjKind::Const: return sizeof(Const);
    case ObjKind::Property: return sizeof(Property);
    default: return sizeof(Object);
    }
}

// Heap bytes of a std::string after the small-string buffer: libstdc++ keeps 15
// characters inline, libc++ 22. The host (libc++) therefore reports a few bytes
// less for the same text than the Vita build; the residual in the heap sample
// covers the difference.
uint64_t string_heap_bytes(const std::string& s) {
    return s.capacity() >= 32 ? uint64_t(s.capacity()) + 1 : 0;
}

// Bytes held by the Str/Array payloads inside one property value. ScriptArray::max
// is the allocated element capacity, so max * stride is the block array_resize()
// handed to realloc. Str elements inside arrays and structs are walked too, so a
// nested value cannot hide from the count. Depth is bounded like the parsers.
uint64_t value_storage_bytes(const Property* p, const uint8_t* v, int depth) {
    if (!p || !v || depth > 8) return 0;
    switch (p->pk) {
    case PropKind::Str: {
        ScriptArray a;
        std::memcpy(&a, v, sizeof a);
        return a.data && a.max > 0 ? uint64_t(a.max) : 0;
    }
    case PropKind::Array: {
        ScriptArray a;
        std::memcpy(&a, v, sizeof a);
        const Property* in = prop_inner(p);
        if (!a.data || !in) return 0;
        const int32_t stride = prop_element_stride(in);
        uint64_t total = a.max > 0 && stride > 0 ? uint64_t(a.max) * uint64_t(stride) : 0;
        if (in->pk == PropKind::Str || in->pk == PropKind::Struct) {
            for (int32_t i = 0; i < a.num && stride > 0; ++i)
                total += value_storage_bytes(in, static_cast<const uint8_t*>(a.data) +
                                                     size_t(i) * size_t(stride), depth + 1);
        }
        return total;
    }
    case PropKind::Struct: {
        const Struct* s = prop_struct_type(p);
        if (!s) return 0;
        uint64_t total = 0;
        for (const Property* sub : s->all_props) {
            if (!sub || sub->offset < 0) continue;
            const int32_t stride = prop_element_stride(sub);
            for (int32_t i = 0; i < std::max(sub->array_dim, 1) && stride > 0; ++i)
                total += value_storage_bytes(sub, v + sub->offset + size_t(i) * size_t(stride),
                                             depth + 1);
        }
        return total;
    }
    default:
        return 0;
    }
}

uint64_t value_storage_bytes_for(const Struct* cls, const uint8_t* value) {
    if (!cls || !value) return 0;
    uint64_t total = 0;
    for (const Property* sub : cls->all_props) {
        if (!sub || sub->offset < 0) continue;
        const int32_t stride = prop_element_stride(sub);
        for (int32_t i = 0; i < std::max(sub->array_dim, 1) && stride > 0; ++i)
            total += value_storage_bytes(sub, value + sub->offset + size_t(i) * size_t(stride), 0);
    }
    return total;
}

}  // namespace

MemoryReport Linker::memory_report() const {
    MemoryReport r;
    std::map<std::string, MemoryReport::Row> rows;
    auto row = [&](const std::string& name) -> MemoryReport::Row& {
        auto it = rows.find(name);
        if (it != rows.end()) return it->second;
        MemoryReport::Row fresh;
        fresh.package = name;
        return rows.emplace(name, fresh).first->second;
    };

    for (const auto& p : packages_) {
        if (!p) continue;
        const Package::Memory m = p->memory();
        r.package_images += m.image;
        r.package_tables += m.tables;
        r.package_bodies += m.bodies + m.blob + m.prepared + m.retained_native;
        r.package_scratch += m.scratch;
        MemoryReport::Row& pr = row(p->name());
        pr.tables += m.tables;
        pr.bodies += m.bodies + m.body_slots + m.blob + m.retained_native;
        pr.scratch += m.scratch;
    }
    const std::string runtime_name = "<runtime>";
    for (const auto& up : owned_) {
        const Object* o = up.get();
        if (!o) continue;
        const std::string pkg = o->package ? o->package->name() : runtime_name;
        MemoryReport::Row& pr = row(pkg);
        const uint64_t structure = object_struct_bytes(o);
        r.object_structs += structure;
        pr.objects += structure;
        ++r.object_count;
        ++pr.object_count;
        if (o->props && o->cls) {
            const uint64_t n = uint64_t(std::max({1, o->props_size, o->cls->props_size}));
            r.property_values += n;
            r.property_buffers++;
            pr.props += n;
            const uint64_t values = value_storage_bytes_for(o->cls, o->props);
            r.value_storage += values;
            pr.values += values;
        }
        if (o->kind == ObjKind::Class || o->kind == ObjKind::State ||
            o->kind == ObjKind::ScriptStruct || o->kind == ObjKind::Function) {
            const auto* s = static_cast<const Struct*>(o);
            r.field_arrays += uint64_t(s->own_props.capacity()) * sizeof(Property*);
            r.field_arrays += uint64_t(s->all_props.capacity()) * sizeof(Property*);
            const uint64_t script = uint64_t(s->script.capacity());
            r.script_bytes += script;
            pr.scripts += script;
        }
        if (o->kind == ObjKind::ScriptStruct) {
            const auto* ss = static_cast<const ScriptStruct*>(o);
            const uint64_t defaults = uint64_t(ss->defaults.capacity());
            r.struct_defaults += defaults;
            pr.defaults += defaults;
        }
        if (o->kind == ObjKind::Class || o->kind == ObjKind::State) {
            const auto* st = static_cast<const State*>(o);
            r.field_arrays += uint64_t(st->func_map.capacity()) * sizeof(std::pair<Name, Object*>);
            r.field_arrays += uint64_t(st->funcs.bucket_count()) * sizeof(void*);
            r.field_arrays += uint64_t(st->funcs.size()) * 3 * sizeof(void*);
        }
        if (o->kind == ObjKind::Class) {
            const auto* c = static_cast<const Class*>(o);
            r.field_arrays +=
                uint64_t(c->component_defaults.capacity()) * sizeof(std::pair<Name, Object*>);
            r.field_arrays +=
                uint64_t(c->interfaces.capacity()) * sizeof(std::pair<Object*, Object*>);
        }
        if (o->kind == ObjKind::Enum) {
            const auto* en = static_cast<const Enum*>(o);
            r.field_arrays += uint64_t(en->values.capacity()) * sizeof(Name);
        }
        if (o->kind == ObjKind::Const) {
            const auto* cn = static_cast<const Const*>(o);
            r.field_arrays += string_heap_bytes(cn->value);
        }
    }

    r.object_slots = owned_.capacity() * sizeof(std::unique_ptr<Object>) +
                     objects_.capacity() * sizeof(Object*) + free_object_ids_.capacity() * sizeof(uint32_t);
    {
        const PathIndex::Memory m = by_path_.memory();
        r.path_text = m.text;
        r.path_slots = m.entries + m.slots + m.duplicates;
        r.path_entries = by_path_.size();
    }
    for (const auto& links : links_) if (links.particles)
        r.particle_images += links.particles->resident() + sizeof(apt::Image) +
                             links.omitted_ids.capacity() * sizeof(uint32_t);
    r.names = names().size();
    r.name_table = names().memory().total();

    for (auto& kv : rows) r.rows.push_back(kv.second);
    return r;
}


void PathIndex::remove(const std::unordered_set<Object*>& removed) {
    if (removed.empty() || entries_.empty()) return;
    const RemovalFilter dead(removed);

    // Keep insertion order, including the relative order of duplicate
    // candidates. Reuse the pools, with one temporary word per old key.
    std::vector<uint32_t> remap(entries_.size());
    // Exports from one package usually occupy a contiguous range. Slide
    // each run of surviving paths once, even when it contains many keys.
    size_t kept = 0, bytes = 0, run = 0;
    auto flush = [&](size_t end) {
        const size_t len = end - run;
        if (len && bytes != run) std::memmove(text_.data() + bytes, text_.data() + run, len);
        bytes += len;
    };
    for (size_t i = 0; i < entries_.size(); ++i) {
        Entry& e = entries_[i];
        if (e.count == 1) {
            if (dead.contains(e.first)) e.count = 0;
        } else {
            uint32_t live = 0;
            for (uint32_t j = 0; j < e.count; ++j) {
                if (!dead.contains(e.more[j])) e.more[live++] = e.more[j];
            }
            if (live != e.count) {
                Object** old = e.more;
                e.more = nullptr;
                if (live == 1) e.first = old[0];
                if (live > 1) {
                    e.more = new Object*[live];
                    std::copy_n(old, live, e.more);
                }
                delete[] old;
                e.count = live;
            }
        }
        if (!e.count) {
            flush(e.text);
            run = i + 1 < entries_.size() ? entries_[i + 1].text : text_.size();
            continue;
        }
        if (kept != i) {
            e.text = uint32_t(bytes + (e.text - run));
            entries_[kept] = e;
        }
        remap[i] = uint32_t(++kept);
    }
    if (kept == entries_.size()) return;
    flush(text_.size());
    entries_.resize(kept);
    text_.resize(bytes);

    // Start just past an empty slot so even a wrapping probe cluster is
    // visited in order. Only keys after a hole in the same cluster need
    // rehashing. Their new slots can never be ahead of the current slot.
    const size_t mask = slots_.size() - 1;
    size_t start = 0;
    while (slots_[start]) ++start;  // load factor <= 0.5
    bool hole = false;
    for (size_t step = 1; step < slots_.size(); ++step) {
        const size_t pos = (start + step) & mask;
        if (!slots_[pos]) {
            hole = false;
            continue;
        }
        const uint32_t v = remap[slots_[pos] - 1];
        slots_[pos] = v;
        if (!v) {
            hole = true;
        } else if (hole) {
            slots_[pos] = 0;
            size_t dst = path_hash(text_.data() + entries_[v - 1].text) & mask;
            while (slots_[dst]) dst = (dst + 1) & mask;
            slots_[dst] = v;
        }
    }
}

bool Linker::can_unload_package(const std::string& name) const {
    bool found = false;
    for (Object* o : objects_) {
        if (!o || !o->package || o->package->name() != name) continue;
        found = true;
        if (o->kind != ObjKind::Object && o->kind != ObjKind::Package) return false;
    }
    return found;
}

bool Linker::unload_package(const std::string& name, const std::unordered_set<Object*>& removed) {
    if (!can_unload_package(name)) return false;
    collect_unloaded_packages({name}, removed);
    return true;
}

void Linker::collect_unloaded_packages(const std::vector<std::string>& names,
                                       const std::unordered_set<Object*>& removed) {
    last_outer_ = last_child_ = nullptr;
    by_path_.remove(removed);
    const RemovalFilter dead(removed);
    // VM-created objects can share IDs or be gone already. Classify live
    // linker slots by pointer once, then use a dense mask for bytecode and
    // recycling instead of building another hash set of all departing IDs.
    std::vector<uint8_t> dead_ids(objects_.size());
    ReferenceCleaner cleaner;
    for (Object* o : objects_) {
        if (!o) continue;
        if (dead.contains(o)) {
            dead_ids[o->id] = 1;
            continue;
        }
        cleaner.clear(o->cls, o->props, dead);
        if (dead.contains(o->outer)) o->outer = nullptr;
        if (o->archetype && dead.contains(o->archetype)) o->archetype = nullptr;
    }
    // Clear constants before recycling slots so a stale constant cannot
    // resolve to a reloaded object.
    for (Object* o : objects_) {
        if (!o || dead_ids[o->id]) continue;
        if (o->kind != ObjKind::Class && o->kind != ObjKind::State &&
            o->kind != ObjKind::Function && o->kind != ObjKind::ScriptStruct) continue;
        auto* s = static_cast<Struct*>(o);
        // Most scripts have no constants naming departing exports. A raw
        // byte match can reject a script, never authorize a write: operands,
        // strings and jump offsets can contain the same bytes as a token.
        const auto& code = s->script;
        for (size_t i = 0; i + 5 <= code.size();) {
            const auto* token = static_cast<const uint8_t*>(
                std::memchr(code.data() + i, EX_ObjectConst, code.size() - i - 4));
            if (!token) break;
            i = size_t(token - code.data()) + 1;
            const auto possible = mem_u32(token + 1);
            if (possible >= dead_ids.size() || !dead_ids[possible]) continue;
            ScriptVisitor visitor;
            visitor.on_token = [&](int32_t at, uint8_t op) {
                const size_t operand = size_t(at) + 1;
                if (op != EX_ObjectConst || operand + script_ptr_size(s) > code.size()) return;
                const auto id = mem_u32(code.data() + operand);
                if (id < dead_ids.size() && dead_ids[id])
                    std::memset(s->script.data() + operand, 0, script_ptr_size(s));
            };
            walk_script(*s, visitor, nullptr);
            break;
        }
        if (o->kind == ObjKind::ScriptStruct) {
            auto* ss = static_cast<ScriptStruct*>(o);
            if (!ss->defaults.empty()) cleaner.clear(ss, ss->defaults.data(), dead);
        }
    }
    // Allocation pops from the back. Recycle in the exact order of serial
    // unloads, including omitted exports, even after a reload interleaves IDs.
    std::vector<std::vector<uint32_t>> slots(names.size());
    for (size_t id = 0; id < objects_.size(); ++id) {
        if (!dead_ids[id]) continue;
        auto& o = objects_[id];
        size_t group = 0;
        if (names.size() > 1 && o->package) {
            const auto it = std::find(names.begin(), names.end(), o->package->name());
            if (it != names.end()) group = size_t(it - names.begin());
        }
        slots[group].push_back(o->id);
    }
    for (size_t n = 0; n < names.size(); ++n) {
        auto& ids = slots[n];
        for (size_t i = 0; i < packages_.size(); ++i) {
            if (packages_[i]->name() != names[n]) continue;
            const auto& omitted = links_[i].omitted_ids;
            if (!omitted.empty()) {
                ids.insert(ids.end(), omitted.begin(), omitted.end());
                std::sort(ids.begin(), ids.end());
            }
            break;
        }
        free_object_ids_.insert(free_object_ids_.end(), ids.begin(), ids.end());
    }
    for (auto& l : links_) {
        for (Object*& o : l.imports) if (dead.contains(o)) o = nullptr;
        for (Object*& o : l.exports) if (dead.contains(o)) o = nullptr;
    }
    // Native class shims are owned but have no linker slot. Only consult
    // the dense mask for registered objects, preserving destruction order.
    auto departing = [&](Object* o) {
        return o->id < objects_.size() && objects_[o->id] == o
            ? dead_ids[o->id] != 0 : dead.contains(o);
    };
    for (auto& o : owned_)
        if (departing(o.get()) && o->props) {
            struct_destroy(o->cls, o->props); std::free(o->props); o->props = nullptr; o->props_size = 0;
        }
    owned_.erase(std::remove_if(owned_.begin(), owned_.end(),
        [&](const auto& o) { return departing(o.get()); }), owned_.end());
    for (const auto& group : slots)
        for (auto id : group) objects_[id] = nullptr;
    for (size_t i = packages_.size(); i-- > 0;) {
        if (std::find(names.begin(), names.end(), packages_[i]->name()) == names.end()) continue;
        links_.erase(links_.begin() + i);
        packages_.erase(packages_.begin() + i);
    }
    for (size_t i = 0; i < packages_.size(); ++i) packages_[i]->link_slot_ = i;
    g_linker_generation += names.size();
    binding_revision_ += names.size();
}

}  // namespace amr
