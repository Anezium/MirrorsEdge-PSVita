#include "script.h"

#include <cstdio>
#include <cstring>

#include "linker.h"
#include "package.h"

namespace amr {

int script_ptr_size(const Struct* node) {
    return node && node->package && node->package->summary().is_me() ? 4 : Linker::kScriptPtrSize;
}

const char* tok_name(uint8_t t) {
    static const char* const n[0x60] = {
        "LocalVariable", "InstanceVariable", "DefaultVariable", "StateVariable", "Return", "Switch",
        "Jump", "JumpIfNot", "Stop", "Assert", "Case", "Nothing", "LabelTable", "GotoLabel",
        "EatReturnValue", "Let", "DynArrayElement", "New", "ClassContext", "MetaCast", "LetBool",
        "EndParmValue", "EndFunctionParms", "Self", "Skip", "Context", "ArrayElement",
        "VirtualFunction", "FinalFunction", "IntConst", "FloatConst", "StringConst", "ObjectConst",
        "NameConst", "RotationConst", "VectorConst", "ByteConst", "IntZero", "IntOne", "True",
        "False", "NativeParm", "NoObject", "?2B", "IntConstByte", "BoolVariable", "DynamicCast",
        "Iterator", "IteratorPop", "IteratorNext", "StructCmpEq", "StructCmpNe",
        "UnicodeStringConst", "StructMember", "DynArrayLength", "GlobalFunction", "PrimitiveCast",
        "DynArrayInsert", "ReturnNothing", "EqualEqual_DelDel", "NotEqual_DelDel",
        "EqualEqual_DelFunc", "NotEqual_DelFunc", "EmptyDelegate", "DynArrayRemove", "DebugInfo",
        "DelegateFunction", "DelegateProperty", "LetDelegate", "Conditional", "DynArrayFind",
        "DynArrayFindStruct", "LocalOutVariable", "DefaultParmValue", "EmptyParmValue",
        "InstanceDelegate", "?4C", "?4D", "?4E", "?4F", "?50", "InterfaceContext", "InterfaceCast",
        "EndOfScript", "DynArrayAdd", "DynArrayAddItem", "DynArrayRemoveItem", "DynArrayInsertItem",
        "DynArrayIterator", "DynArraySort", "JumpIfFilterEditorOnly", "?5B", "?5C", "?5D", "?5E",
        "?5F"};
    if (t < 0x60) return n[t];
    return t < 0x70 ? "ExtendedNative" : "Native";
}

namespace {

// ---------------------------------------------------------------------------
// Grammar, shared by the transcoder and the memory walker. S provides:
//   u8/u16/i32/f32/ptr/name  read one operand (and emit it when transcoding)
//   pos()                    current memory-layout offset
//   ok()/fail(msg)
//   token(off, t), native(off, idx), func_ref(off, id), virtual_call(off, name)
// ---------------------------------------------------------------------------
template <class S>
int expr(S& s, int depth = 0) {
    if (!s.ok()) return -1;
    if (depth > 512) { s.fail("expression nesting too deep"); return -1; }
    const int32_t at = s.pos();
    const uint8_t t = s.u8();
    if (!s.ok()) return -1;
    s.token(at, t);
    auto parms = [&] {
        int guard = 0;
        for (;;) {
            int r = expr(s, depth + 1);
            if (r == EX_EndFunctionParms || r < 0) break;
            if (++guard > 256) { s.fail("unterminated parameter list"); break; }
        }
    };
    if (t >= EX_FirstNative) {
        s.native(at, t);
        parms();
        return t;
    }
    if (t >= EX_ExtendedNative) {
        uint8_t b = s.u8();
        s.native(at, ((t - EX_ExtendedNative) << 8) | b);
        parms();
        return t;
    }
    switch (t) {
    case EX_PrimitiveCast: s.u8(); expr(s, depth + 1); break;
    case EX_InterfaceCast: s.ptr(); expr(s, depth + 1); break;
    case EX_Let:
    case EX_LetBool:
    case EX_LetDelegate: expr(s, depth + 1); expr(s, depth + 1); break;
    case EX_Jump:
    case EX_JumpIfFilterEditorOnly: s.branch(at, s.u16()); break;
    case EX_LocalVariable:
    case EX_InstanceVariable:
    case EX_DefaultVariable:
    case EX_LocalOutVariable:
    case EX_StateVariable: s.ptr(); break;
    case EX_DebugInfo: s.i32(); s.i32(); s.i32(); s.u8(); break;
    case EX_BoolVariable:
    case EX_InterfaceContext: expr(s, depth + 1); break;
    case EX_Nothing:
    case EX_EndOfScript:
    case EX_EndFunctionParms:
    case EX_EmptyParmValue:
    case EX_IntZero:
    case EX_IntOne:
    case EX_True:
    case EX_False:
    case EX_NoObject:
    case EX_EmptyDelegate:
    case EX_Self:
    case EX_IteratorPop:
    case EX_Stop:
    case EX_IteratorNext:
    case EX_EndParmValue: break;
    case EX_ReturnNothing:
    case EX_EatReturnValue: s.ptr(); break;
    case EX_Return: expr(s, depth + 1); break;
    case EX_FinalFunction: {
        int32_t p = s.pos();
        uint32_t id = s.ptr();
        s.func_ref(p, id);
        parms();
        break;
    }
    case EX_VirtualFunction:
    case EX_GlobalFunction: {
        int32_t p = s.pos();
        Name n = s.name();
        s.virtual_call(p, n);
        parms();
        break;
    }
    case EX_DelegateFunction: s.u8(); s.ptr(); s.name(); parms(); break;
    case EX_NativeParm: s.ptr(); break;
    case EX_ClassContext:
    case EX_Context: {
        expr(s, depth + 1);
        uint16_t skip = s.u16();
        if (s.me()) s.u16();  // result size in the 32-bit PC layout
        else { s.ptr(); s.u8(); }
        int32_t start = s.pos();
        int sub = expr(s, depth + 1);
        s.context(at, skip, start, s.pos(), uint8_t(sub));
        break;
    }
    case EX_DynArrayIterator:
        expr(s, depth + 1);
        expr(s, depth + 1);
        s.u8();
        expr(s, depth + 1);
        s.branch(at, s.u16());
        break;
    case EX_ArrayElement:
    case EX_DynArrayElement: expr(s, depth + 1); expr(s, depth + 1); break;
    case EX_DynArrayLength: expr(s, depth + 1); break;
    case EX_DynArrayAdd:
    case EX_DynArrayInsert:
    case EX_DynArrayRemove:
        expr(s, depth + 1);
        expr(s, depth + 1);
        if (t != EX_DynArrayAdd) expr(s, depth + 1);
        if (!s.me()) expr(s, depth + 1);  // EX_EndFunctionParms
        break;
    case EX_DynArrayAddItem:
    case EX_DynArrayRemoveItem:
    case EX_DynArrayFind:
    case EX_DynArraySort:
    case EX_DynArrayInsertItem:
    case EX_DynArrayFindStruct: {
        expr(s, depth + 1);
        const uint16_t skip = s.u16();
        const int32_t start = s.pos();
        expr(s, depth + 1);
        if (t == EX_DynArrayInsertItem || t == EX_DynArrayFindStruct) expr(s, depth + 1);
        if (!s.me()) expr(s, depth + 1);  // EX_EndFunctionParms
        s.branch(at, start + skip, s.pos());
        break;
    }
    case EX_Conditional: {
        expr(s, depth + 1);
        const uint16_t skip_true = s.u16();
        const int32_t true_start = s.pos();
        expr(s, depth + 1);
        const uint16_t skip_false = s.u16();
        const int32_t false_start = s.pos();
        expr(s, depth + 1);
        s.branch(at, true_start + skip_true + 2, false_start);
        s.branch(at, false_start + skip_false, s.pos());
        break;
    }
    case EX_New:
        expr(s, depth + 1); expr(s, depth + 1); expr(s, depth + 1); expr(s, depth + 1);
        if (s.me()) expr(s, depth + 1);
        break;
    case EX_IntConst: s.i32(); break;
    case EX_FloatConst: s.f32(); break;
    case EX_StringConst: {
        int guard = 0;
        while (s.ok() && s.u8() != 0)
            if (++guard > 65536) { s.fail("unterminated string"); break; }
        break;
    }
    case EX_UnicodeStringConst: {
        int guard = 0;
        while (s.ok() && s.u16() != 0)
            if (++guard > 65536) { s.fail("unterminated string"); break; }
        break;
    }
    case EX_ObjectConst: s.ptr(); break;
    case EX_NameConst: s.name(); break;
    case EX_RotationConst: s.i32(); s.i32(); s.i32(); break;
    case EX_VectorConst: s.f32(); s.f32(); s.f32(); break;
    case EX_ByteConst:
    case EX_IntConstByte: s.u8(); break;
    case EX_MetaCast:
    case EX_DynamicCast: s.ptr(); expr(s, depth + 1); break;
    case EX_JumpIfNot: s.branch(at, s.u16()); expr(s, depth + 1); break;
    case EX_Iterator: expr(s, depth + 1); s.branch(at, s.u16()); break;
    case EX_Switch:
        if (s.me()) s.u16();
        else { s.ptr(); s.u8(); }
        expr(s, depth + 1);
        break;
    case EX_Assert: s.u16(); s.u8(); expr(s, depth + 1); break;
    case EX_Case: {
        uint16_t w = s.u16();
        if (w != kNoSkip) {
            s.branch(at, w);
            expr(s, depth + 1);
        }
        break;
    }
    case EX_LabelTable: {
        int guard = 0;
        for (;;) {
            Name n = s.name();
            const uint32_t target = s.u32();
            if (!s.ok() || n.none()) break;
            s.branch(at, target);
            if (++guard > 4096) { s.fail("unterminated label table"); break; }
        }
        break;
    }
    case EX_GotoLabel: expr(s, depth + 1); break;
    case EX_Skip:
    case EX_DefaultParmValue: {
        const uint16_t skip = s.u16();
        const int32_t start = s.pos();
        expr(s, depth + 1);
        // A short-circuit skip includes the enclosing native's terminator.
        if (t == EX_DefaultParmValue) s.u8();  // EX_EndParmValue
        s.branch(at, start + skip, s.pos() + (t == EX_Skip));
        break;
    }
    case EX_StructCmpEq:
    case EX_StructCmpNe: s.ptr(); expr(s, depth + 1); expr(s, depth + 1); break;
    case EX_StructMember: s.ptr(); s.ptr(); s.u8(); s.u8(); expr(s, depth + 1); break;
    case EX_DelegateProperty: s.name(); if (!s.me()) s.ptr(); break;
    case EX_InstanceDelegate: s.name(); break;
    case EX_EqualEqual_DelDel:
    case EX_NotEqual_DelDel:
    case EX_EqualEqual_DelFunc:
    case EX_NotEqual_DelFunc: parms(); break;
    default: {
        char buf[64];
        std::snprintf(buf, sizeof buf, "unknown token 0x%02X at %d", t, at);
        s.fail(buf);
        return -1;
    }
    }
    return s.ok() ? t : -1;
}

struct Transcoder {
    const Package& pkg;
    const Linker& lk;
    Reader& r;
    std::vector<uint8_t>& out;
    std::string err;
    bool good = true;

