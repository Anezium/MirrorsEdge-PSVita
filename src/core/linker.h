// Loads a set of packages, creates one runtime object per export, resolves
// imports across packages, parses the script field graph (classes, states,
// functions, structs, properties, enums, consts), lays out property storage
// and transcodes bytecode to the runtime memory layout.
#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "objects.h"
#include "package.h"

namespace amr {

struct LinkStats {
    int exports = 0;
    int imports = 0;
    int imports_unresolved = 0;
    int imports_synthesized = 0;   // native-only engine objects given placeholders
    int fields_parsed = 0;
    int fields_failed = 0;         // body did not parse or did not end at SerialSize
    int functions = 0;
    int states = 0;
    int classes = 0;
    int scripts = 0;               // structs with bytecode
    int scripts_ok = 0;            // transcoded and memory size == ScriptBytecodeSize
    int scripts_failed = 0;
    int64_t script_bytes_disk = 0;
    int64_t script_bytes_mem = 0;
};

class Linker {
public:
    Linker();
    ~Linker();

    // Packages must be added before link(); order matters only for diagnostics.
    void add_package(std::unique_ptr<Package> p);
    // Runs every pass. Returns false only on a structural failure; per-object
    // failures are counted in stats() and listed in errors().
    bool link();
    // Links one package into an already linked linker (level streaming): adds
    // its shells and paths, resolves its imports against the loaded packages,
    // parses its field bodies and returns its exports in export order. Defined
    // in streaming.cpp so the streamed path shares this linker's object table.
    bool link_package(std::unique_ptr<Package> p, std::vector<Object*>* exports,
                      std::string* error);

    const LinkStats& stats() const { return stats_; }
    const std::vector<std::string>& errors() const { return errors_; }
    const std::vector<std::unique_ptr<Package>>& packages() const { return packages_; }
    const std::vector<Object*>& objects() const { return objects_; }
    Object* object(uint32_t id) const { return id < objects_.size() ? objects_[id] : nullptr; }

    // Resolves a package index of package p to a runtime object (nullptr for 0/unresolved).
    Object* resolve(const Package* p, int32_t index) const;
    // Finds an object by dotted path ("Core.Object.Vector"), case-insensitive.
    Object* find(const std::string& path, const char* class_name = nullptr) const;
    Class* find_class(const std::string& path) const;
    Function* find_function(const Class* cls, Name name) const;  // walks states/super chain

    // Native index table (iNative -> function) built from FUNC_Native functions.
    const std::unordered_map<int, Function*>& natives_by_index() const { return natives_; }

    // Pointer slot size of the memory bytecode layout. 8 matches UE3's
    // ScriptPointerType (QWORD) and is verified against ScriptBytecodeSize.
    static constexpr int kScriptPtrSize = 8;

    void error(const std::string& msg);

private:
    struct PackageLinks {
        std::vector<Object*> exports;
        std::vector<Object*> imports;
    };

    Object* make_object(ObjKind kind, PropKind pk);
    void create_shells();
    void create_intrinsics();
    void register_paths();
    void resolve_imports();
    void resolve_classes();
    void parse_fields();
    bool parse_field(Package* p, size_t export_index, Object* o);
    void link_structs();
    bool link_struct(Struct* s, int depth = 0);
    bool elem_layout(Property* pr, int depth, int32_t* es, int32_t* ea);
    void link_inner_props();
    void build_function_tables();

    std::vector<std::unique_ptr<Package>> packages_;
    std::vector<PackageLinks> links_;
    std::vector<std::unique_ptr<Object>> owned_;
    std::vector<Object*> objects_;
    std::unordered_map<std::string, std::vector<Object*>> by_path_;
    std::unordered_map<std::string, Object*> package_objects_;
    std::unordered_map<int, Function*> natives_;
    LinkStats stats_;
    std::vector<std::string> errors_;
};

PropKind prop_kind_from_class(const std::string& class_name);

}  // namespace amr
