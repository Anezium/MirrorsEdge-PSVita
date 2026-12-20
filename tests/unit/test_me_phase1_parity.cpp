#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/kismet.h"
#include "core/me_parkour.h"
#include "core/me_sp01.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/particle_source.h"
#include "core/props.h"
#include "core/vm.h"
#include "test.h"

using namespace amr;

namespace {

struct TraceCall {
    Vec3 start{}, end{}, extent{};
    SweepContact contact = SweepContact::Any;
};

struct ScriptedResult {
    bool hit = false;
    SweepHit data{};
};

class ScriptedCollisionWorld final : public CollisionWorld {
public:
    std::vector<TraceCall> calls;
    std::deque<ScriptedResult> results;
    CollisionStats empty_stats{};

    void push_miss() { results.push_back({false, {}}); }
    void push_hit(const SweepHit& hit) { results.push_back({true, hit}); }

    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*,
                        const LineTraceQuery*) override {
        return false;
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit,
                    const Object*, float, bool, SweepContact contact,
                    const LineTraceQuery*) override {
        calls.push_back({start, end, extent, contact});
        if (results.empty()) return false;
        const ScriptedResult r = results.front();
        results.pop_front();
        if (r.hit && hit) *hit = r.data;
        return r.hit;
    }
    const CollisionStats& stats() const override { return empty_stats; }
    bool point_check(const Vec3&, const Vec3&, SweepHit*, bool) const override { return false; }
};

struct ScopedCollision {
    CollisionWorld* prev = collision_world();
    explicit ScopedCollision(CollisionWorld* next) { set_collision_world(next); }
    ~ScopedCollision() { set_collision_world(prev); }
};

template <typename Fill, typename Read>
void call_native(Vm& vm, Object* self, const char* fn_name, Fill&& fill, Read&& read) {
    Function* fn = vm.linker().find_function(self->cls, names().make(fn_name));
    CHECK(fn != nullptr);
    if (!fn) return;
    std::vector<uint8_t> parms(size_t(std::max(1, fn->props_size)), 0);
    fill(fn, parms.data());
    vm.call(self, fn, parms.data(), /*native_buffer=*/true);
    read(fn, parms.data());
}

Property* req_prop(Struct* s, const char* name) {
    Property* p = s ? s->find_prop(names().make(name)) : nullptr;
    CHECK(p != nullptr);
    return p;
}

template <typename T>
void put_field(Struct* s, uint8_t* buf, const char* name, const T& v) {
    if (Property* p = req_prop(s, name)) std::memcpy(buf + p->offset, &v, sizeof v);
}

template <typename T>
T get_field(Struct* s, const uint8_t* buf, const char* name) {
    T v{};
    if (Property* p = req_prop(s, name)) std::memcpy(&v, buf + p->offset, sizeof v);
    return v;
}

bool get_bool_field(Struct* s, const uint8_t* buf, const char* name) {
    Property* p = req_prop(s, name);
    return p ? bool_get(p, buf + p->offset) : false;
}

bool boot_sp00(MeRuntime& runtime, std::unique_ptr<MeWorld>& session_out, GameStartup& game_out) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return false;
    CHECK(data && alc);
    if (!data || !alc) return false;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 phase1 boot failed");
    session_out = std::make_unique<MeWorld>(runtime);
    std::string why;
    if (!session_out->prepare(alc, why)) throw std::runtime_error(why);
    game_out = session_out->start();
    CHECK(game_out.error.empty() && game_out.pawn);
    return game_out.error.empty() && game_out.pawn != nullptr;
}

}  // namespace

