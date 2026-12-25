// The light of people and of the things that they carry, as UE3's DynamicLightEnvironmentComponent makes it: the lights of
// the loaded levels summed at one point, about three times a second, with a blend in between.
// docs/engine/rule-character-light.md
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "ue_math.h"
#include "vm.h"

namespace amr {
class World;
class CollisionWorld;

// Second order spherical harmonics of a light, one set per colour. `value(n)` is what a white wall that faces `n` gets:
// a lamp of strength I in direction d gives I/4 + I/2 (n.d) + ..., the smooth form of I max(0, n.d).
struct LightSphere {
    float c[3][9]{};

    void lamp(const Vec3& towards, const float color[3], float gain = 1);
    void sky(const float upper[3], const float lower[3]);
    // The light that the floor and the walls throw back: the opposite sides, `share` of it, with twice the colour.
    void bounce(float share);
    void add(const LightSphere& other);
    void towards(const LightSphere& other, float alpha);  // other when alpha is 1
    void value(const Vec3& n, float out[3]) const;
    // Taken apart as the PC does: one lamp in the main direction, and the rest.
    struct Lamp { Vec3 towards{0, 0, 1}; float color[3]{}; };
    Lamp main_lamp(LightSphere* rest) const;
};

// What the program of the characters shows: ambient + lamp * max(floor, n.direction).
struct CharacterShade {
    float ambient[3]{1, 1, 1}, lamp[3]{};
    Vec3 direction{0, 0, 1};
    float floor = 0;  // -1: the lamp goes on around the body, in a straight line
};
// The lamp of the PC, and the rest of the light without its direction.
CharacterShade character_shade(const LightSphere& light);

class CharacterLights {
public:
    struct Light {
        enum class Kind : uint8_t { Point, Spot, Directional, Sky } kind = Kind::Point;
        bool dynamic = false;  // rides or was made in the game: read again in every tick
        bool changes = false;  // not bStatic: a scene may fade it or change its radius while it stands
        bool shadows = false;
        Object* actor = nullptr;
        Object* component = nullptr;
        uint32_t channels = 0;
        Vec3 at{}, direction{};  // the way the light travels
        float radius = 0, falloff = 2, inner = 1, outer = 0;  // cosines
    };
    // The light environment of one actor.
    struct Settings {
        uint32_t channels = 0;
        float interval = .3f, bounce = 0;
    };
    // One light of the last sum, for reports of the host.
    struct Part { const Light* light; Vec3 towards; float color[3], lower[3]; };

    void actor_listed(World& w, Object* actor);
    void actor_unlisted(const Object* actor);
    void remove(const ObjectSet& removed);
    void reset();

    // The light at `at` of the actor `key` now. Call it once a tick for everybody in the picture.
    const LightSphere& sample(World& w, const Object* key, const Vec3& at, const Settings& settings, double now);
    static Settings settings(World& w, Object* mesh);
    // Everybody not asked for since `since` is forgotten: he starts without a blend.
    void forget(double since);

    // The sum at one point, with nothing kept.
    LightSphere sum(World& w, const Object* source, const Vec3& at, const Settings& settings, bool dynamic,
                    std::vector<Part>* parts = nullptr);

    const std::vector<Light>& lights() const { return lights_; }
    struct Counts { uint64_t sums = 0, rays = 0, near = 0; } counts;

private:
    struct State {
        const Object* key;
        LightSphere current, next, shown;
        double last = 0, before = 0;
        float interval = 0;
        uint32_t draws = 0;
    };
    struct Fields;  // of one class of light components
    const Fields& fields(World& w, const Class* cls);
    void place(World& w, Light& light);
    void reach(World& w, Light& light);
    void scan(World& w);
    bool ready_ = false;
    std::vector<Light> lights_;
    std::vector<State> states_;
    std::vector<Fields> fields_;

public:
    CharacterLights();
    ~CharacterLights();
};

}  // namespace amr