    bool ok() const { return good && r.ok(); }
    bool me() const { return pkg.summary().is_me(); }
    void fail(const char* m) {
        if (good) err = m;
        good = false;
    }
    int32_t pos() const { return int32_t(out.size()); }
    void put(const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        out.insert(out.end(), b, b + n);
    }
    uint8_t u8() { uint8_t v = r.u8(); out.push_back(v); return v; }
    uint16_t u16() { uint16_t v = r.u16(); put(&v, 2); return v; }
    uint32_t u32() { uint32_t v = r.u32(); put(&v, 4); return v; }
    int32_t i32() { int32_t v = r.i32(); put(&v, 4); return v; }
    float f32() { float v = r.f32(); put(&v, 4); return v; }
    uint32_t ptr() {
        int32_t idx = r.i32();
        if (me() && (idx > pkg.summary().export_count || idx < -pkg.summary().import_count)) {
            fail("script reference outside package tables");
            return 0;
        }
        Object* o = lk.resolve(&pkg, idx);
        if (me() && idx && !o) {
            fail("unresolved script object");
            return 0;
        }
        uint32_t id = o ? o->id : 0;
        put(&id, 4);
        if (!pkg.summary().is_me()) {
            static const uint8_t zero[Linker::kScriptPtrSize - 4] = {};
            put(zero, sizeof zero);
        }
        return id;
    }
    Name name() {
        Name n = pkg.read_name(r);
        put(&n.index, 4);
        put(&n.number, 4);
        return n;
    }
    void token(int32_t, uint8_t) {}
    void native(int32_t, int) {}
    void func_ref(int32_t, uint32_t) {}
    void virtual_call(int32_t, Name) {}
    void context(int32_t, uint16_t, int32_t, int32_t, uint8_t) {}
    void branch(int32_t, int64_t, int32_t = -1) {}
};

struct MemWalker {
    const uint8_t* code;
    size_t size;
    const ScriptVisitor& v;
    int ptr_size;
    bool me() const { return ptr_size == 4; }
    size_t p = 0;
    std::string err;
    bool good = true;

