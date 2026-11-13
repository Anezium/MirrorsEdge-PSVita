// Host inspection tool: links a set of unpacked packages and reports what the
// runtime understood. Usage:
//   amr_inspect <dir> <Pkg>...                  link and print stats + errors
//   amr_inspect <dir> <Pkg>... --disasm <path>  also list one struct's bytecode
#include <algorithm>
#include <array>
#include <map>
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
    bool list_natives = false;
    bool tokens = false;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--disasm") && i + 1 < argc) disasm.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--errors") && i + 1 < argc) max_errors = std::stoul(argv[++i]);
        else if (!std::strcmp(argv[i], "--list-natives")) list_natives = true;
        else if (!std::strcmp(argv[i], "--tokens")) tokens = true;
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
    if (tokens) {
        // Static histogram of tokens and primitive cast kinds over all bytecode.
        uint64_t hist[256] = {}, casts[256] = {};
        std::map<int, std::array<uint64_t, 3>> ctx_hist;
        std::map<int, uint64_t> ctx_diff;
        for (Object* o : lk.objects()) {
            if (!o || (o->kind != ObjKind::Function && o->kind != ObjKind::State &&
                       o->kind != ObjKind::Class && o->kind != ObjKind::ScriptStruct))
                continue;
            auto* st = static_cast<Struct*>(o);
            if (st->script.empty()) continue;
            ScriptVisitor v;
            v.on_token = [&](int32_t at, uint8_t t) {
                ++hist[t < 0x60 ? t : (t < 0x70 ? 0x60 : 0x70)];
                if (t == EX_PrimitiveCast) ++casts[st->script[size_t(at) + 1]];
            };
            v.on_context = [&](int32_t, uint16_t skip, int32_t a, int32_t b, uint8_t sub) {
                int32_t size = b - a;
                int bucket = skip == size ? 0 : skip == size - 1 ? 1 : 2;
                ++ctx_hist[sub][bucket];
                if (skip != size) ++ctx_diff[int(skip) - size];
            };
            walk_script(st->script, v, nullptr);
        }
        for (auto& kv : ctx_diff)
            std::printf("context skip-size %+d: %llu\n", kv.first, (unsigned long long)kv.second);
        for (auto& kv : ctx_hist)
            std::printf("context sub %02X %-20s skip==size %6llu  skip==size-1 %6llu  other %6llu\n", kv.first,
                        tok_name(kv.first), (unsigned long long)kv.second[0],
                        (unsigned long long)kv.second[1], (unsigned long long)kv.second[2]);
        for (int t = 0; t < 0x71; ++t)
            if (hist[t]) std::printf("tok %02X %-22s %8llu\n", t, tok_name(uint8_t(t)), (unsigned long long)hist[t]);
        for (int c = 0; c < 256; ++c)
            if (casts[c]) std::printf("cast %02X %8llu\n", c, (unsigned long long)casts[c]);
    }
    if (list_natives) {
        std::vector<std::pair<int, Function*>> v(lk.natives_by_index().begin(), lk.natives_by_index().end());
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
        for (auto& kv : v) {
            Function* fn = kv.second;
            std::string sig;
            for (Property* pr : fn->own_props) {
                if (!(pr->prop_flags & CPF_Parm)) continue;
                if (!sig.empty()) sig += ", ";
                if (pr->prop_flags & CPF_ReturnParm) sig += "ret:";
                else if (pr->prop_flags & CPF_OutParm) sig += "out ";
                if (pr->prop_flags & CPF_OptionalParm) sig += "opt ";
                sig += prop_kind_name(pr->pk);
                if (pr->pk == PropKind::Struct && pr->ref) sig += "<" + names().str(pr->ref->name) + ">";
            }
            std::printf("%4d %-40s flags %08X prec %d (%s)\n", kv.first, fn->path().c_str(),
                        fn->func_flags, fn->oper_precedence, sig.c_str());
        }
    }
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
