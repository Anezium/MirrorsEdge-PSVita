// Host-only input replay. Positions and state numbers are observations, not inputs.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/kismet.h"
#include "core/me_parkour.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/props.h"
#include "core/script.h"
#include "core/ue_math.h"

namespace {
using namespace amr;

std::string label(Object* obj) {
    return obj ? names().str(obj->name) : "-";
}

std::string text(World& w, Object* o, const char* key) {
    auto* p = w.prop_of(o, key);
    if (!o->props || !p || p->pk != PropKind::Str) return {};
    ScriptArray s;
    std::memcpy(&s, o->props + p->offset, sizeof s);
    return str_get(s);
}

void fields(World& w, Object* o) {
    std::printf("fields %s", label(o).c_str());
    for (auto* p : o->cls->all_props) {
        if (label(p->outer).compare(0, 2, "Td") && label(p->outer).find("_Td") == std::string::npos) continue;
        const auto key = label(p);
        const auto* v = o->props + p->offset;
        std::printf(" %s=", key.c_str());
        switch (p->pk) {
        case PropKind::Float: std::printf("%g", w.get_float(o, key.c_str())); break;
        case PropKind::Bool: std::printf("%d", w.get_bool(o, key.c_str())); break;
        case PropKind::Byte: std::printf("%u", unsigned(*v)); break;
        case PropKind::Int: {
            int n;
            std::memcpy(&n, v, sizeof n);
            std::printf("%d", n);
            break;
        }
        case PropKind::Struct:
            if (label(prop_struct_type(p)) == "Vector") {
                auto a = w.get_vec(o, key.c_str());
                std::printf("%g,%g,%g", a.x, a.y, a.z);
            } else std::printf("%s", label(prop_struct_type(p)).c_str());
            break;
        case PropKind::Name: std::printf("%s", names().str(w.get_name(o, key.c_str())).c_str()); break;
        case PropKind::Object: std::printf("%s", label(w.get_object(o, key.c_str())).c_str()); break;
        case PropKind::Array: {
            ScriptArray a;
            std::memcpy(&a, v, sizeof a);
            auto* inner = prop_inner(p);
            std::printf("%d", a.num);
            if (key != "BelongToTracks" && key != "BelongToChallenge") break;
            for (int i = 0; i < a.num; ++i) {
                const auto* row = static_cast<uint8_t*>(a.data) + i * prop_element_stride(inner);
                if (inner->pk == PropKind::Byte) std::printf(":%u", unsigned(*row));
                if (inner->pk != PropKind::Struct) continue;
                std::printf(" [");
                for (auto* member : prop_struct_type(inner)->all_props) {
                    const auto* data = row + member->offset;
                    if (member->pk == PropKind::Byte) std::printf("%s:%u ", label(member).c_str(), unsigned(*data));
                    if (member->pk == PropKind::Int) {
                        int n;
                        std::memcpy(&n, data, sizeof n);
                        std::printf("%s:%d ", label(member).c_str(), n);
                    }
                }
                std::printf("]");
            }
            break;
        }
        default: break;
        }
    }
    std::puts("");
}

void survey(MeWorld& session, Object* start) {
    auto& w = session.world;
    const auto pos = w.get_vec(start, "Location");
    const int yaw = w.get_rot(start, "Rotation").yaw;
    const auto& math = UeMath::get();
    if (label(start) == "TdTutorialStart_7" || label(start) == "TdTutorialStart_11" ||
        label(start) == "TdTutorialStart_22") {
        for (int d = 0; d < 2400; d += 100) {
            Vec3 at{pos.x + d * math.cos_u(yaw), pos.y + d * math.sin_u(yaw), pos.z + 100};
            std::printf("lane %s %d %.0f %.0f", label(start).c_str(), d, at.x, at.y);
            for (int sign : {-1, 1}) {
                auto h = session.collision.trace(at, {at.x, at.y + sign * 520, at.z});
                Vec3 above{at.x, h.location.y + sign * 4, pos.z + 920};
                auto cap = session.collision.trace(above, {above.x, above.y, pos.z - 120});
                std::printf(" %s:%.0f/%.0f", label(h.actor).c_str(), h.location.y, cap.location.z);
            }
            std::puts("");
        }
    }
    Object* last = nullptr;
    for (int i = 0; i <= 1600; i += 8) {
        Vec3 a{pos.x + i * math.cos_u(yaw), pos.y + i * math.sin_u(yaw), pos.z + 256};
        Vec3 b{a.x, a.y, pos.z - 240};
        const auto hit = session.collision.trace(a, b);
        if (hit.actor == last && i != 0) continue;
        last = hit.actor;
        const auto under = session.collision.trace({a.x, a.y, pos.z - 72}, a);
        std::printf("survey %s d=%d xy=%.0f,%.0f top=%.1f under=%.1f %s %s\n",
                    label(start).c_str(), i, a.x, a.y, hit.hit ? hit.location.z : 0.f,
                    under.hit ? under.location.z : 0.f, label(hit.actor).c_str(), label(hit.component).c_str());
    }
}

void audit(MeWorld& session, Object* pawn) {
    auto& w = session.world;
    auto* k = w.kismet();
    auto* game = w.get_object(w.world_info(), "Game");
    const auto* state = w.script_state(game);
    std::printf("game %s state=%s\n", label(game->cls).c_str(), label(state ? state->state : nullptr).c_str());
    fields(w, game);
    for (auto* seq : k->sequences()) {
        std::printf("sequence %s %s\n", seq->path().c_str(), text(w, seq, "ObjName").c_str());
        for (auto* node : k->sequence_objects(seq)) {
            if (!node || !node->props) continue;
            std::printf("  %s %s %s %s %s\n", label(node).c_str(), label(node->cls).c_str(),
                        label(w.get_object(node, "Originator")).c_str(),
                        names().str(w.get_name(node, "EventName")).c_str(),
                        text(w, node, "ObjComment").c_str());
            if (label(node->cls).find("Td") != std::string::npos) fields(w, node);
        }
    }
    for (auto* a : w.actors()) {
        if (!a || !a->props) continue;
        const auto name = label(a->cls);
        if (name.find("Volume") == std::string::npos && name.find("Trigger") == std::string::npos &&
            name.find("Checkpoint") == std::string::npos && name.find("Start") == std::string::npos) continue;
        const auto v = w.get_vec(a, "Location");
        std::printf("actor %s %s %.1f %.1f %.1f %d %s\n", label(a).c_str(), name.c_str(),
                    v.x, v.y, v.z, w.get_rot(a, "Rotation").yaw, names().str(w.get_name(a, "Tag")).c_str());
        if (name.compare(0, 2, "Td") == 0) fields(w, a);
        if (name == "TdTutorialStart") survey(session, a);
    }
    fields(w, pawn);
    auto* p = w.prop_of(pawn, "Moves");
    ScriptArray moves;
    if (!p || p->pk != PropKind::Array || prop_element_stride(prop_inner(p)) != sizeof(Object*))
        throw std::runtime_error("invalid Moves");
    std::memcpy(&moves, pawn->props + p->offset, sizeof moves);
    for (int i = 0; i < moves.num; ++i) {
        auto* move = static_cast<Object**>(moves.data)[i];
        if (move) std::printf("slot %d %s\n", i, label(move->cls).c_str());
        if (move) fields(w, move);
    }
    auto* manager = w.get_object(pawn, "MoveManager");
    if (!manager) throw std::runtime_error("no move manager");
    std::printf("manager %s\n", label(manager->cls).c_str());
    for (auto* obj : w.linker().objects()) {
        if (!obj || !obj->outer) continue;
        if (obj->kind == ObjKind::Enum) {
            const auto& values = static_cast<Enum*>(obj)->values;
            if (!values.empty() && names().str(values.front()).compare(0, 4, "EMC_") == 0)
                for (size_t i = 0; i < values.size(); ++i)
                    std::printf("challenge %zu %s\n", i, names().str(values[i]).c_str());
        }
        if (obj->kind != ObjKind::Function) continue;
        const auto cls = label(obj->outer);
        if (cls.compare(0, 6, "TdMove") && cls.compare(0, 10, "TdTutorial") &&
            cls != "TdSPTutorialGame" && cls != "TdPawn" && cls != "TdPlayerMoveManager" &&
            label(obj->outer->outer) != "TdSPTutorialGame") continue;
        const auto* fn = static_cast<Function*>(obj);
        std::printf("script %s", fn->path().c_str());
        ScriptVisitor visit;
        visit.on_token = [&](int32_t at, uint8_t token) {
            if (token == EX_ByteConst || token == EX_IntConstByte)
                std::printf(" %d:%u", at, unsigned(fn->script.at(at + 1)));
        };
        visit.on_virtual_call = [&](int32_t at, Name n) { std::printf(" %d:%s", at, names().str(n).c_str()); };
        visit.on_function_ref = [&](int32_t at, uint32_t id) {
            std::printf(" %d:%s", at, label(w.linker().object(id)).c_str());
        };
        if (!fn->script.empty() && !walk_script(*fn, visit, nullptr))
            throw std::runtime_error("invalid script " + fn->path());
        std::puts("");
    }
}

struct Case {
    const char* name;
    uint32_t button;
    int run, hold, expected;
    const char* start = nullptr;
    uint8_t challenge = 0;
};

constexpr Case cases[] = {
    {"jump", MeL1, 0, 5, 11}, {"runjump", MeL1, 35, 5, 11}, {"slide", MeL2, 45, 45, 16},
    {"crouch", MeL2, 0, 30, 15}, {"turn", MeR1, 0, 1, 24}, {"reaction", MeR2, 0, 1, 1},
    {"vent", MeL2, 84, 50, 16, "TdTutorialStart_3", 2},
    {"vault", MeL1, 84, 15, 9, "TdTutorialStart_8", 4},
    {"fence", MeL1, 96, 20, 9, "TdTutorialStart_0", 6},
    {"wall", MeL1, 101, 32, 40, "TdTutorialStart_7", 8},
    {"grab", MeL1, 132, 35, 3, "TdTutorialStart_11", 17},
    {"challenge", MeL1, 44, 10, 11, "TdTutorialStart_1", 1}
};

bool begin_case(MeWorld& session, Object* pawn, const Case& test) {
    auto& w = session.world;
    if (test.start) {
        auto* start = w.linker().find(std::string("Tutorial_p.TheWorld.PersistentLevel.") + test.start);
        if (!start || !w.is_live(start)) throw std::runtime_error("missing tutorial start");
        const auto rot = w.get_rot(start, "Rotation");
        w.set_vec(pawn, "Location", w.get_vec(start, "Location"));
        w.set_rot(pawn, "Rotation", rot);
        w.set_rot(pawn, "DesiredRotation", rot);
        w.set_rot(w.get_object(pawn, "Controller"), "Rotation", rot);
        if (!place_pawn_on_floor(w, pawn)) throw std::runtime_error("no walkable start");
        for (int i = 0; i < 3; ++i) session.tick_pad({1.f / 60});
    }
    if (test.challenge) {
        auto* game = w.get_object(w.world_info(), "Game");
        const bool ok = w.event_parms(game, "StartMovementChallenge", [&](Function* fn, uint8_t* args) {
            auto* index = fn->find_prop(names().make("Index"));
            if (!index || index->pk != PropKind::Int) throw std::runtime_error("challenge ABI");
            const int32_t value = test.challenge;
            std::memcpy(args + index->offset, &value, sizeof value);
        }, {});
        const auto* state = w.script_state(game);
        std::printf("challenge started=%d state=%s active=%d\n", ok,
                    label(state ? state->state : nullptr).c_str(), w.get_byte(game, "ActiveMovementChallenge"));
        return ok && state && label(state->state) == "WalkThrough" &&
               w.get_byte(game, "ActiveMovementChallenge") == test.challenge;
    }
    return true;
}

bool replay(MeWorld& session, Object* pawn, const Case& test, MeParkourInput& input) {
    auto& w = session.world;
    const size_t baseline = w.kismet()->trace_lines().size();
    if (!begin_case(session, pawn, test)) return false;
    const auto start = w.get_vec(pawn, "Location");
    const auto shape = actor_shape(w, pawn);
    if (!shape.valid()) throw std::runtime_error("missing player collision");
    const auto yaw = w.get_rot(pawn, "Rotation").yaw;
    auto prev = w.get_byte(pawn, "MovementState");
    const auto initial = prev;
    float peak = 0;
    float drop = 0;
    bool observed = false;
    bool over = false;
    bool cleared = false;
    Object* obstacle = nullptr;
    const float forward_x = UeMath::get().cos_u(yaw), forward_y = UeMath::get().sin_u(yaw);
    Vec3 edge{};
    bool passed_under = false;
    float obstruction_end = 0;
    const int end = test.run + test.hold + 110;
    for (int i = 0; i < end; ++i) {
        PadSample sample;
        sample.dt = 1.f / 60;
        if (test.run && i < test.run + test.hold) sample.ly = 0;
        if (i >= test.run && i < test.run + test.hold) sample.buttons = test.button;
        if (!input.tick(session, sample)) return false;
        const auto pos = w.get_vec(pawn, "Location");
        const auto vel = w.get_vec(pawn, "Velocity");
        const auto move = w.get_byte(pawn, "MovementState");
        if (move == 16 && test.challenge == 2) {
            const auto low = actor_shape(w, pawn);
            const Vec3 head{pos.x, pos.y, pos.z + low.half_extent.z};
            const Vec3 stand{pos.x, pos.y, start.z + shape.half_extent.z};
            const auto ceiling = session.collision.trace(pos, {pos.x, pos.y, stand.z + 100});
            if (ceiling.hit && ceiling.location.z > head.z && ceiling.location.z < stand.z) {
                if (!passed_under)
                    std::printf("under %s head=%.2f ceiling=%.2f standing=%.2f\n",
                                label(ceiling.actor).c_str(), head.z, ceiling.location.z, stand.z);
                passed_under = true;
                obstruction_end = pos.x + shape.half_extent.x;
            }
        }
        if (move == 9 && !obstacle) {
            edge = w.get_vec(pawn, "MoveLedgeLocation");
            obstacle = w.get_object(pawn, "MovementActor");
            if (!obstacle || (edge.x - pos.x) * forward_x + (edge.y - pos.y) * forward_y <= 0)
                return false;
            std::printf("vault %s edge=%.2f,%.2f,%.2f\n", label(obstacle).c_str(), edge.x, edge.y, edge.z);
        }
        if (obstacle) {
            const auto below = session.collision.trace(pos, {pos.x, pos.y, start.z - shape.half_extent.z});
            const float along = (pos.x - edge.x) * forward_x + (pos.y - edge.y) * forward_y;
            if (move == 9 && along >= 0 && below.hit && below.actor == obstacle && pos.z > below.location.z)
                over = true;
            if (over && move == 1 && along > shape.half_extent.x && below.hit && below.actor != obstacle &&
                below.location.z < edge.z) cleared = true;
        }
        if ((test.expected == 40 || test.expected == 3) && i % 10 == 0) {
            const float x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
            for (int side : {-1, 0, 1}) {
                Vec3 to{pos.x + (side ? -side * y : x) * 400, pos.y + (side ? side * x : y) * 400, pos.z};
                auto h = session.collision.trace(pos, to);
                if (h.hit) std::printf("near %d side=%d d=%.1f normal=%.2f,%.2f,%.2f %s\n", i, side,
                                       h.time * 400, h.normal.x, h.normal.y, h.normal.z, label(h.actor).c_str());
            }
        }
        peak = std::max(peak, pos.z - start.z);
        const bool failed = !w.event_errors().empty() || !w.vm().missing_natives().empty();
        if (i % 10 == 0 || i == test.run || move != prev || failed)
            std::printf("frame %d state=%u phys=%u xyz=%.2f,%.2f,%.2f v=%.1f,%.1f,%.1f yaw=%d k=%d\n",
                        i, unsigned(move), unsigned(w.get_byte(pawn, "Physics")), pos.x, pos.y, pos.z,
                        vel.x, vel.y, vel.z, w.get_rot(pawn, "Rotation").yaw, w.kismet()->activations());
        drop = std::max(drop, start.z - pos.z);
        observed |= move == test.expected || (test.expected == 40 && (move == 4 || move == 5));
        prev = move;
        if (failed) return false;
    }
    const auto pos = w.get_vec(pawn, "Location");
    const int turn = std::abs(((w.get_rot(pawn, "Rotation").yaw - yaw + 32768) & 65535) - 32768);
    std::printf("result %s delta=%.2f,%.2f,%.2f peak=%.2f dip=%.2f yaw=%.2f observed=%d\n", test.name,
                pos.x - start.x, pos.y - start.y, pos.z - start.z, peak, drop, turn * 360.f / 65536, observed);
    if (!observed || initial != 1 || prev != 1 || w.get_byte(pawn, "Physics") != PHYS_Walking ||
        !pawn_movement_info(pawn).on_floor) return false;
    if (test.challenge) {
        bool activated = false, checkpoint = false;
        const auto& lines = w.kismet()->trace_lines();
        for (size_t i = baseline; i < lines.size(); ++i) {
            const auto& line = lines[i].second;
            activated |= line.find(" event TdGame.SeqEvt_TdMovementChallengeStarted ") != std::string::npos;
            checkpoint |= line.find(" event TdGame.SeqEvt_TdTutorialCheckpointCompleted ") != std::string::npos;
        }
        std::printf("challenge event=%d checkpoint=%d\n", activated, checkpoint);
        if (!activated || (test.challenge == 1 && !checkpoint)) return false;
    }
    if (test.challenge == 2 && (!passed_under || pos.x <= obstruction_end)) return false;
    if (test.expected == 9) return cleared;
    if (test.expected == 24) return turn > 32000;
    if (test.button == MeR2) return w.get_bool(w.get_object(pawn, "Controller"), "bReactionTime");
    if (test.expected == 11) return peak > 100 && (!test.run || pos.x - start.x > 500);
    if (test.expected == 15 || test.expected == 16)
        return drop >= 25 && std::fabs(pos.z - start.z) < 1;
    return true;
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc != 4) {
        std::fprintf(stderr, "usage: me_parkour_probe <data root> <ALC3 dir> <audit|case>\n");
        return 2;
    }
    MeRuntime runtime;
    if (!runtime.boot(argv[1], "INT", [](const auto& s) { std::puts(s.c_str()); },
                      MeRuntime::Use::PrepareWorld)) return 1;
    MeParkourInput input(runtime.linker);
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(argv[2], why)) throw std::runtime_error(why);
    auto& w = session.world;
    register_me_parkour_natives(w, *runtime.vm);
    auto& k = *w.kismet();
    k.set_trace(true);
    const auto game = session.start();
    if (!game.error.empty() || !game.pawn || !game.player_input)
        throw std::runtime_error("failed SP00 startup: " + game.error);
    for (int i = 0; i < 60; ++i) session.tick_pad({1.f / 60});
    const auto first = k.trace_lines().size();
    bool ok = w.is_live(game.pawn) && k.sequences().size() == 35 && k.events().size() == 231;
    if (std::strcmp(argv[3], "audit") == 0) {
        audit(session, game.pawn);
    } else {
        const auto* t = std::find_if(std::begin(cases), std::end(cases),
                                     [&](const Case& c) { return !std::strcmp(c.name, argv[3]); });
        if (t == std::end(cases)) throw std::runtime_error("unknown case");
        ok = ok && replay(session, game.pawn, *t, input);
    }
    for (size_t i = first; i < k.trace_lines().size(); ++i)
        std::printf("k %s\n", k.trace_lines()[i].second.c_str());
    for (const auto& [msg, count] : w.event_errors()) std::printf("event %dx %s\n", count, msg.c_str());
    for (const auto& name : runtime.vm->missing_natives()) std::printf("missing %s\n", name.c_str());
    std::printf("VM errors=%zu missing=%zu Kismet=%d\n", w.event_errors().size(),
                runtime.vm->missing_natives().size(), k.activations());
    return ok && w.event_errors().empty() && runtime.vm->missing_natives().empty() ? 0 : 1;
} catch (const amr::VmError& e) {
    std::fprintf(stderr, "VM: %s\n", e.message.c_str());
    return 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_parkour_probe: %s\n", e.what());
    return 1;
}
