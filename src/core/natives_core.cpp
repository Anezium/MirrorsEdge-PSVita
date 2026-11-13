// Core natives: the operators and intrinsics of Core.Object. Registered by
// function path so the native indices come from the game's own packages.
// Semantics follow UE3 behaviour; divergences are listed in
// docs/KNOWN_DIVERGENCES.md.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "ue_math.h"
#include "vm.h"

namespace amr {

namespace {

// Deterministic generator (the original uses the CRT rand; values differ).
uint32_t g_rng = 0x12345678u;
float frand() {
    g_rng = g_rng * 1664525u + 1013904223u;
    return float(g_rng >> 8) / 16777216.f;  // [0, 1)
}
int32_t rand_helper(int32_t a) {
    return a > 0 ? std::min(ue_trunc(frand() * float(a)), a - 1) : 0;
}

#define NATIVE(name) void name(Vm& vm, Frame& f, Object* self, uint8_t* r)
#define R_INT(v) do { if (r) put_int(r, (v)); } while (0)
#define R_FLOAT(v) do { if (r) put_float(r, (v)); } while (0)
#define R_BOOL(v) do { if (r) put_bool(r, (v)); } while (0)
#define R_BYTE(v) do { if (r) put_byte(r, (v)); } while (0)
#define R_STR(v) do { if (r) put_str(r, (v)); } while (0)
#define R_VEC(v) do { if (r) put_vec(r, (v)); } while (0)
#define R_ROT(v) do { if (r) put_rot(r, (v)); } while (0)

Vec3 get_vec(Vm& vm, Frame& f) { Vec3 v{}; vm.get_struct(f, &v, sizeof v); return v; }
Rot3 get_rot(Vm& vm, Frame& f) { Rot3 v{}; vm.get_struct(f, &v, sizeof v); return v; }

Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 safe_normal(Vec3 a) {
    float sq = dot(a, a);
    if (sq == 1.f) return a;
    if (sq < 1e-8f) return {0, 0, 0};
    return a * (1.f / std::sqrt(sq));
}
Rot3 rot_scale(Rot3 a, float s) { return {ue_trunc(a.pitch * s), ue_trunc(a.yaw * s), ue_trunc(a.roll * s)}; }
Vec3 transform_normal(Rot3 r, Vec3 v, bool inverse) {
    float x[3], y[3], z[3];
    rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
    if (inverse) return {v.x * x[0] + v.y * x[1] + v.z * x[2], v.x * y[0] + v.y * y[1] + v.z * y[2],
                         v.x * z[0] + v.y * z[1] + v.z * z[2]};
    return {v.x * x[0] + v.y * y[0] + v.z * z[0], v.x * x[1] + v.y * y[1] + v.z * z[1],
            v.x * x[2] + v.y * y[2] + v.z * z[2]};
}

// FString helpers with UE3's clamping rules.
std::string fmid(const std::string& s, int32_t start, int32_t count) {
    int64_t end = int64_t(start) + count;
    int32_t len = int32_t(s.size());
    int32_t a = std::clamp(start, 0, len);
    int32_t b = int32_t(std::clamp<int64_t>(end, a, len));
    return s.substr(size_t(a), size_t(b - a));
}
std::string fleft(const std::string& s, int32_t n) { return fmid(s, 0, std::clamp(n, 0, int32_t(s.size()))); }
std::string fright(const std::string& s, int32_t n) {
    int32_t len = int32_t(s.size());
    return fmid(s, len - std::clamp(n, 0, len), INT32_MAX);
}
std::string upper(std::string s) { for (char& c : s) c = char(std::toupper(uint8_t(c))); return s; }
std::string lower(std::string s) { for (char& c : s) c = char(std::tolower(uint8_t(c))); return s; }
int32_t finstr(const std::string& s, const std::string& sub, bool from_right = false, bool ignore_case = false,
               int32_t start = -1) {
    std::string a = ignore_case ? upper(s) : s, b = ignore_case ? upper(sub) : sub;
    if (from_right) {
        size_t from = start < 0 || start > int32_t(a.size()) ? std::string::npos : size_t(start);
        size_t p = a.rfind(b, from);
        return p == std::string::npos ? -1 : int32_t(p);
    }
    size_t from = start < 0 ? 0 : size_t(start);
    if (from > a.size()) return -1;
    size_t p = a.find(b, from);
    return p == std::string::npos ? -1 : int32_t(p);
}

// ---- bool --------------------------------------------------------------
NATIVE(Not_PreBool) { bool a = vm.get_bool(f); vm.finish(f); R_BOOL(!a); }
NATIVE(EqualEqual_BoolBool) { bool a = vm.get_bool(f), b = vm.get_bool(f); vm.finish(f); R_BOOL(a == b); }
NATIVE(NotEqual_BoolBool) { bool a = vm.get_bool(f), b = vm.get_bool(f); vm.finish(f); R_BOOL(a != b); }
NATIVE(XorXor_BoolBool) { bool a = vm.get_bool(f), b = vm.get_bool(f); vm.finish(f); R_BOOL(a != b); }
// && and ||: [A][EX_Skip W][B][EX_EndFunctionParms]; W covers B and the end token.
NATIVE(AndAnd_BoolBool) {
    bool a = vm.get_bool(f);
    if (f.parm_buffer) { bool b = vm.get_bool(f); R_BOOL(a && b); return; }
    if (f.code[f.ip] != EX_Skip) vm.fail(&f, "&& without EX_Skip");
    ++f.ip;
    uint16_t w = vm.read_u16(f);
    if (a) { bool b = vm.get_bool(f); R_BOOL(b); ++f.ip; }
    else { R_BOOL(false); f.ip += w; }
}
NATIVE(OrOr_BoolBool) {
    bool a = vm.get_bool(f);
    if (f.parm_buffer) { bool b = vm.get_bool(f); R_BOOL(a || b); return; }
    if (f.code[f.ip] != EX_Skip) vm.fail(&f, "|| without EX_Skip");
    ++f.ip;
    uint16_t w = vm.read_u16(f);
    if (!a) { bool b = vm.get_bool(f); R_BOOL(b); ++f.ip; }
    else { R_BOOL(true); f.ip += w; }
}

// ---- byte ----------------------------------------------------------------
#define BYTE_REF_OP(name, expr)                                          \
    NATIVE(name) {                                                       \
        uint8_t t = 0;                                                   \
        uint8_t* a = vm.get_ref(f, &t);                                  \
        expr;                                                            \
    }
BYTE_REF_OP(MultiplyEqual_ByteByte, { uint8_t b = vm.get_byte(f); vm.finish(f); *a = uint8_t(*a * b); R_BYTE(*a); })
BYTE_REF_OP(DivideEqual_ByteByte, { uint8_t b = vm.get_byte(f); vm.finish(f); if (b) *a = uint8_t(*a / b); R_BYTE(b ? *a : 0); })
BYTE_REF_OP(AddEqual_ByteByte, { uint8_t b = vm.get_byte(f); vm.finish(f); *a = uint8_t(*a + b); R_BYTE(*a); })
BYTE_REF_OP(SubtractEqual_ByteByte, { uint8_t b = vm.get_byte(f); vm.finish(f); *a = uint8_t(*a - b); R_BYTE(*a); })
BYTE_REF_OP(MultiplyEqual_ByteFloat, { float b = vm.get_float(f); vm.finish(f); *a = uint8_t(ue_trunc(*a * b)); R_BYTE(*a); })
BYTE_REF_OP(AddAdd_PreByte, { vm.finish(f); ++*a; R_BYTE(*a); })
BYTE_REF_OP(SubtractSubtract_PreByte, { vm.finish(f); --*a; R_BYTE(*a); })
BYTE_REF_OP(AddAdd_Byte, { vm.finish(f); uint8_t o = *a; ++*a; R_BYTE(o); })
BYTE_REF_OP(SubtractSubtract_Byte, { vm.finish(f); uint8_t o = *a; --*a; R_BYTE(o); })

// ---- int -----------------------------------------------------------------
#define INT_BIN(name, expr) NATIVE(name) { int32_t a = vm.get_int(f), b = vm.get_int(f); vm.finish(f); R_INT(expr); }
#define INT_CMP(name, expr) NATIVE(name) { int32_t a = vm.get_int(f), b = vm.get_int(f); vm.finish(f); R_BOOL(expr); }
INT_BIN(Multiply_IntInt, int32_t(uint32_t(a) * uint32_t(b)))
INT_BIN(Add_IntInt, int32_t(uint32_t(a) + uint32_t(b)))
INT_BIN(Subtract_IntInt, int32_t(uint32_t(a) - uint32_t(b)))
INT_BIN(LessLess_IntInt, int32_t(uint32_t(a) << (b & 31)))
INT_BIN(GreaterGreater_IntInt, a >> (b & 31))
INT_BIN(GreaterGreaterGreater_IntInt, int32_t(uint32_t(a) >> (b & 31)))
INT_BIN(And_IntInt, a & b)
INT_BIN(Xor_IntInt, a ^ b)
INT_BIN(Or_IntInt, a | b)
INT_BIN(Min, std::min(a, b))
INT_BIN(Max, std::max(a, b))
INT_CMP(Less_IntInt, a < b)
INT_CMP(Greater_IntInt, a > b)
INT_CMP(LessEqual_IntInt, a <= b)
INT_CMP(GreaterEqual_IntInt, a >= b)
INT_CMP(EqualEqual_IntInt, a == b)
INT_CMP(NotEqual_IntInt, a != b)
NATIVE(Divide_IntInt) {
    int32_t a = vm.get_int(f), b = vm.get_int(f);
    vm.finish(f);
    if (!b) vm.warn(f, "Divide by zero");
    R_INT(b ? a / b : 0);
}
NATIVE(Percent_IntInt) {
    int32_t a = vm.get_int(f), b = vm.get_int(f);
    vm.finish(f);
    if (!b) vm.warn(f, "Modulo by zero");
    R_INT(b ? a % b : 0);
}
NATIVE(Complement_PreInt) { int32_t a = vm.get_int(f); vm.finish(f); R_INT(~a); }
NATIVE(Subtract_PreInt) { int32_t a = vm.get_int(f); vm.finish(f); R_INT(int32_t(0u - uint32_t(a))); }
NATIVE(Rand) { int32_t a = vm.get_int(f); vm.finish(f); R_INT(rand_helper(a)); }
NATIVE(Clamp) {
    int32_t v = vm.get_int(f), a = vm.get_int(f), b = vm.get_int(f);
    vm.finish(f);
    R_INT(v < a ? a : (v < b ? v : b));
}
#define INT_REF_OP(name, expr)                                           \
    NATIVE(name) {                                                       \
        int32_t t = 0;                                                   \
        int32_t* a = reinterpret_cast<int32_t*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&t))); \
        expr;                                                            \
    }
