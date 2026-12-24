#include "me_voice.h"

#include "audio_runtime.h"
#include "particle_source.h"
#include "world.h"

#include <algorithm>
#include <cstring>

namespace amr {
namespace {
using apt::Value;

float scalar(Value row, const char* field) {
    return row.field(field).as<float>(PropKind::Float);
}

// 012466E0. Both TriggerVO and the later dispatch check the manager's
// controller list. A pawn on a different floor still counts.
int friends(World& w, Object* ai, Object* self, Vec3 from, float radius) {
    const auto bots = apt::property(ai, "AIControllers");
    int count = 0;
    for (int i = 0, n = bots.array().num; i < n; ++i) {
        auto* other = bots.element(i).object();
        if (!other || other == self) continue;
        auto* pawn = w.get_object(other, "Pawn");
        if (!pawn) continue;
        const auto p = w.get_vec(pawn, "Location");
        const float dx = p.x - from.x, dy = p.y - from.y;
        if (dx*dx + dy*dy < radius*radius) ++count;
    }
    return count;
}

// Both queues hold plain fields and non-owning object references. Speak can
// insert a reply at the front, so read the array header again after dispatch.
void remove_item(Object* manager, Value queue, int index) {
    auto& a = *reinterpret_cast<ScriptArray*>(manager->props + queue.property->offset);
    if (index < 0 || index >= a.num) return;
    const int stride = prop_element_stride(prop_inner(queue.property));
    auto* row = static_cast<uint8_t*>(a.data) + index * stride;
    std::memmove(row, row + stride, size_t(a.num - index - 1) * stride);
    array_resize(a, a.num - 1, stride);
}

void radio(World& w, Object* manager, float now) {
    const auto pending = apt::property(manager, "PostponedItems");
    if (!pending.array().num) return;
    const auto first = pending.element(0);
    if (!(now > scalar(first, "PostponedUntil"))) return;
    auto* bot = first.field("BotSource").object();
    auto* source = first.field("Source").object();
    // 01249200 jumps over the sound when the pawn has a controller: a living
    // policeman is heard with the click of his radio only. The helicopter is no
    // TdBotPawn, so its radio lines are always heard.
    if (source && (!bot || !w.get_object(bot, "Controller")))
        if (auto* audio = audio_instance(w.vm()))
            audio->actor_play_sound(source, first.field("Cue").object(), nullptr, false, nullptr);
    remove_item(manager, pending, 0);
}

// 01248F70. Recent lines contribute linearly less until they leave the window.
float noise(World& w, Object* manager, float now) {
    const float window = w.get_float(manager, "WindowSize");
    const auto times = apt::property(manager, "NoiseHistory");
    float sum = 0;
    for (int i = 0, n = times.array().num; i < n; ++i) {
        const float age = now - times.element(i).as<float>(PropKind::Float);
        if (age < window) sum += (window - age) / window;
    }
    return sum * w.get_float(manager, "NoiseFactor");
}

void recover(Value defs, float dt, float seconds) {
    const auto a = defs.array();
    const auto* inner = prop_inner(defs.property);
    const auto* type = prop_struct_type(inner);
    const auto* target = apt::find_property(type, "Prio");
    const auto* current = apt::find_property(type, "currentPrio");
    if (!target || !current) return;
    const int stride = prop_element_stride(inner);
    auto* row = static_cast<uint8_t*>(a.data);
    for (int i = 0; i < a.num; ++i, row += stride) {
        float max, value;
        std::memcpy(&max, row + target->offset, sizeof max);
        std::memcpy(&value, row + current->offset, sizeof value);
        if (value < max)
            put_float(row + current->offset, std::min(max, value + (max / seconds) * dt));
    }
}
}  // namespace

void me_voice_friends(Vm& vm, Frame& f, Object* ai, uint8_t* result) {
    auto* self = vm.get_object(f);
    Vec3 center{};
    vm.get_struct(f, &center, sizeof center);
    const float radius = vm.get_float(f);
    vm.finish(f);
    if (result) put_int(result, friends(*vm.world, ai, self, center, radius));
}

// ATdAIVoiceOverManager::TickSpecial, GOG 41238, 012491C0.
void me_tick_voice(World& w, Object* manager, float dt, float now) {
    radio(w, manager, now);
    const auto defs = apt::property(manager, "VoiceOvers");
    if (!defs.array().num) return;
    recover(defs, dt, w.get_float(manager, "PrioRecoveryTime"));

    const auto queue = apt::property(manager, "ChatterQueue");
    for (int i = queue.array().num - 1; i >= 0; --i) {
        const auto item = queue.element(i);
        const auto def = defs.element(item.field("VO").as<uint8_t>(PropKind::Byte));
        auto* pawn = item.field("Speaker").object();
        if (!def.data || now - scalar(item, "TimeTriggered") > scalar(def, "maxDelayTime") ||
            (pawn && !w.get_object(pawn, "Controller")))
            remove_item(manager, queue, i);
    }

    const float last = w.get_float(manager, "LastTriggerTime");
    if ((last > 0 && now - last < w.get_float(manager, "NextTriggerDelay")) ||
        w.get_float(manager, "QuietUntil") > now) return;

    const auto previous = w.get_byte(manager, "LastVo");
    float best = 0;
    int index = -1;
    for (int i = 0, n = queue.array().num; i < n; ++i) {
        const auto item = queue.element(i);
        const auto id = item.field("VO").as<uint8_t>(PropKind::Byte);
        const auto def = defs.element(id);
        const float priority = scalar(def, "currentPrio");
        if (priority > best && now - scalar(def, "triggeredTime") > scalar(def, "spamTime") &&
            (id != previous || def.field("bCanRepeat").flag()) &&
            now - scalar(item, "TimeTriggered") >= scalar(def, "minDelayTime")) {
            best = priority;
            index = i;
        }
    }

    auto* bot = w.get_object(manager, "LastSpeakerBot");
    if (last > 0 && bot && w.is_live(bot)) {
        const auto anim = defs.element(previous).field("AnimName").as<Name>(PropKind::Name);
        w.event_parms(bot, "StopVOAnimation", [&](Function* fn, uint8_t* args) {
            put_name(args + fn->find_prop(names().make("VOAnimSeqName"))->offset, anim);
            put_float(args + fn->find_prop(names().make("BlendOutTime"))->offset, .2f);
        });
        w.set_object(manager, "LastSpeaker", nullptr);
    }
    if (index < 0) return;

    const auto item = queue.element(index);
    const auto id = item.field("VO").as<uint8_t>(PropKind::Byte);
    auto* pawn = item.field("Speaker").object();
    auto* controller = pawn ? w.get_object(pawn, "Controller") : nullptr;
    int near = 0;
    if (apt::is_a(controller, "TdAIController"))
        near = friends(w, w.get_object(manager, "AIManager"), controller,
                       w.get_vec(pawn, "Location"), w.get_float(manager, "FriendsNearDistance"));
    if (near >= defs.element(id).field("minFriends").as<int>(PropKind::Int)) {
        // Noise defers the winner. Losing the required friends consumes it.
        if (!(best > noise(w, manager, now))) return;
        w.event_parms(manager, "Speak", [&](Function* fn, uint8_t* args) {
            put_byte(args + fn->find_prop(names().make("VO"))->offset, id);
            put_object(args + fn->find_prop(names().make("Speaker"))->offset, pawn);
            put_int(args + fn->find_prop(names().make("voice"))->offset,
                    item.field("voice").as<int>(PropKind::Int));
            put_byte(args + fn->find_prop(names().make("answer"))->offset,
                     item.field("answer").as<uint8_t>(PropKind::Byte));
        });
    }
    remove_item(manager, queue, index);
}
}  // namespace amr
