// Host inspection tool: links a set of unpacked packages and reports what the
// runtime understood. Usage:
//   amr_inspect <dir> <Pkg>...                  link and print stats + errors
//   amr_inspect <dir> <Pkg>... --disasm <path>  also list one struct's bytecode
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/linker.h"
#include "core/script.h"

using namespace amr;

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <dir> <Pkg>... [--disasm Path] [--errors N]\n", argv[0]);
        return 2;
    }
    std::string dir = argv[1];
    std::vector<std::string> pkgs, disasm;
    size_t max_errors = 40;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--disasm") && i + 1 < argc) disasm.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--errors") && i + 1 < argc) max_errors = std::stoul(argv[++i]);
        else pkgs.push_back(argv[i]);
    }
    auto t0 = std::chrono::steady_clock::now();
    Linker lk;
    for (const auto& name : pkgs) {
        std::string err;
        auto p = Package::load_file(dir + "/" + name + ".upk", &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name.c_str(), err.c_str());
            return 1;
        }
        const auto& s = p->summary();
        std::printf("%-24s v%d/%d engine %d cooker %d names %zu imports %zu exports %zu\n",
                    name.c_str(), s.version, s.licensee, s.engine_version, s.cooker_version,
                    p->name_map().size(), p->imports().size(), p->exports().size());
        lk.add_package(std::move(p));
    }
    lk.link();
    auto t1 = std::chrono::steady_clock::now();
    const LinkStats& st = lk.stats();
    std::printf("link: %.1f ms, %zu objects\n",
                std::chrono::duration<double, std::milli>(t1 - t0).count(), lk.objects().size() - 1);
    std::printf("exports %d imports %d unresolved %d synthesized %d\n", st.exports, st.imports,
                st.imports_unresolved, st.imports_synthesized);
    std::printf("fields parsed %d failed %d (classes %d states %d functions %d)\n",
                st.fields_parsed, st.fields_failed, st.classes, st.states, st.functions);
    std::printf("bytecode: %d structs, %d exact, %d failed; %lld B disk -> %lld B memory\n",
                st.scripts, st.scripts_ok, st.scripts_failed, (long long)st.script_bytes_disk,
                (long long)st.script_bytes_mem);
    std::printf("native indices: %zu\n", lk.natives_by_index().size());
    size_t shown = 0;
    for (const auto& e : lk.errors()) {
        if (shown++ >= max_errors) break;
        std::printf("  ! %s\n", e.c_str());
    }
    if (lk.errors().size() > max_errors)
        std::printf("  ... %zu more\n", lk.errors().size() - max_errors);
    for (const auto& path : disasm) {
        Object* o = lk.find(path);
        if (!o || (o->kind != ObjKind::Function && o->kind != ObjKind::State &&
                   o->kind != ObjKind::Class && o->kind != ObjKind::ScriptStruct)) {
            std::printf("no struct %s\n", path.c_str());
            continue;
        }
        std::printf("== %s\n%s", o->path().c_str(), disassemble(lk, static_cast<Struct*>(o)).c_str());
    }
    return (st.fields_failed || st.scripts_failed) ? 3 : 0;
}