INT_REF_OP(MultiplyEqual_IntFloat, { float b = vm.get_float(f); vm.finish(f); *a = ue_trunc(*a * b); R_INT(*a); })
INT_REF_OP(DivideEqual_IntFloat, { float b = vm.get_float(f); vm.finish(f); *a = ue_trunc(b != 0.f ? *a / b : 0.f); R_INT(*a); })
INT_REF_OP(AddEqual_IntInt, { int32_t b = vm.get_int(f); vm.finish(f); *a = int32_t(uint32_t(*a) + uint32_t(b)); R_INT(*a); })
INT_REF_OP(SubtractEqual_IntInt, { int32_t b = vm.get_int(f); vm.finish(f); *a = int32_t(uint32_t(*a) - uint32_t(b)); R_INT(*a); })
INT_REF_OP(AddAdd_PreInt, { vm.finish(f); *a = int32_t(uint32_t(*a) + 1u); R_INT(*a); })
INT_REF_OP(SubtractSubtract_PreInt, { vm.finish(f); *a = int32_t(uint32_t(*a) - 1u); R_INT(*a); })
INT_REF_OP(AddAdd_Int, { vm.finish(f); int32_t o = *a; *a = int32_t(uint32_t(*a) + 1u); R_INT(o); })
INT_REF_OP(SubtractSubtract_Int, { vm.finish(f); int32_t o = *a; *a = int32_t(uint32_t(*a) - 1u); R_INT(o); })