// Phase 1 Batch 1A: GetLastMovementTraceInfoStatic (0x011f2d80),
// TestCanUnCrouch (0x011fa8d0), UTdMove_Crouch::PrePerformPhysics (0x011fe160),
// FloorDeclineTooSteep (0x011f30a0), and CheckDoubleJump (0x011f5820).
TEST(me_parkour_phase1a_natives_and_crouch_parity) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;

    auto& w = session->world;
    Object* pawn = game.pawn;
    Object* move_walk = apt::property(pawn, "Moves").element(1).object();
    Object* move_crouch = apt::property(pawn, "Moves").element(15).object();
    Object* move_slide = apt::property(pawn, "Moves").element(16).object();
    Object* move_climb = apt::property(pawn, "Moves").element(6).object();
    CHECK(move_walk && move_crouch && move_slide && move_climb);
    if (!move_walk || !move_crouch || !move_slide || !move_climb) return;

    // Create dummy actor + component with distinct actor vs component exclusion flags.
    Class* actor_cls = w.linker().find_class("Engine.Actor");
    Class* comp_cls = w.linker().find_class("Engine.PrimitiveComponent");
    CHECK(actor_cls && comp_cls);
    if (!actor_cls || !comp_cls) return;
    Object* hit_actor = runtime.vm->new_object(actor_cls, pawn->outer, names().make("Phase1HitActor"));
    Object* hit_comp = runtime.vm->new_object(comp_cls, hit_actor, names().make("Phase1HitComp"));
    w.set_bool(hit_actor, "bExludeHandMoves", true);
    w.set_bool(hit_actor, "bExludeFootMoves", false);
    w.set_bool(hit_comp, "bDenyHandMoves", false);
    w.set_bool(hit_comp, "bDenyFootMoves", true);  // Must NOT be read by GetLastMovementTraceInfoStatic.
    w.set_object(hit_comp, "Owner", hit_actor);

    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);

    auto read_last_info = [&](Object*& out_actor, int32_t& out_hands, int32_t& out_feet) {
        out_actor = reinterpret_cast<Object*>(uintptr_t(0xdeadbeefu));
        out_hands = -1;
        out_feet = -1;
        call_native(
            *runtime.vm, move_walk, "GetLastMovementTraceInfoStatic",
            [](Function*, uint8_t*) {},
            [&](Function* fn, const uint8_t* parms) {
                out_actor = get_field<Object*>(fn, parms, "HitActor");
                out_hands = get_field<int32_t>(fn, parms, "ExcludeHandMoves");
                out_feet = get_field<int32_t>(fn, parms, "ExcludeFootMoves");
            });
    };

    // 1. MovementTraceForBlocking hit -> GetLastMovementTraceInfoStatic reads actor flags only.
    {
        SweepHit h{};
        h.time = 0.25f;
        h.location = {10.f, 0.f, 0.f};
        h.normal = {-1.f, 0.f, 0.f};
        h.actor = hit_actor;
        h.component = hit_comp;
        mock.push_hit(h);
        bool blocked = false;
        call_native(
            *runtime.vm, move_walk, "MovementTraceForBlocking",
            [&](Function* fn, uint8_t* parms) {
                put_field(fn, parms, "End", Vec3{100.f, 0.f, 0.f});
                put_field(fn, parms, "Start", Vec3{0.f, 0.f, 0.f});
                put_field(fn, parms, "Extent", Vec3{10.f, 10.f, 10.f});
            },
            [&](Function* fn, const uint8_t* parms) {
                blocked = get_bool_field(fn, parms, "ReturnValue");
            });
        CHECK(blocked);

        Object* last_actor = nullptr;
        int32_t hands = -1, feet = -1;
        read_last_info(last_actor, hands, feet);
        CHECK(last_actor == hit_actor);
        CHECK_EQ(hands, 1);
        CHECK_EQ(feet, 0);  // Component bDenyFootMoves ignored by 0x011f2d80.
    }

    // 2. Miss clears persistent last actor to null (0x011f3ffc).
    {
        mock.push_miss();
        bool blocked = true;
        call_native(
            *runtime.vm, move_walk, "MovementTraceForBlocking",
            [&](Function* fn, uint8_t* parms) {
                put_field(fn, parms, "End", Vec3{100.f, 0.f, 0.f});
                put_field(fn, parms, "Start", Vec3{0.f, 0.f, 0.f});
                put_field(fn, parms, "Extent", Vec3{10.f, 10.f, 10.f});
            },
            [&](Function* fn, const uint8_t* parms) {
                blocked = get_bool_field(fn, parms, "ReturnValue");
            });
        CHECK(!blocked);

        Object* last_actor = hit_actor;
        int32_t hands = -1, feet = -1;
        read_last_info(last_actor, hands, feet);
        CHECK(last_actor == nullptr);
        CHECK_EQ(hands, 0);
        CHECK_EQ(feet, 0);
    }

    // 3. TestCanUnCrouch uses TdPawn CDO cylinder (H=90, R=30 -> End.z = S.z + 58),
    // NOT live crouched cylinder, and updates last_movement_trace_actor.
    {
        Object* live_cyl = apt::property(pawn, "CylinderComponent").object();
        CHECK(live_cyl != nullptr);
        const float saved_h = w.get_float(live_cyl, "CollisionHeight");
        const float saved_r = w.get_float(live_cyl, "CollisionRadius");
        const Vec3 saved_loc = w.get_vec(pawn, "Location");
        w.set_float(live_cyl, "CollisionHeight", 61.f);
        w.set_float(live_cyl, "CollisionRadius", 20.f);
        w.set_vec(pawn, "Location", {12.f, 34.f, 61.f});

        mock.calls.clear();
        SweepHit ceiling{};
        ceiling.time = 0.5f;
        ceiling.location = {12.f, 34.f, 90.f};
        ceiling.normal = {0.f, 0.f, -1.f};
        ceiling.actor = hit_actor;
        mock.push_hit(ceiling);
        bool can = true;
        call_native(
            *runtime.vm, move_crouch, "TestCanUnCrouch", [](Function*, uint8_t*) {},
            [&](Function* fn, const uint8_t* parms) { can = get_bool_field(fn, parms, "ReturnValue"); });
        CHECK(!can);
        CHECK_EQ(mock.calls.size(), size_t(1));
        if (!mock.calls.empty()) {
            CHECK_NEAR(mock.calls[0].start.z, 61.f, 1e-4f);
            CHECK_NEAR(mock.calls[0].end.z, 61.f + (90.f * 2.f - 122.f), 1e-4f);
            CHECK_NEAR(mock.calls[0].extent.z, 90.f, 1e-4f);
        }
        Object* last_actor = nullptr;
        int32_t hands = 0, feet = 0;
        read_last_info(last_actor, hands, feet);
        CHECK(last_actor == hit_actor);

        // UTdMove_Crouch::PrePerformPhysics updates PawnOwner.bCanUnCrouch only.
        const uint8_t saved_state = w.get_byte(pawn, "MovementState");
        w.set_byte(pawn, "MovementState", 15);  // MOVE_Crouch
        w.set_bool(pawn, "bCanUnCrouch", true);
        mock.push_hit(ceiling);
        me_tick_player_move(w, pawn, 1.f / 30.f);
        CHECK(!w.get_bool(pawn, "bCanUnCrouch"));

        mock.push_miss();
        me_tick_player_move(w, pawn, 1.f / 30.f);
        CHECK(w.get_bool(pawn, "bCanUnCrouch"));
        read_last_info(last_actor, hands, feet);
        CHECK(last_actor == nullptr);  // Miss cleared persistent actor.

        w.set_byte(pawn, "MovementState", saved_state);
        w.set_float(live_cyl, "CollisionHeight", saved_h);
        w.set_float(live_cyl, "CollisionRadius", saved_r);
        w.set_vec(pawn, "Location", saved_loc);
    }

    // 4. TdMove_Slide.FloorDeclineTooSteep (0x011f30a0) binary64 -0.72 cutoff + Inf XY.
    {
        auto eval_steep = [&](Vec3 floor) {
            w.set_vec(pawn, "Floor", floor);
            bool steep = false;
            call_native(
                *runtime.vm, move_slide, "FloorDeclineTooSteep", [](Function*, uint8_t*) {},
                [&](Function* fn, const uint8_t* parms) {
                    steep = get_bool_field(fn, parms, "ReturnValue");
                });
            return steep;
        };
        CHECK(!eval_steep({0.f, 0.f, 0.72f}));  // float(0.72) == 0.7200000286 > double(0.72)
        CHECK(eval_steep({0.f, 0.f, std::nextafter(0.72f, 0.f)}));
        CHECK(eval_steep({0.f, 0.f, 0.5f}));
        CHECK(!eval_steep({0.f, 0.f, 1.f}));
        CHECK(!eval_steep({std::numeric_limits<float>::infinity(), 0.f, 0.5f}));  // Inf*0 = NaN -> false
    }

    // 5. TdMove_WallClimb.CheckDoubleJump (0x011f5820) guards, formula, and 480 boundary.
    {
        Object* cyl = apt::property(pawn, "CylinderComponent").object();
        const float h = w.get_float(cyl, "CollisionHeight");
        w.set_vec(pawn, "Location", {0.f, 0.f, 100.f});
        w.set_float(move_climb, "MinUpwardsVelocityToDoubleJump", 100.f);
        w.set_float(move_climb, "WallClimbingGravity", 200.f);
        w.set_float(move_climb, "GroundZLoc", 0.f);
        w.set_vec(move_climb, "PossibleEdgeDestination", {0.f, 0.f, 480.f});
        w.set_bool(move_climb, "bPerformedDoubleJump", false);
        w.set_bool(move_climb, "bFoundPossibleHandPlant", true);

        // Guard: 480.f > (dest.z - GroundZLoc) is strict, so 480.f exact must NOT fire.
        w.set_vec(pawn, "Velocity", {100.f, 0.f, 50.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        CHECK(!w.get_bool(move_climb, "bPerformedDoubleJump"));
        CHECK_NEAR(w.get_vec(pawn, "Velocity").z, 50.f, 1e-5f);

        // Guard: MinUpwardsVelocityToDoubleJump > vel.z is strict, so equal must NOT fire.
        w.set_vec(move_climb, "PossibleEdgeDestination", {0.f, 0.f, 300.f});
        w.set_vec(pawn, "Velocity", {100.f, 0.f, 100.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        CHECK(!w.get_bool(move_climb, "bPerformedDoubleJump"));

        // Guard: bFoundPossibleHandPlant false must NOT fire.
        w.set_bool(move_climb, "bFoundPossibleHandPlant", false);
        w.set_vec(pawn, "Velocity", {100.f, 0.f, 50.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        CHECK(!w.get_bool(move_climb, "bPerformedDoubleJump"));

        // Valid double jump: exact velocity, unit Acceleration, bPerformedDoubleJump set.
        w.set_bool(move_climb, "bFoundPossibleHandPlant", true);
        w.set_vec(pawn, "Velocity", {100.f, 0.f, 50.f});
        w.set_vec(pawn, "Acceleration", {999.f, 999.f, 999.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        const float expected_a = ((300.f - (h + 100.f)) + 4.f) * 200.f * 4.f;
        const float expected_vz = std::sqrt(expected_a);
        const Vec3 v = w.get_vec(pawn, "Velocity");
        const Vec3 acc = w.get_vec(pawn, "Acceleration");
        const float inv = 1.f / std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        CHECK(w.get_bool(move_climb, "bPerformedDoubleJump"));
        CHECK_NEAR(v.x, 100.f, 1e-5f);
        CHECK_NEAR(v.z, expected_vz, 1e-3f);
        CHECK_NEAR(acc.x, v.x * inv, 1e-4f);
        CHECK_NEAR(acc.y, 0.f, 1e-5f);
        CHECK_NEAR(acc.z, v.z * inv, 1e-4f);

        // One-shot guard: calling again does nothing.
        w.set_vec(pawn, "Velocity", {10.f, 0.f, 10.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        CHECK_NEAR(w.get_vec(pawn, "Velocity").z, 10.f, 1e-5f);

        // Negative a clamps to 0.01f -> sqrt(0.01f) == 0.1f.
        w.set_bool(move_climb, "bPerformedDoubleJump", false);
        w.set_vec(move_climb, "PossibleEdgeDestination", {0.f, 0.f, 50.f});
        w.set_vec(pawn, "Velocity", {0.f, 0.f, 0.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        CHECK(w.get_bool(move_climb, "bPerformedDoubleJump"));
        CHECK_NEAR(w.get_vec(pawn, "Velocity").z, std::sqrt(0.01f), 1e-5f);
        CHECK_NEAR(w.get_vec(pawn, "Acceleration").z, 1.f, 1e-4f);
    }

    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

// Phase 1 Batch 1A: FindLedge (0x011f4160) and FindLedgeEx (0x011f47a0)
// all 6 return-table paths, poison output untouched on 0, oblique wall,
// zero dot, and miss-retained component owner semantics (0x011f4f98).
TEST(me_parkour_phase1a_find_ledge_and_ex_parity) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;

    auto& w = session->world;
    Object* pawn = game.pawn;
    Object* move = apt::property(pawn, "Moves").element(1).object();
    auto* ledge_type = static_cast<Struct*>(w.linker().find("TdGame.TdPawn.LedgeHitInfo", "ScriptStruct"));
    Class* actor_cls = w.linker().find_class("Engine.Actor");
    Class* comp_cls = w.linker().find_class("Engine.PrimitiveComponent");
    CHECK(move && ledge_type && actor_cls && comp_cls);
    if (!move || !ledge_type || !actor_cls || !comp_cls) return;

    Object* wall_actor = runtime.vm->new_object(actor_cls, pawn->outer, names().make("Phase1WallActor"));
    Object* comp_owner = runtime.vm->new_object(actor_cls, pawn->outer, names().make("Phase1CompOwner"));
    Object* wall_comp = runtime.vm->new_object(comp_cls, comp_owner, names().make("Phase1WallComp"));
    Object* top_actor = runtime.vm->new_object(actor_cls, pawn->outer, names().make("Phase1TopActor"));
    w.set_bool(wall_actor, "bExludeHandMoves", true);
    w.set_bool(comp_owner, "bExludeFootMoves", true);
    w.set_object(wall_comp, "Owner", comp_owner);
    w.set_bool(wall_comp, "bDenyHandMoves", false);
    w.set_bool(wall_comp, "bDenyFootMoves", false);
    w.set_float(pawn, "LedgeFindDepth", 4.f);

    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);

    struct LedgeOut {
        Vec3 loc{}, lnorm{}, mnorm{};
        Object* actor = nullptr;
        bool feet = false, hands = false;
    };

    auto invoke = [&](bool ex, Vec3 start, Vec3 end, Vec3 extent, LedgeOut& out, bool poison) -> int32_t {
        int32_t ret = -99;
        const char* fn_name = ex ? "FindLedgeEx" : "FindLedge";
        call_native(
            *runtime.vm, move, fn_name,
            [&](Function* fn, uint8_t* parms) {
                Property* p_out = req_prop(fn, "out_LedgeHit");
                if (poison && p_out) {
                    put_field(ledge_type, parms + p_out->offset, "LedgeLocation", Vec3{777.f, 888.f, 999.f});
                    put_field(ledge_type, parms + p_out->offset, "LedgeNormal", Vec3{1.f, 2.f, 3.f});
                    put_field(ledge_type, parms + p_out->offset, "MoveNormal", Vec3{4.f, 5.f, 6.f});
                    put_field(ledge_type, parms + p_out->offset, "MoveActor", top_actor);
                }
                put_field(fn, parms, "Start", start);
                put_field(fn, parms, "End", end);
                put_field(fn, parms, "Extent", extent);
            },
            [&](Function* fn, const uint8_t* parms) {
                Property* p_out = req_prop(fn, "out_LedgeHit");
                if (p_out) {
                    const uint8_t* s = parms + p_out->offset;
                    out.loc = get_field<Vec3>(ledge_type, s, "LedgeLocation");
                    out.lnorm = get_field<Vec3>(ledge_type, s, "LedgeNormal");
                    out.mnorm = get_field<Vec3>(ledge_type, s, "MoveNormal");
                    out.actor = get_field<Object*>(ledge_type, s, "MoveActor");
                    out.feet = get_bool_field(ledge_type, s, "FeetExcluded");
                    out.hands = get_bool_field(ledge_type, s, "HandsExcluded");
                }
                ret = ex ? get_field<int32_t>(fn, parms, "ReturnValue")
                         : int32_t(get_bool_field(fn, parms, "ReturnValue"));
            });
        return ret;
    };

    const Vec3 S{0.f, 0.f, 100.f}, E{100.f, 0.f, 100.f}, X{10.f, 10.f, 20.f};

    // Row 1: FindLedgeEx thin upward cast hits with time > 0 -> returns 0, output untouched.
    {
        mock.calls.clear();
        SweepHit thin{};
        thin.time = 0.4f;
        thin.normal = {0.f, 0.f, -1.f};
        mock.push_hit(thin);
        LedgeOut out{};
        CHECK_EQ(invoke(true, S, E, X, out, true), 0);
        CHECK_EQ(mock.calls.size(), size_t(1));
        CHECK_NEAR(mock.calls[0].start.z, 81.f, 1e-4f);
        CHECK_NEAR(mock.calls[0].end.z, 119.f, 1e-4f);
        CHECK_NEAR(mock.calls[0].extent.z, 1.f, 1e-4f);
        CHECK_NEAR(out.loc.x, 777.f, 1e-4f);  // Poison untouched.
        CHECK(out.actor == top_actor);
    }

    // Row 2: First downward ray misses -> FindLedge returns 0; FindLedgeEx returns 1
    // retaining wall Z and component owner (0x011f4f98), with hit.actor cleared by miss.
    {
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {50.f, 0.f, 103.f};
        wall.normal = {-1.f, 0.f, 0.f};
        wall.actor = wall_actor;
        wall.component = wall_comp;

        mock.calls.clear();
        mock.push_hit(wall);  // forward hit (FindLedge skips thin probe)
        mock.push_miss();     // downward miss
        LedgeOut out_plain{};
        CHECK_EQ(invoke(false, S, E, X, out_plain, true), 0);
        CHECK_EQ(mock.calls.size(), size_t(2));
        CHECK_NEAR(out_plain.loc.x, 777.f, 1e-4f);

        mock.calls.clear();
        mock.push_miss();     // thin upward clear
        mock.push_hit(wall);  // forward hit
        mock.push_miss();     // downward miss -> clears hit.actor, retains hit.component & location.z
        LedgeOut out_ex{};
        CHECK_EQ(invoke(true, S, E, X, out_ex, true), 1);
        CHECK_EQ(mock.calls.size(), size_t(3));
        CHECK_NEAR(out_ex.loc.x, 60.f, 1e-3f);
        CHECK_NEAR(out_ex.loc.z, 103.f, 1e-3f);
        CHECK_NEAR(out_ex.lnorm.x, -1.f, 1e-4f);
        CHECK_NEAR(out_ex.mnorm.x, -1.f, 1e-4f);
        CHECK(out_ex.actor == comp_owner);  // Component.Owner survived downward miss.
        CHECK(out_ex.feet);                 // comp_owner.bExludeFootMoves == true.
        CHECK(!out_ex.hands);               // wall_actor was cleared on downward miss!
    }

    // Row 3: First downward ray hits with time > 0 (oblique 45 deg wall) -> FindLedge=1, FindLedgeEx=2.
    {
        const float inv_s2 = 1.f / std::sqrt(2.f);
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {40.f, 0.f, 100.f};
        wall.normal = {-inv_s2, -inv_s2, 0.f};
        wall.actor = wall_actor;
        SweepHit top{};
        top.time = 0.25f;
        top.location = {60.f, 0.f, 112.f};
        top.normal = {0.f, 0.f, 1.f};
        top.actor = top_actor;

        mock.calls.clear();
        mock.push_miss();
        mock.push_hit(wall);
        mock.push_hit(top);
        LedgeOut out_ex{};
        CHECK_EQ(invoke(true, S, E, X, out_ex, true), 2);
        // reach = (1 + sqrt(0.5)*sqrt(0.5)*K) * 10 / sqrt(0.5) = (1 + 0.5*K)*10*sqrt(2)
        const float expected_reach =
            float((1.0 + std::sqrt(1.0 - double(inv_s2 * inv_s2)) * double(inv_s2) *
                             double(0.8284270167350769f)) *
                  10.0) /
            inv_s2;
        CHECK_NEAR(out_ex.loc.x, 40.f + expected_reach, 1e-2f);
        CHECK_NEAR(out_ex.loc.z, 112.f, 1e-4f);
        CHECK_NEAR(out_ex.lnorm.z, 1.f, 1e-4f);
        CHECK_NEAR(out_ex.mnorm.x, -inv_s2, 1e-4f);
        CHECK(out_ex.actor == top_actor);
    }

    // Zero-dot case (wall normal perpendicular to approach): no division by zero / NaN.
    {
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {50.f, 0.f, 100.f};
        wall.normal = {0.f, 1.f, 0.f};  // dot(wall, dir=(1,0,0)) == 0
        wall.actor = wall_actor;
        SweepHit top{};
        top.time = 0.2f;
        top.location = {60.f, -4.f, 110.f};
        top.normal = {0.f, 0.f, 1.f};
        top.actor = top_actor;
        mock.calls.clear();
        mock.push_hit(wall);
        mock.push_hit(top);
        LedgeOut out{};
        CHECK_EQ(invoke(false, S, E, X, out, true), 1);
        CHECK(std::isfinite(out.loc.x) && std::isfinite(out.loc.y) && std::isfinite(out.loc.z));
        CHECK_NEAR(out.loc.x, 60.f, 1e-3f);  // reach == Extent.x == 10, undivided.
    }

    // Row 4: Downward ray starts in contact (time == 0), midpoint retry misses -> 0 untouched.
    {
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {50.f, 0.f, 100.f};
        wall.normal = {-1.f, 0.f, 0.f};
        wall.actor = wall_actor;
        SweepHit embedded{};
        embedded.time = 0.f;
        embedded.location = {64.f, 0.f, 120.f};
        embedded.normal = {0.f, 0.f, 1.f};
        embedded.actor = top_actor;

        mock.calls.clear();
        mock.push_miss();
        mock.push_hit(wall);
        mock.push_hit(embedded);
        mock.push_miss();
        LedgeOut out{};
        CHECK_EQ(invoke(true, S, E, X, out, true), 0);
        CHECK_EQ(mock.calls.size(), size_t(4));
        CHECK_NEAR(mock.calls[3].start.z, 100.f, 1e-3f);  // Midpoint between 120 and 80.
        CHECK_NEAR(out.loc.x, 777.f, 1e-4f);
    }

    // Row 5: Downward ray time == 0, midpoint retry hits at time == 0 -> returns 1, wall normals, retry Z.
    {
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {50.f, 0.f, 100.f};
        wall.normal = {-1.f, 0.f, 0.f};
        wall.actor = wall_actor;
        SweepHit embedded{};
        embedded.time = 0.f;
        embedded.location = {64.f, 0.f, 120.f};
        embedded.normal = {0.f, 0.f, 1.f};
        SweepHit retry_zero{};
        retry_zero.time = 0.f;
        retry_zero.location = {64.f, 0.f, 99.f};
        retry_zero.normal = {0.f, 0.f, 1.f};
        retry_zero.actor = top_actor;

        mock.calls.clear();
        mock.push_miss();
        mock.push_hit(wall);
        mock.push_hit(embedded);
        mock.push_hit(retry_zero);
        LedgeOut out{};
        CHECK_EQ(invoke(true, S, E, X, out, true), 1);
        CHECK_NEAR(out.loc.z, 99.f, 1e-4f);
        CHECK_NEAR(out.lnorm.x, -1.f, 1e-4f);
        CHECK_NEAR(out.mnorm.x, -1.f, 1e-4f);
        CHECK(out.actor == top_actor);
    }

    // Row 6: Downward ray time == 0, midpoint retry hits at time > 0 -> returns 2, retry normal & Z.
    {
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {50.f, 0.f, 100.f};
        wall.normal = {-1.f, 0.f, 0.f};
        wall.actor = wall_actor;
        SweepHit embedded{};
        embedded.time = 0.f;
        embedded.location = {64.f, 0.f, 120.f};
        embedded.normal = {0.f, 0.f, 1.f};
        SweepHit retry_ok{};
        retry_ok.time = 0.3f;
        retry_ok.location = {64.f, 0.f, 94.f};
        retry_ok.normal = {0.f, 0.f, 1.f};
        retry_ok.actor = top_actor;

        mock.calls.clear();
        mock.push_miss();
        mock.push_hit(wall);
        mock.push_hit(embedded);
        mock.push_hit(retry_ok);
        LedgeOut out{};
        CHECK_EQ(invoke(true, S, E, X, out, true), 2);
        CHECK_NEAR(out.loc.z, 94.f, 1e-4f);
        CHECK_NEAR(out.lnorm.z, 1.f, 1e-4f);
        CHECK_NEAR(out.mnorm.x, -1.f, 1e-4f);
        CHECK(out.actor == top_actor);
    }

    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}