    bool ok() const { return good; }
    void fail(const char* m) {
        if (good) err = m;
        good = false;
    }
    int32_t pos() const { return int32_t(p); }
    bool need(size_t n) {
        if (!good || p + n > size) { fail("read past end of bytecode"); return false; }
        return true;
    }
    uint8_t u8() { return need(1) ? code[p++] : 0; }
    uint16_t u16() { if (!need(2)) return 0; uint16_t x = mem_u16(&code[p]); p += 2; return x; }
    uint32_t u32() { if (!need(4)) return 0; uint32_t x = mem_u32(&code[p]); p += 4; return x; }
    int32_t i32() { return int32_t(u32()); }
    float f32() { if (!need(4)) return 0; float x = mem_f32(&code[p]); p += 4; return x; }
    uint32_t ptr() {
        if (!need(ptr_size)) return 0;
        uint32_t id = mem_u32(&code[p]);
        if (v.on_object_ref) v.on_object_ref(pos(), id);
        p += ptr_size;
        return id;
    }
    Name name() {
        if (!need(8)) return Name{};
        Name n = mem_name(&code[p]);
        if (v.on_name_ref) v.on_name_ref(pos(), n);
        p += 8;
        return n;
    }
    void token(int32_t at, uint8_t t) { if (v.on_token) v.on_token(at, t); }
    void native(int32_t at, int i) { if (v.on_native) v.on_native(at, i); }
    void func_ref(int32_t at, uint32_t id) { if (v.on_function_ref) v.on_function_ref(at, id); }
    void virtual_call(int32_t at, Name n) { if (v.on_virtual_call) v.on_virtual_call(at, n); }
    void branch(int32_t at, int64_t target, int32_t expected = -1) {
        if (v.on_branch) v.on_branch(at, target, expected);
    }
    void context(int32_t at, uint16_t k, int32_t a, int32_t b, uint8_t t) {
        if (v.on_context) v.on_context(at, k, a, b, t);
    }
};

}  // namespace

bool transcode_script(const Package& pkg, const Linker& lk, Reader& r, int32_t disk_size,
                      std::vector<uint8_t>& out, std::string* err) {
    out.clear();
    if (disk_size < 0 || size_t(disk_size) > r.remaining() || r.pos() + size_t(disk_size) > r.loaded()) {
        if (err) *err = "bytecode exceeds export";
        return false;
    }
    Reader script(r.here(), size_t(disk_size), pkg.summary().big_endian());
    Transcoder t{pkg, lk, script, out, {}, true};
    while (t.ok() && script.remaining()) expr(t);
    if (!t.ok()) {
        if (err) *err = (t.err.empty() ? "read past end of script" : t.err) +
                        " (offset " + std::to_string(script.pos()) + ")";
        out.clear();
        return false;
    }
    r.skip(size_t(disk_size));
    return true;
}

static bool walk_code(const std::vector<uint8_t>& code, int ptr_size,
                      const ScriptVisitor& v, std::string* err) {
    MemWalker w{code.data(), code.size(), v, ptr_size, 0, {}, true};
    while (w.ok() && w.p < code.size()) expr(w);
    if (!w.ok() && err) *err = w.err;
    return w.ok();
}

bool walk_script(const std::vector<uint8_t>& code, const ScriptVisitor& v, std::string* err) {
    return walk_code(code, Linker::kScriptPtrSize, v, err);
}

bool walk_script(const Struct& node, const ScriptVisitor& v, std::string* err) {
    return walk_code(node.script, script_ptr_size(&node), v, err);
}

int32_t script_expr_end(const uint8_t* code, int32_t size, int32_t at, const Struct* node) {
    static const ScriptVisitor none;
    MemWalker w{code, size_t(size), none, script_ptr_size(node), size_t(at), {}, true};
    expr(w);
    return w.ok() ? int32_t(w.p) : -1;
}

std::string disassemble(const Linker& lk, const Struct* s) {
    std::string out;
    ScriptVisitor v;
    char buf[256];
    v.on_token = [&](int32_t at, uint8_t t) {
        std::snprintf(buf, sizeof buf, "%5d  %02X %s\n", at, t, tok_name(t));
        out += buf;
        if ((t <= EX_StateVariable || t == EX_LocalOutVariable || t == EX_StructMember) &&
            size_t(at + 5) <= s->script.size()) {
            uint32_t id = 0;
            std::memcpy(&id, s->script.data() + at + 1, 4);
            Object* o = lk.object(id);
            out += "         property " + (o ? o->path() : std::string("None")) + "\n";
        }
    };
    v.on_native = [&](int32_t, int idx) {
        auto it = lk.natives_by_index().find(idx);
        std::snprintf(buf, sizeof buf, "         native %d %s\n", idx,
                      it != lk.natives_by_index().end() ? it->second->path().c_str() : "?");
        out += buf;
    };
    v.on_function_ref = [&](int32_t, uint32_t id) {
        Object* o = lk.object(id);
        out += "         -> " + (o ? o->path() : std::string("None")) + "\n";
    };
    v.on_virtual_call = [&](int32_t, Name n) { out += "         -> ." + names().str(n) + "\n"; };
    std::string err;
    if (!walk_script(*s, v, &err)) out += "  !! " + err + "\n";
    return out;
}

}  // namespace amr