// ---- float ---------------------------------------------------------------
#define FL_BIN(name, expr) NATIVE(name) { float a = vm.get_float(f), b = vm.get_float(f); vm.finish(f); R_FLOAT(expr); }
#define FL_CMP(name, expr) NATIVE(name) { float a = vm.get_float(f), b = vm.get_float(f); vm.finish(f); R_BOOL(expr); }
#define FL_UN(name, expr) NATIVE(name) { float a = vm.get_float(f); vm.finish(f); R_FLOAT(expr); }
FL_BIN(MultiplyMultiply_FloatFloat, std::pow(a, b))
FL_BIN(Multiply_FloatFloat, a * b)
FL_BIN(Add_FloatFloat, a + b)
FL_BIN(Subtract_FloatFloat, a - b)
FL_BIN(FMin, std::min(a, b))
FL_BIN(FMax, std::max(a, b))
FL_CMP(Less_FloatFloat, a < b)
FL_CMP(Greater_FloatFloat, a > b)
FL_CMP(LessEqual_FloatFloat, a <= b)
FL_CMP(GreaterEqual_FloatFloat, a >= b)
FL_CMP(EqualEqual_FloatFloat, a == b)
FL_CMP(NotEqual_FloatFloat, a != b)
FL_CMP(ComplementEqual_FloatFloat, std::fabs(a - b) < 1.e-4f)
FL_UN(Subtract_PreFloat, -a)
FL_UN(Abs, std::fabs(a))
FL_UN(Sin, std::sin(a))
FL_UN(Cos, std::cos(a))
FL_UN(Tan, std::tan(a))
FL_UN(Atan, std::atan(a))
FL_UN(Exp, std::exp(a))
FL_UN(Loge, std::log(a))
FL_UN(Sqrt, std::sqrt(a))
FL_UN(Square, a * a)
NATIVE(Divide_FloatFloat) {
    float a = vm.get_float(f), b = vm.get_float(f);
    vm.finish(f);
    if (b == 0.f) vm.warn(f, "Divide by zero");
    R_FLOAT(a / b);
}
NATIVE(Percent_FloatFloat) {
    float a = vm.get_float(f), b = vm.get_float(f);
    vm.finish(f);
    if (b == 0.f) vm.warn(f, "Modulo by zero");
    R_FLOAT(b != 0.f ? std::fmod(a, b) : 0.f);
}
NATIVE(FRand) { vm.finish(f); R_FLOAT(frand()); }
NATIVE(Round) { float a = vm.get_float(f); vm.finish(f); R_INT(ue_round(a)); }
NATIVE(FClamp) {
    float v = vm.get_float(f), a = vm.get_float(f), b = vm.get_float(f);
    vm.finish(f);
    R_FLOAT(v < a ? a : (v < b ? v : b));
}
NATIVE(Lerp) {
    float a = vm.get_float(f), b = vm.get_float(f), t = vm.get_float(f);
    vm.finish(f);
    R_FLOAT(a + t * (b - a));
}
#define FL_REF_OP(name, expr)                                            \
    NATIVE(name) {                                                       \
        float t = 0;                                                     \
        float* a = reinterpret_cast<float*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&t))); \
        float b = vm.get_float(f);                                       \
        vm.finish(f);                                                    \
        expr;                                                            \
        R_FLOAT(*a);                                                     \
    }
