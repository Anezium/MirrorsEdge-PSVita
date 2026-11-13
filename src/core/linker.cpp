#include "linker.h"

#include <algorithm>
#include <cstdio>

#include "script.h"

namespace amr {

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
    std::string out = names().str(name);
    int guard = 0;
    for (const Object* o = outer; o && guard < 64; o = o->outer, ++guard)
        out = names().str(o->name) + "." + out;
    return out;
}

bool Object::is_a(const Class* c) const {
    for (const Class* k = cls; k; k = k->super_class())
        if (k == c) return true;
    return false;
}

Property* Struct::find_prop(Name n) const {
    for (const Struct* s = this; s; s = s->super)
        for (Property* p : s->own_props)
            if (p->name == n) return p;
    return nullptr;
}

Linker::Linker() { objects_.push_back(nullptr); }  // id 0 = None
Linker::~Linker() = default;

void Linker::error(const std::string& msg) {
    if (errors_.size() < 2000) errors_.push_back(msg);
}

void Linker::add_package(std::unique_ptr<Package> p) {
    if (!p) {
        error("add_package: null package");
        return;
    }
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
    o->id = uint32_t(objects_.size());
    objects_.push_back(o.get());
    owned_.push_back(std::move(o));
    return objects_.back();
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

void Linker::create_shells() {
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
        L.exports.resize(p->exports().size());
        for (size_t e = 0; e < p->exports().size(); ++e) {
            PropKind pk;
            ObjKind k = kind_from_class_name(p->class_name_of_export(e), &pk);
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
    // Outers: an export with outer 0 lives in its file's package, unless it is
    // itself a (forced-export) package, which is top level.
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        auto& L = links_[pi];
        Object* pkg_obj = package_objects_[NameTable::lower(p->name())];
        for (size_t e = 0; e < p->exports().size(); ++e) {
            const ExportEntry& ex = p->exports()[e];
            Object* o = L.exports[e];
            if (ex.outer > 0)
                o->outer = L.exports[size_t(ex.outer - 1)];
            else if (o->kind == ObjKind::Package && ex.outer == 0)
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
        if (by_path_.count(path)) continue;
        Class* c = static_cast<Class*>(make_object(ObjKind::Class, PropKind::None));
        c->name = names().make(n);
        c->outer = core_pkg;
        c->intrinsic = true;
        c->parsed = true;
        c->linked = true;
        by_path_[path].push_back(c);
    }
}

void Linker::register_paths() {
    for (auto& kv : package_objects_) by_path_[kv.first].push_back(kv.second);
    for (auto& L : links_)
        for (Object* o : L.exports) by_path_[NameTable::lower(o->path())].push_back(o);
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
    auto it = by_path_.find(NameTable::lower(path));
    if (it == by_path_.end()) return nullptr;
    if (!class_name) return it->second.front();
    for (Object* o : it->second) {
        const char* k = kind_class_name(o);
        if (k ? NameTable::lower(k) == NameTable::lower(class_name)
              : (o->cls && NameTable::lower(names().str(o->cls->name)) ==
                               NameTable::lower(class_name)))
            return o;
    }
    return it->second.front();
}

Class* Linker::find_class(const std::string& path) const {
    Object* o = find(path, "Class");
    return o && o->kind == ObjKind::Class ? static_cast<Class*>(o) : nullptr;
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
            Object* o = find(path, names().str(im.class_name).c_str());
            if (!o && im.outer == 0) {
                // A package we did not load: give it a placeholder package object.
                std::string key = NameTable::lower(path);
                auto pit = package_objects_.find(key);
                if (pit == package_objects_.end()) {
                    Object* po = make_object(ObjKind::Package, PropKind::None);
                    po->name = im.name;
                    package_objects_[key] = po;
                    by_path_[key].push_back(po);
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
                    by_path_[NameTable::lower(path)].push_back(o);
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
            if (outer < 0) L.exports[e]->outer = L.imports[size_t(-outer - 1)];
        }
    }
}

Object* Linker::resolve(const Package* p, int32_t index) const {
    if (index == 0) return nullptr;
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        if (packages_[pi].get() != p) continue;
        const auto& L = links_[pi];
        if (index > 0) return size_t(index) <= L.exports.size() ? L.exports[size_t(index - 1)] : nullptr;
        size_t i = size_t(-index - 1);
        return i < L.imports.size() ? L.imports[i] : nullptr;
    }
    return nullptr;
}

void Linker::resolve_classes() {
    Class* class_class = find_class("Core.Class");
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        auto& L = links_[pi];
        for (size_t e = 0; e < p->exports().size(); ++e) {
            const ExportEntry& ex = p->exports()[e];
            Object* o = L.exports[e];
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
// Field bodies (package version 690, console cooked).
// ---------------------------------------------------------------------------
bool Linker::parse_field(Package* p, size_t e, Object* o) {
    Reader r = p->export_reader(e);
    auto obj = [&](int32_t idx) { return resolve(p, idx); };
    std::string why;

    // UObject: state frame, net index, tagged properties (none for fields).
    if (o->flags & RF_HasStack) {
        r.i32();          // Node
        r.i32();          // StateNode
        r.u64();          // ProbeMask (QWORD before v691)
        r.u16();          // LatentAction (WORD since v566)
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
        s->children = static_cast<Field*>(obj(r.i32()));
        s->script_size_mem = r.i32();
        s->script_size_disk = r.i32();
        if (s->script_size_disk < 0 || size_t(s->script_size_disk) > r.remaining()) r.fail();
        if (r.ok() && s->script_size_disk > 0) {
            ++stats_.scripts;
            std::string err;
            if (!transcode_script(*p, *this, r, s->script_size_disk, s->script, &err)) {
                ++stats_.scripts_failed;
                error(o->path() + ": bytecode: " + err);
                // Skip to the end of the stored bytecode to keep parsing the header.
                r = p->export_reader(e);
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
            fn->friendly = fn->name;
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
            c->within = obj(r.i32());
            c->config_name = p->read_name(r);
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
            c->dll_bind_name = p->read_name(r);
            c->cdo = obj(r.i32());
            ++stats_.classes;
            break;
        }
        default: break;
        }
    }
    if (!r.ok() || r.remaining() != 0) {
        char buf[160];
        std::snprintf(buf, sizeof buf, ": body parse %s (pos %zu of %zu)%s%s",
                      r.ok() ? "left bytes" : "failed", r.pos(), r.size(),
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
            if (o->kind == ObjKind::Object || o->kind == ObjKind::Package) continue;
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
        prev_bool = packable ? pr : nullptr;
        s->own_props.push_back(pr);
        s->all_props.push_back(pr);
    }
    s->props_size = size;
    s->min_align = align;
    s->linked = true;

    if (s->kind == ObjKind::Function) {
        auto* fn = static_cast<Function*>(s);
        for (Property* pr : s->own_props) {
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
    create_shells();
    register_paths();
    create_intrinsics();
    resolve_imports();
    resolve_classes();
    parse_fields();
    link_structs();
    link_inner_props();
    build_function_tables();
    return true;
}

}  // namespace amr
