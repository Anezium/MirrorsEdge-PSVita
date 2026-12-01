#pragma once

#ifndef __vita__
#include "perf.h"

#include <cstdio>

namespace amr {
struct Object;
struct Frame;
class World;
}

namespace amr::script_profile {

struct Capture;
extern thread_local Capture* capture;
extern thread_local Capture* active;

// A capture belongs to the host runner. Only the authoritative world tick
// activates it, including streaming callbacks and the player/Kismet phases.
class Session {
public:
    explicit Session(std::FILE* out);
    ~Session();
    bool finish();

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
};

class Tick {
public:
    explicit Tick(int frame);
    ~Tick();

    Tick(const Tick&) = delete;
    Tick& operator=(const Tick&) = delete;
};

enum class Phase { Event, Streaming, Tick, State, Timer, Player, AnimTree, Kismet };
struct Origin;
extern thread_local const Origin* origin;

struct Origin {
    const Origin* previous = nullptr;
    Phase phase;
    Object* actor;
    World* world;
    float rate;

    Origin(Phase p, World* w = nullptr, Object* a = nullptr, float timer_rate = 0)
        : phase(p), actor(a), world(w), rate(timer_rate) {
        if (active) { previous = origin; origin = this; }
    }
    ~Origin() { if (active) origin = previous; }

    Origin(const Origin&) = delete;
    Origin& operator=(const Origin&) = delete;
};

struct RootRow;
struct CodeRow;

struct Invocation {
    enum class Kind { Script, Native, State };

    Invocation(const Object* node, const Object* self, const Object* caller = nullptr,
               Kind kind = Kind::Script) {
        if (active) begin(node, self, caller, kind);
    }
    ~Invocation() { if (code) end(); }

    Invocation(const Invocation&) = delete;
    Invocation& operator=(const Invocation&) = delete;

    perf::ExclusiveRow* dispatch_row(const Object* executing_node) const;
    perf::ExclusiveRow* root_row() const;

private:
    void begin(const Object* node, const Object* self, const Object* caller, Kind kind);
    void end();

    Invocation* parent = nullptr;
    RootRow* root = nullptr;
    const Object* node = nullptr;
    CodeRow* code = nullptr;
    uint64_t start = 0;

    friend perf::ExclusiveRow* native_row(const Object*, const Frame&);
};

extern thread_local Invocation* invocation;
perf::ExclusiveRow* dispatch_row(const Object* executing_node);
perf::ExclusiveRow* native_row(const Object* fn, const Frame& frame);

// FFrame remains the executing code owner even when a native evaluates its
// arguments or a function evaluates optional defaults in a different frame.
struct Dispatch {
    perf::ExclusiveZone zone;
    explicit Dispatch(const Object* executing_node)
        : zone(perf::kVmDispatch,
               active ? dispatch_row(executing_node) : nullptr,
               invocation ? invocation->root_row() : nullptr) {}
};

}  // namespace amr::script_profile
#endif