FL_REF_OP(MultiplyEqual_FloatFloat, *a *= b)
FL_REF_OP(DivideEqual_FloatFloat, { if (b == 0.f) vm.warn(f, "Divide by zero"); *a /= b; })
FL_REF_OP(AddEqual_FloatFloat, *a += b)
FL_REF_OP(SubtractEqual_FloatFloat, *a -= b)

// ---- vector ----------------------------------------------------------------
NATIVE(Subtract_PreVector) { Vec3 a = get_vec(vm, f); vm.finish(f); R_VEC((Vec3{-a.x, -a.y, -a.z})); }
NATIVE(Multiply_VectorFloat) { Vec3 a = get_vec(vm, f); float b = vm.get_float(f); vm.finish(f); R_VEC(a * b); }
NATIVE(Multiply_FloatVector) { float a = vm.get_float(f); Vec3 b = get_vec(vm, f); vm.finish(f); R_VEC(b * a); }
NATIVE(Divide_VectorFloat) {
    Vec3 a = get_vec(vm, f);
    float b = vm.get_float(f);
    vm.finish(f);
    if (b == 0.f) vm.warn(f, "Divide by zero");
    float k = 1.f / b;
    R_VEC(a * k);
}
NATIVE(Add_VectorVector) { Vec3 a = get_vec(vm, f), b = get_vec(vm, f); vm.finish(f); R_VEC(a + b); }
NATIVE(Subtract_VectorVector) { Vec3 a = get_vec(vm, f), b = get_vec(vm, f); vm.finish(f); R_VEC(a - b); }
NATIVE(Multiply_VectorVector) {
    Vec3 a = get_vec(vm, f), b = get_vec(vm, f);
    vm.finish(f);
    R_VEC((Vec3{a.x * b.x, a.y * b.y, a.z * b.z}));
}
NATIVE(EqualEqual_VectorVector) {
    Vec3 a = get_vec(vm, f), b = get_vec(vm, f);
    vm.finish(f);
    R_BOOL(a.x == b.x && a.y == b.y && a.z == b.z);
}
NATIVE(NotEqual_VectorVector) {
    Vec3 a = get_vec(vm, f), b = get_vec(vm, f);
    vm.finish(f);
    R_BOOL(a.x != b.x || a.y != b.y || a.z != b.z);
}
NATIVE(Dot_VectorVector) { Vec3 a = get_vec(vm, f), b = get_vec(vm, f); vm.finish(f); R_FLOAT(dot(a, b)); }
NATIVE(Cross_VectorVector) { Vec3 a = get_vec(vm, f), b = get_vec(vm, f); vm.finish(f); R_VEC(cross(a, b)); }
#define VEC_REF_OP(name, getb, expr)                                     \
    NATIVE(name) {                                                       \
        Vec3 t{};                                                        \
        Vec3* a = reinterpret_cast<Vec3*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&t))); \
        auto b = getb;                                                   \
        vm.finish(f);                                                    \
        expr;                                                            \
        R_VEC(*a);                                                       \
    }
