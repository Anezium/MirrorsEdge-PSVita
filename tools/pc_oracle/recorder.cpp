// Per-tick recorder for the real MirrorsEdge.exe. All samples are taken on
// the game thread, at the return of UTdGameEngine::Tick. See README.md.
#include "engine.h"
#include <cfloat>
#include <cstdarg>
#include <share.h>
#include <vector>

namespace oracle {
FILE* g_log;
void logf(const char* fmt, ...) {
    if (!g_log) return;
    va_list a; va_start(a, fmt);
    vfprintf(g_log, fmt, a);
    va_end(a);
    fputc('\n', g_log);
    fflush(g_log);
}

namespace {
struct Step { std::string op, label; float v[8]{}; int n = 0; };
std::vector<Step> g_tape;
size_t g_step;
int g_in_step;
FILE* g_trace;

Obj *g_pc, *g_pawn, *g_input;
int g_failed_places;
Vec g_anchor{};
float g_axis[2]{};       // forward, strafe written into PlayerInput
bool g_override, g_pad;  // axis source: field write or emulated pad
int32_t g_yaw;
bool g_hold_yaw;

struct Offsets {
    int loc, vel, acc, rot, desired, physics, state, floor, base, ground, controller, pawn, input;
    int base_y, strafe, turn, look, mouse_x, mouse_y, ignore_move, view, old_state, up;
} o;

struct TickNotes {
    float physics_dt; int perform, walk, fall, step; Vec before, after;
    float seen_y, seen_x; int player_ticks; float player_dt;
    float step_dz;
} n;
uint32_t g_frame;

using TickFn = void(__thiscall*)(void*, float);
using PhysFn = void(__thiscall*)(Obj*, float);
using WalkFn = void(__thiscall*)(Obj*, float, int);
using StepFn = int(__thiscall*)(Obj*, const Vec*, const Vec*, const Vec*, void*);
using EventFn = void(__thiscall*)(Obj*, Obj*, void*, void*);
TickFn real_tick; PhysFn real_phys; WalkFn real_walk, real_fall; StepFn real_step; EventFn real_event;

void __fastcall on_phys(Obj* self, void*, float dt) {
    if (self == g_pawn) { ++n.perform; n.physics_dt = dt; n.before = at<Vec>(self, o.loc); }
    real_phys(self, dt);
    if (self == g_pawn) n.after = at<Vec>(self, o.loc);
}
void __fastcall on_walk(Obj* self, void*, float dt, int it) { if (self == g_pawn) ++n.walk; real_walk(self, dt, it); }
void __fastcall on_fall(Obj* self, void*, float dt, int it) { if (self == g_pawn) ++n.fall; real_fall(self, dt, it); }
int __fastcall on_step(Obj* self, void*, const Vec* a, const Vec* b, const Vec* c, void* hit) {
    const float z = at<Vec>(self, o.loc).z;
    const int r = real_step(self, a, b, c, hit);
    if (self == g_pawn) { ++n.step; n.step_dz += at<Vec>(self, o.loc).z - z; }
    return r;
}
// APlayerController::Tick has already sampled the devices into PlayerInput
// when it sends PlayerTick; script consumes the axes inside that event.
void __fastcall on_event(Obj* self, void*, Obj* fn, void* parms, void* result) {
    if (self == g_pc && g_input && g_ref.name_of(fn) == "PlayerTick") {
        ++n.player_ticks;
        n.player_dt = *static_cast<float*>(parms);
        if (g_override) {
            at<float>(g_input, o.base_y) = g_pad ? at<float>(g_input, o.base_y) : g_axis[0];
            at<float>(g_input, o.strafe) = g_pad ? at<float>(g_input, o.strafe) : g_axis[1];
            for (int f : {o.turn, o.look, o.mouse_x, o.mouse_y, o.up}) if (f >= 0) at<float>(g_input, f) = 0;
        }
        n.seen_y = at<float>(g_input, o.base_y);
        n.seen_x = at<float>(g_input, o.strafe);
    }
    real_event(self, fn, parms, result);
}
template<class F> void hook(Obj* object, int slot, F* real, void* mine) {
    auto* table = *reinterpret_cast<uint32_t**>(object);
    if (table[slot] == uint32_t(mine)) return;
    *real = reinterpret_cast<F>(table[slot]);
    poke(uint32_t(table + slot), mine);
}

DWORD WINAPI pad_state(DWORD user, void* out) {
    struct State { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
    static uint32_t polls[2];  // idle, in a pad segment
    if (!user && ++polls[g_pad] == 1) logf("pad first polled (pad segment %d) frame %u, idle polls %u", g_pad, uint32_t(g_frame), polls[0]);
    if (user || !g_pad) return ERROR_DEVICE_NOT_CONNECTED;
    auto* s = static_cast<State*>(out);
    *s = {};
    s->packet = g_frame;
    s->ly = SHORT(g_axis[0] * 32767);
    s->lx = SHORT(g_axis[1] * 32767);
    return ERROR_SUCCESS;
}
DWORD WINAPI pad_rumble(DWORD, void*) { return ERROR_DEVICE_NOT_CONNECTED; }

bool find_player() {
    const auto& all = objects();
    for (int i = 0; i < all.num; ++i) {
        auto* c = reinterpret_cast<Obj*>(all.data[i]);
        if (!c) continue;
        const std::string cls = g_ref.name_of(at<Obj*>(c, g_ref.cls));
        if (cls.rfind("Td", 0) || cls.find("PlayerController") == std::string::npos) continue;
        if (g_ref.name_of(c).rfind("Default__", 0) == 0 || !g_ref.is_a(c, "PlayerController")) continue;
        const int pawn = g_ref.prop(c, "Pawn"), input = g_ref.prop(c, "PlayerInput");
        if (pawn < 0 || input < 0 || !at<Obj*>(c, pawn) || !at<Obj*>(c, input)) continue;
        g_pc = c; g_pawn = at<Obj*>(c, pawn); g_input = at<Obj*>(c, input);
        auto need = [&](Obj* object, const char* name) {
            const int v = g_ref.prop(object, name);
            if (v < 0) logf("property %s missing on %s", name, g_ref.path_of(object).c_str());
            return v;
        };
        o.pawn = pawn; o.input = input;
        o.loc = need(g_pawn, "Location"); o.vel = need(g_pawn, "Velocity"); o.acc = need(g_pawn, "Acceleration");
        o.rot = need(g_pawn, "Rotation"); o.desired = need(g_pawn, "DesiredRotation");
        o.physics = need(g_pawn, "Physics"); o.state = need(g_pawn, "MovementState"); o.floor = need(g_pawn, "Floor");
        o.base = need(g_pawn, "Base"); o.ground = need(g_pawn, "GroundSpeed"); o.old_state = need(g_pawn, "OldMovementState");
        o.ignore_move = need(g_pc, "bIgnoreMoveInput");
        o.base_y = need(g_input, "aBaseY"); o.strafe = need(g_input, "aStrafe"); o.turn = need(g_input, "aTurn");
        o.look = need(g_input, "aLookUp"); o.mouse_x = need(g_input, "aMouseX"); o.mouse_y = need(g_input, "aMouseY"); o.up = need(g_input, "aUp");
        o.view = need(g_pc, "Rotation");
        const int cyl = g_ref.prop(g_pawn, "CylinderComponent");
        if (Obj* cc = cyl >= 0 ? at<Obj*>(g_pawn, cyl) : nullptr)
            logf("cylinder height %.9g radius %.9g", at<float>(cc, g_ref.prop(cc, "CollisionHeight")), at<float>(cc, g_ref.prop(cc, "CollisionRadius")));
        logf("player %s pawn %s (%s) input %s", g_ref.path_of(g_pc).c_str(), g_ref.path_of(g_pawn).c_str(),
             g_ref.name_of(at<Obj*>(g_pawn, g_ref.cls)).c_str(), g_ref.name_of(at<Obj*>(g_input, g_ref.cls)).c_str());
        if (o.loc < 0 || o.state < 0 || o.base_y < 0 || o.view < 0) return false;
        hook(g_pc, kProcessEvent, &real_event, on_event);
        hook(g_pawn, kPerformPhysics, &real_phys, on_phys);
        hook(g_pawn, kPhysWalking, &real_walk, on_walk);
        hook(g_pawn, kPhysFalling, &real_fall, on_fall);
        hook(g_pawn, kStepUp, &real_step, on_step);
        return true;
    }
    return false;
}

// The harness writes these fields directly too. The cylinder does not turn,
// so no collision data depends on the yaw.
void face(int32_t yaw) {
    const Rot r{0, yaw, 0};
    at<Rot>(g_pawn, o.rot) = r;
    at<Rot>(g_pawn, o.desired) = r;
    at<Rot>(g_pc, o.view) = r;
}
// AActor::SetLocation(FVector), the native behind script SetLocation
// (execSetLocation at 0x00ad6e70 calls it). It moves the collision
// component and tests encroachment, unlike a write to Location.
using SetLocationFn = int(__thiscall*)(Obj*, Vec);
const auto set_location = reinterpret_cast<SetLocationFn>(0x00eedbf0);
void place(Vec v) {
    const int ok = set_location(g_pawn, v);
    at<Vec>(g_pawn, o.vel) = {};
    at<Vec>(g_pawn, o.acc) = {};
    const Vec got = at<Vec>(g_pawn, o.loc);
    logf("place (%.9g %.9g %.9g) ok %d got (%.9g %.9g %.9g)", v.x, v.y, v.z, ok, got.x, got.y, got.z);
    if (!ok) ++g_failed_places;
}

void sample(const Step& s, int index, float engine_dt) {
    const auto& l = at<Vec>(g_pawn, o.loc); const auto& v = at<Vec>(g_pawn, o.vel);
    const auto& a = at<Vec>(g_pawn, o.acc); const auto& f = at<Vec>(g_pawn, o.floor);
    const auto& r = at<Rot>(g_pawn, o.rot); const auto& cr = at<Rot>(g_pc, o.view);
    fprintf(g_trace, "%s,%d,%u,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%d,%d,%d,%d,%d,%d,%.9g,%.9g,%.9g,%s,%.9g,%.9g,%.9g,%d,%d,%d,%d,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g\n",
            s.label.c_str(), index, g_frame, engine_dt, l.x, l.y, l.z, v.x, v.y, v.z, a.x, a.y, a.z, r.pitch, r.yaw, r.roll, cr.yaw,
            at<uint8_t>(g_pawn, o.physics), at<uint8_t>(g_pawn, o.state), f.x, f.y, f.z, g_ref.path_of(at<Obj*>(g_pawn, o.base)).c_str(),
            n.seen_y, n.seen_x, at<float>(g_pawn, o.ground), n.perform, n.walk, n.fall, n.step, n.step_dz, n.physics_dt,
            n.before.x, n.before.y, n.before.z, n.after.y, n.after.z);
}

void status(const char* why) {
    const auto& l = at<Vec>(g_pawn, o.loc); const auto& v = at<Vec>(g_pawn, o.vel);
    unsigned cw = _controlfp(0, 0);
    logf("%s frame %u loc (%.9g %.9g %.9g) vel (%.6g %.6g %.6g) phys %d move %d ignore %d yaw %d pdt %.9g fpu %08x", why, g_frame, l.x, l.y, l.z,
         v.x, v.y, v.z, at<uint8_t>(g_pawn, o.physics), at<uint8_t>(g_pawn, o.state), at<uint8_t>(g_pc, o.ignore_move),
         at<Rot>(g_pawn, o.rot).yaw, n.physics_dt, cw);
}
[[noreturn]] void finish(int code) {
    logf("done code %d", code);
    if (g_trace) fclose(g_trace);
    fflush(g_log);
    TerminateProcess(GetCurrentProcess(), code);
    for (;;) Sleep(1000);
}

// Called before the engine tick: acts on the pose, then lets the tick run.
void before_tick() {
    while (g_step < g_tape.size()) {
        const Step& s = g_tape[g_step];
        if (s.op == "place") {              // place x y z yaw_units
            face(int32_t(s.v[3]));
            place({s.v[0], s.v[1], s.v[2]});
        } else if (s.op == "anchor") {      // remember where the pawn rests
            g_anchor = at<Vec>(g_pawn, o.loc);
            status("anchor");
        } else if (s.op == "restore") {     // back to the anchor
            face(at<Rot>(g_pawn, o.rot).yaw);
            place(g_anchor);
        } else if (s.op == "allow") {       // release script input locks
            logf("bIgnoreMoveInput %d -> 0", at<uint8_t>(g_pc, o.ignore_move));
            at<uint8_t>(g_pc, o.ignore_move) = 0;
        } else if (s.op == "status") status(s.label.c_str());
        else break;
        ++g_step; g_in_step = 0;
    }
    if (g_step >= g_tape.size()) finish(g_failed_places ? 83 : 0);
    const Step& s = g_tape[g_step];
    g_override = s.op == "ticks" || s.op == "pad";  // <op> label count forward strafe [axis limit sign]
    g_pad = s.op == "pad";
    g_axis[0] = s.v[1]; g_axis[1] = s.v[2];
}
void after_tick(float dt) {
    const Step& s = g_tape[g_step];
    if (s.op == "ready") {  // ready label max_ticks quiet_ticks: wait for control
        static int quiet;
        const auto& v = at<Vec>(g_pawn, o.vel);
        quiet = at<uint8_t>(g_pawn, o.physics) == 1 && at<uint8_t>(g_pawn, o.state) == 1 && !at<uint8_t>(g_pc, o.ignore_move) && !v.x && !v.y ? quiet + 1 : 0;
        if (g_in_step % 60 == 0) status("waiting");
        ++g_in_step;
        if (quiet < int(s.v[1]) && g_in_step < int(s.v[0])) return;
        status(quiet >= int(s.v[1]) ? "ready" : "NOT READY");
        ++g_step; g_in_step = 0;
        return;
    }
    sample(s, g_in_step, dt);
    ++g_in_step;
    const auto& l = at<Vec>(g_pawn, o.loc);
    const bool reached = s.v[4] && (s.v[4] > 0 ? l.y >= s.v[3] : l.y <= s.v[3]);
    if (g_in_step >= int(s.v[0]) || reached) { status(s.label.c_str()); fflush(g_trace); ++g_step; g_in_step = 0; }
}

void __fastcall on_tick(void* self, void*, float dt) {
    ++g_frame;
    if (g_frame == 1 || g_frame == 60)
        logf("tick %u dt %.17g benchmarking %d fixed dt %.17g nullrhi object %d", g_frame, dt, *reinterpret_cast<int*>(0x02020790),
             *reinterpret_cast<double*>(0x01f723e0), **reinterpret_cast<uint32_t**>(0x01ff8af0) == 0x01ca2300);
    static bool failed;
    if (!g_ref.ready && !failed) failed = !g_ref.measure();
    if (failed) finish(80);
    if (!g_pc && g_frame % 10 == 0) {
        find_player();
        if (!g_pc && g_frame > 2400) { logf("no player"); finish(81); }
    }
    if (g_pc) {
        // A respawn or level change replaces the pawn; stop instead of
        // recording a different actor.
        if (at<Obj*>(g_pc, o.pawn) != g_pawn) { logf("pawn replaced at frame %u", g_frame); g_pc = nullptr; if (g_step) finish(82); }
    }
    const bool live = g_pc != nullptr;
    n = {};
    if (live) before_tick();
    real_tick(self, dt);
    if (live) after_tick(dt);
}

bool load_tape(const wchar_t* path) {
    FILE* f = _wfopen(path, L"r");
    if (!f) return false;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char op[32] = "", label[64] = "";
        int used = 0;
        if (line[0] == '#' || sscanf(line, "%31s %63s%n", op, label, &used) < 1) continue;
        Step s;
        s.op = op; s.label = label;
        const char* p = line + used;
        for (int more; s.n < 8 && sscanf(p, "%f%n", &s.v[s.n], &more) == 1; p += more) ++s.n;
        g_tape.push_back(s);
    }
    fclose(f);
    return !g_tape.empty();
}

// Retail appInit (0x010eb300) discards the user's command line: it copies
// either "-nostartupmovies" or "" into appCmdLine through this import. Hand
// it ours instead, so the engine's own switches work.
constexpr uint32_t kCmdLine = 0x0200e460, kWcscpySlot = 0x01a8b858;
std::wstring g_cmdline;
using CopyFn = int(__cdecl*)(wchar_t*, size_t, const wchar_t*);
CopyFn real_copy;
int __cdecl copy_cmdline(wchar_t* to, size_t size, const wchar_t* from) {
    if (uint32_t(to) == kCmdLine) {
        logf("appCmdLine '%ls' -> '%ls'", from, g_cmdline.c_str());
        from = g_cmdline.c_str();
    }
    return real_copy(to, size, from);
}

LONG CALLBACK on_exception(EXCEPTION_POINTERS* e) {
    static LONG seen;
    const auto& r = *e->ExceptionRecord;
    const auto& c = *e->ContextRecord;
    if (r.ExceptionCode >= 0x80000000u && r.ExceptionCode != 0xe06d7363 && InterlockedIncrement(&seen) <= 20)
        logf("exception %08lx at %08lx info %08lx %08lx eax %08lx ecx %08lx esp %08lx", r.ExceptionCode, DWORD(r.ExceptionAddress),
             DWORD(r.NumberParameters > 0 ? r.ExceptionInformation[0] : 0), DWORD(r.NumberParameters > 1 ? r.ExceptionInformation[1] : 0), c.Eax, c.Ecx, c.Esp);
    return EXCEPTION_CONTINUE_SEARCH;
}

std::wstring env(const wchar_t* name) {
    wchar_t v[1024] = L"";
    GetEnvironmentVariableW(name, v, 1024);
    return v;
}
bool start() {
    g_log = _wfsopen(env(L"ORACLE_LOG").c_str(), L"w", _SH_DENYNO);
    if (!g_log || !install_guard() || !install_window_guard()) return false;
    if (!load_tape(env(L"ORACLE_TAPE").c_str())) return logf("REFUSED: no tape"), false;
    g_trace = _wfsopen(env(L"ORACLE_TRACE").c_str(), L"w", _SH_DENYNO);
    if (!g_trace) return false;
    fputs("label,tick,frame,dt,loc_x,loc_y,loc_z,vel_x,vel_y,vel_z,acc_x,acc_y,acc_z,rot_pitch,rot_yaw,rot_roll,view_yaw,physics,move_state,"
          "floor_x,floor_y,floor_z,base,input_forward,input_strafe,ground_speed,n_perform,n_walk,n_fall,n_step,step_dz,physics_dt,pre_x,pre_y,pre_z,post_y,post_z\n", g_trace);
    AddVectoredExceptionHandler(1, on_exception);
    poke(0x01a8bbe4, reinterpret_cast<void*>(pad_state));
    poke(0x01a8bbe0, reinterpret_cast<void*>(pad_rumble));
    g_cmdline = env(L"ORACLE_CMDLINE");
    if (g_cmdline.find(L"-WINDOWED") == std::wstring::npos) return logf("REFUSED: command line is not windowed"), false;
    real_copy = *reinterpret_cast<CopyFn*>(kWcscpySlot);
    if (!poke(kWcscpySlot, reinterpret_cast<void*>(copy_cmdline))) return false;
    real_tick = *reinterpret_cast<TickFn*>(kEngineTickSlot);
    if (uint32_t(real_tick) != 0x011c8150) return logf("REFUSED: unexpected exe, tick slot %p", real_tick), false;
    return poke(kEngineTickSlot, reinterpret_cast<void*>(on_tick));
}
}  // namespace
}  // namespace oracle

BOOL WINAPI DllMain(HINSTANCE, DWORD why, LPVOID) {
    if (why == DLL_THREAD_ATTACH) oracle::watch_windows();
    return why != DLL_PROCESS_ATTACH || oracle::start();
}