VEC_REF_OP(MultiplyEqual_VectorFloat, vm.get_float(f), *a = *a * b)
VEC_REF_OP(DivideEqual_VectorFloat, vm.get_float(f), { if (b == 0.f) vm.warn(f, "Divide by zero"); *a = *a * (1.f / b); })
VEC_REF_OP(AddEqual_VectorVector, get_vec(vm, f), *a = *a + b)
VEC_REF_OP(SubtractEqual_VectorVector, get_vec(vm, f), *a = *a - b)
VEC_REF_OP(MultiplyEqual_VectorVector, get_vec(vm, f), (*a = Vec3{a->x * b.x, a->y * b.y, a->z * b.z}))
NATIVE(VSize) { Vec3 a = get_vec(vm, f); vm.finish(f); R_FLOAT(std::sqrt(dot(a, a))); }
NATIVE(VSizeSq) { Vec3 a = get_vec(vm, f); vm.finish(f); R_FLOAT(dot(a, a)); }
NATIVE(Normal) { Vec3 a = get_vec(vm, f); vm.finish(f); R_VEC(safe_normal(a)); }
NATIVE(VRand) {
    vm.finish(f);
    Vec3 v;
    float sq;
    do {
        v = {frand() * 2.f - 1.f, frand() * 2.f - 1.f, frand() * 2.f - 1.f};
        sq = dot(v, v);
    } while (sq > 1.f || sq < 1e-8f);
    R_VEC(v * (1.f / std::sqrt(sq)));
}
NATIVE(MirrorVectorByNormal) {
    Vec3 a = get_vec(vm, f), b = get_vec(vm, f);
    vm.finish(f);
    b = safe_normal(b);
    R_VEC(a - b * (2.f * dot(b, a)));
}
NATIVE(ProjectOnTo) {
    Vec3 a = get_vec(vm, f), b = get_vec(vm, f);
    vm.finish(f);
    float bb = dot(b, b);
    R_VEC(bb != 0.f ? b * (dot(a, b) / bb) : (Vec3{0, 0, 0}));
}
NATIVE(IsZero) { Vec3 a = get_vec(vm, f); vm.finish(f); R_BOOL(a.x == 0.f && a.y == 0.f && a.z == 0.f); }
NATIVE(LessLess_VectorRotator) { Vec3 a = get_vec(vm, f); Rot3 b = get_rot(vm, f); vm.finish(f); R_VEC(transform_normal(b, a, true)); }
NATIVE(GreaterGreater_VectorRotator) { Vec3 a = get_vec(vm, f); Rot3 b = get_rot(vm, f); vm.finish(f); R_VEC(transform_normal(b, a, false)); }
void axes(Vm& vm, Frame& f, bool un) {
    Rot3 a = get_rot(vm, f);
    Vec3 tx{}, ty{}, tz{};
    Vec3* x = reinterpret_cast<Vec3*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&tx)));
    Vec3* y = reinterpret_cast<Vec3*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&ty)));
    Vec3* z = reinterpret_cast<Vec3*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&tz)));
    vm.finish(f);
    float X[3], Y[3], Z[3];
    rot_axes(a.pitch, a.yaw, a.roll, X, Y, Z);
    if (un) {
        *x = {X[0], Y[0], Z[0]};
        *y = {X[1], Y[1], Z[1]};
        *z = {X[2], Y[2], Z[2]};
    } else {
        *x = {X[0], X[1], X[2]};
        *y = {Y[0], Y[1], Y[2]};
        *z = {Z[0], Z[1], Z[2]};
    }
}
NATIVE(GetAxes) { axes(vm, f, false); }
NATIVE(GetUnAxes) { axes(vm, f, true); }

// ---- rotator / quat ----------------------------------------------------------
NATIVE(EqualEqual_RotatorRotator) {
    Rot3 a = get_rot(vm, f), b = get_rot(vm, f);
    vm.finish(f);
    R_BOOL(a.pitch == b.pitch && a.yaw == b.yaw && a.roll == b.roll);
}
NATIVE(NotEqual_RotatorRotator) {
    Rot3 a = get_rot(vm, f), b = get_rot(vm, f);
    vm.finish(f);
    R_BOOL(a.pitch != b.pitch || a.yaw != b.yaw || a.roll != b.roll);
}
NATIVE(Multiply_RotatorFloat) { Rot3 a = get_rot(vm, f); float b = vm.get_float(f); vm.finish(f); R_ROT(rot_scale(a, b)); }
NATIVE(Multiply_FloatRotator) { float a = vm.get_float(f); Rot3 b = get_rot(vm, f); vm.finish(f); R_ROT(rot_scale(b, a)); }
NATIVE(Divide_RotatorFloat) {
    Rot3 a = get_rot(vm, f);
    float b = vm.get_float(f);
    vm.finish(f);
    if (b == 0.f) vm.warn(f, "Divide by zero");
    R_ROT(rot_scale(a, 1.f / b));
}
NATIVE(Add_RotatorRotator) {
    Rot3 a = get_rot(vm, f), b = get_rot(vm, f);
    vm.finish(f);
    R_ROT((Rot3{a.pitch + b.pitch, a.yaw + b.yaw, a.roll + b.roll}));
}
NATIVE(Subtract_RotatorRotator) {
    Rot3 a = get_rot(vm, f), b = get_rot(vm, f);
    vm.finish(f);
    R_ROT((Rot3{a.pitch - b.pitch, a.yaw - b.yaw, a.roll - b.roll}));
}
#define ROT_REF_OP(name, getb, expr)                                     \
    NATIVE(name) {                                                       \
        Rot3 t{};                                                        \
        Rot3* a = reinterpret_cast<Rot3*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&t))); \
        auto b = getb;                                                   \
        vm.finish(f);                                                    \
        expr;                                                            \
        R_ROT(*a);                                                       \
    }
ROT_REF_OP(MultiplyEqual_RotatorFloat, vm.get_float(f), *a = rot_scale(*a, b))
ROT_REF_OP(DivideEqual_RotatorFloat, vm.get_float(f), *a = rot_scale(*a, 1.f / b))
ROT_REF_OP(AddEqual_RotatorRotator, get_rot(vm, f), (*a = Rot3{a->pitch + b.pitch, a->yaw + b.yaw, a->roll + b.roll}))
ROT_REF_OP(SubtractEqual_RotatorRotator, get_rot(vm, f), (*a = Rot3{a->pitch - b.pitch, a->yaw - b.yaw, a->roll - b.roll}))
NATIVE(RotRand) {
    bool roll = vm.get_bool(f);
    vm.finish(f);
    Rot3 o;
    o.yaw = rand_helper(65536);
    o.pitch = rand_helper(65536);
    o.roll = roll ? rand_helper(65536) : 0;
    R_ROT(o);
}
struct Quat4 { float x, y, z, w; };
NATIVE(Add_QuatQuat) {
    Quat4 a{}, b{};
    vm.get_struct(f, &a, sizeof a);
    vm.get_struct(f, &b, sizeof b);
    vm.finish(f);
    Quat4 o{a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w};
    if (r) std::memcpy(r, &o, sizeof o);
}
NATIVE(Subtract_QuatQuat) {
    Quat4 a{}, b{};
    vm.get_struct(f, &a, sizeof a);
    vm.get_struct(f, &b, sizeof b);
    vm.finish(f);
    Quat4 o{a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w};
    if (r) std::memcpy(r, &o, sizeof o);
}

// ---- strings -------------------------------------------------------------
#define STR_CMP(name, expr) NATIVE(name) { std::string a = vm.get_str(f), b = vm.get_str(f); vm.finish(f); R_BOOL(expr); }
STR_CMP(Less_StrStr, a < b)
STR_CMP(Greater_StrStr, a > b)
STR_CMP(LessEqual_StrStr, a <= b)
STR_CMP(GreaterEqual_StrStr, a >= b)
STR_CMP(EqualEqual_StrStr, a == b)
STR_CMP(NotEqual_StrStr, a != b)
STR_CMP(ComplementEqual_StrStr, upper(a) == upper(b))
NATIVE(Concat_StrStr) { std::string a = vm.get_str(f), b = vm.get_str(f); vm.finish(f); R_STR(a + b); }
NATIVE(At_StrStr) { std::string a = vm.get_str(f), b = vm.get_str(f); vm.finish(f); R_STR(a + " " + b); }
#define STR_REF_OP(name, expr)                                           \
    NATIVE(name) {                                                       \
        ScriptArray t;                                                   \
        auto* a = reinterpret_cast<ScriptArray*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&t))); \
        std::string b = vm.get_str(f);                                   \
        vm.finish(f);                                                    \
        std::string av = str_get(*a);                                    \
        expr;                                                            \
        array_free(t);                                                   \
    }
STR_REF_OP(ConcatEqual_StrStr, { av += b; str_set(*a, av); R_STR(av); })
STR_REF_OP(AtEqual_StrStr, { av += " " + b; str_set(*a, av); R_STR(av); })
STR_REF_OP(SubtractEqual_StrStr, {
    std::string out;
    if (!b.empty()) {
        for (int32_t p = finstr(av, b); p != -1; p = finstr(av, b)) {
            out += fleft(av, p);
            av = fmid(av, p + int32_t(b.size()), INT32_MAX);
        }
    }
    out += av;
    str_set(*a, out);
    R_STR(out);
})
NATIVE(Len) { std::string a = vm.get_str(f); vm.finish(f); R_INT(int32_t(a.size())); }
NATIVE(InStr) {
    std::string s = vm.get_str(f), t = vm.get_str(f);
    bool from_right = vm.get_bool(f);
    bool ignore_case = vm.get_bool(f);
    int32_t start = vm.get_int(f);
    if (!vm.last_parm_given()) start = -1;
    vm.finish(f);
    R_INT(finstr(s, t, from_right, ignore_case, start));
}
NATIVE(Mid) {
    std::string s = vm.get_str(f);
    int32_t i = vm.get_int(f);
    int32_t c = vm.get_int(f);
    if (!vm.last_parm_given()) c = INT32_MAX;
    vm.finish(f);
    R_STR(fmid(s, i, c));
}
NATIVE(Left) { std::string s = vm.get_str(f); int32_t n = vm.get_int(f); vm.finish(f); R_STR(fleft(s, n)); }
NATIVE(Right) { std::string s = vm.get_str(f); int32_t n = vm.get_int(f); vm.finish(f); R_STR(fright(s, n)); }
NATIVE(Caps) { std::string s = vm.get_str(f); vm.finish(f); R_STR(upper(s)); }
NATIVE(Locs) { std::string s = vm.get_str(f); vm.finish(f); R_STR(lower(s)); }
NATIVE(Chr) { int32_t i = vm.get_int(f); vm.finish(f); R_STR(i > 0 && i < 256 ? std::string(1, char(i)) : std::string()); }
NATIVE(Asc) { std::string s = vm.get_str(f); vm.finish(f); R_INT(s.empty() ? 0 : int32_t(uint8_t(s[0]))); }
NATIVE(Repl) {
    std::string src = vm.get_str(f), match = vm.get_str(f), with = vm.get_str(f);
    bool cs = vm.get_bool(f);
    vm.finish(f);
    std::string out;
    if (!match.empty()) {
        for (int32_t i = finstr(src, match, false, !cs); i != -1; i = finstr(src, match, false, !cs)) {
            out += fleft(src, i) + with;
            src = fmid(src, i + int32_t(match.size()), INT32_MAX);
        }
    }
    out += src;
    R_STR(out);
}

// ---- objects, names, classes, states ----------------------------------------
NATIVE(EqualEqual_ObjectObject) { Object* a = vm.get_object(f); Object* b = vm.get_object(f); vm.finish(f); R_BOOL(a == b); }
NATIVE(NotEqual_ObjectObject) { Object* a = vm.get_object(f); Object* b = vm.get_object(f); vm.finish(f); R_BOOL(a != b); }
NATIVE(EqualEqual_NameName) { Name a = vm.get_name(f), b = vm.get_name(f); vm.finish(f); R_BOOL(a == b); }
NATIVE(NotEqual_NameName) { Name a = vm.get_name(f), b = vm.get_name(f); vm.finish(f); R_BOOL(a != b); }
NATIVE(IsA) {
    Name n = vm.get_name(f);
    vm.finish(f);
    bool is = false;
    for (Class* c = self ? self->cls : nullptr; c && !is; c = c->super_class()) is = c->name == n;
    R_BOOL(is);
}
NATIVE(ClassIsChildOf) {
    Object* a = vm.get_object(f);
    Object* b = vm.get_object(f);
    vm.finish(f);
    bool is = false;
    if (a && b && a->kind == ObjKind::Class)
        for (Class* c = static_cast<Class*>(a); c && !is; c = c->super_class()) is = c == b;
    R_BOOL(is);
}
NATIVE(GotoState) {
    Name state = vm.get_name(f);
    Name label = vm.get_name(f);
    bool force = vm.get_bool(f);
    bool keep = vm.get_bool(f);
    vm.finish(f);
    vm.goto_state(self, state, label, force, keep);
}
NATIVE(IsInState) {
    Name n = vm.get_name(f);
    vm.get_bool(f);  // bTestStateStack: no pushed states yet
    vm.finish(f);
    bool in = false;
    for (Struct* s = vm.state_of(self).state; s && !in; s = s->super) in = s->name == n;
    R_BOOL(in);
}
NATIVE(GetStateName) {
    vm.finish(f);
    State* s = vm.state_of(self).state;
    if (r) put_name(r, s ? s->name : Name{});
}
NATIVE(Enable) {
    Name n = vm.get_name(f);
    vm.finish(f);
    vm.log().push_back("Enable " + names().str(n) + " on " + (self ? self->path() : "None"));
}
NATIVE(Disable) {
    Name n = vm.get_name(f);
    vm.finish(f);
    vm.log().push_back("Disable " + names().str(n) + " on " + (self ? self->path() : "None"));
}
NATIVE(LogInternal) {
    std::string s = vm.get_str(f);
    Name tag = vm.get_name(f);
    bool tagged = vm.last_parm_given();
    vm.finish(f);
    vm.log().push_back((tagged && !tag.none() ? names().str(tag) : std::string("ScriptLog")) + ": " + s);
}
NATIVE(WarnInternal) {
    std::string s = vm.get_str(f);
    vm.finish(f);
    vm.log().push_back("ScriptWarning: " + s);
}

}  // namespace

void core_natives_seed(uint32_t seed) { g_rng = seed; }

void Vm::register_core_natives(const std::string& owner) {
    struct Entry { const char* name; NativeFn fn; };
    static const Entry table[] = {
#define E(n) {#n, n}
        E(Not_PreBool), E(EqualEqual_BoolBool), E(NotEqual_BoolBool), E(XorXor_BoolBool),
        E(AndAnd_BoolBool), E(OrOr_BoolBool),
        E(MultiplyEqual_ByteByte), E(DivideEqual_ByteByte), E(AddEqual_ByteByte),
        E(SubtractEqual_ByteByte), E(MultiplyEqual_ByteFloat), E(AddAdd_PreByte),
        E(SubtractSubtract_PreByte), E(AddAdd_Byte), E(SubtractSubtract_Byte),
        E(Multiply_IntInt), E(Add_IntInt), E(Subtract_IntInt), E(LessLess_IntInt),
        E(GreaterGreater_IntInt), E(GreaterGreaterGreater_IntInt), E(And_IntInt), E(Xor_IntInt),
        E(Or_IntInt), E(Min), E(Max), E(Less_IntInt), E(Greater_IntInt), E(LessEqual_IntInt),
        E(GreaterEqual_IntInt), E(EqualEqual_IntInt), E(NotEqual_IntInt), E(Divide_IntInt),
        E(Percent_IntInt), E(Complement_PreInt), E(Subtract_PreInt), E(Rand), E(Clamp),
        E(MultiplyEqual_IntFloat), E(DivideEqual_IntFloat), E(AddEqual_IntInt),
        E(SubtractEqual_IntInt), E(AddAdd_PreInt), E(SubtractSubtract_PreInt), E(AddAdd_Int),
        E(SubtractSubtract_Int),
        E(MultiplyMultiply_FloatFloat), E(Multiply_FloatFloat), E(Add_FloatFloat),
        E(Subtract_FloatFloat), E(FMin), E(FMax), E(Less_FloatFloat), E(Greater_FloatFloat),
        E(LessEqual_FloatFloat), E(GreaterEqual_FloatFloat), E(EqualEqual_FloatFloat),
        E(NotEqual_FloatFloat), E(ComplementEqual_FloatFloat), E(Subtract_PreFloat), E(Abs),
        E(Sin), E(Cos), E(Tan), E(Atan), E(Exp), E(Loge), E(Sqrt), E(Square),
        E(Divide_FloatFloat), E(Percent_FloatFloat), E(FRand), E(Round), E(FClamp), E(Lerp),
        E(MultiplyEqual_FloatFloat), E(DivideEqual_FloatFloat), E(AddEqual_FloatFloat),
        E(SubtractEqual_FloatFloat),
        E(Subtract_PreVector), E(Multiply_VectorFloat), E(Multiply_FloatVector),
        E(Divide_VectorFloat), E(Add_VectorVector), E(Subtract_VectorVector),
        E(Multiply_VectorVector), E(EqualEqual_VectorVector), E(NotEqual_VectorVector),
        E(Dot_VectorVector), E(Cross_VectorVector), E(MultiplyEqual_VectorFloat),
        E(DivideEqual_VectorFloat), E(AddEqual_VectorVector), E(SubtractEqual_VectorVector),
        E(MultiplyEqual_VectorVector), E(VSize), E(VSizeSq), E(Normal), E(VRand),
        E(MirrorVectorByNormal), E(ProjectOnTo), E(IsZero), E(LessLess_VectorRotator),
        E(GreaterGreater_VectorRotator), E(GetAxes), E(GetUnAxes),
        E(EqualEqual_RotatorRotator), E(NotEqual_RotatorRotator), E(Multiply_RotatorFloat),
        E(Multiply_FloatRotator), E(Divide_RotatorFloat), E(Add_RotatorRotator),
        E(Subtract_RotatorRotator), E(MultiplyEqual_RotatorFloat), E(DivideEqual_RotatorFloat),
        E(AddEqual_RotatorRotator), E(SubtractEqual_RotatorRotator), E(RotRand),
        E(Add_QuatQuat), E(Subtract_QuatQuat),
        E(Less_StrStr), E(Greater_StrStr), E(LessEqual_StrStr), E(GreaterEqual_StrStr),
        E(EqualEqual_StrStr), E(NotEqual_StrStr), E(ComplementEqual_StrStr), E(Concat_StrStr),
        E(At_StrStr), E(ConcatEqual_StrStr), E(AtEqual_StrStr), E(SubtractEqual_StrStr), E(Len),
        E(InStr), E(Mid), E(Left), E(Right), E(Caps), E(Locs), E(Chr), E(Asc), E(Repl),
        E(EqualEqual_ObjectObject), E(NotEqual_ObjectObject), E(EqualEqual_NameName),
        E(NotEqual_NameName), E(IsA), E(ClassIsChildOf), E(GotoState), E(IsInState),
        E(GetStateName), E(Enable), E(Disable), E(LogInternal), E(WarnInternal),
#undef E
    };
    for (const auto& e : table) {
        if (!register_native(owner + "." + e.name, e.fn))
            log_.push_back(std::string("core native not found in packages: ") + e.name);
    }
}

}  // namespace amr
