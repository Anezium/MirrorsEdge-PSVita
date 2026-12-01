#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace amr {
class World;
struct Object;
struct Vec3;

namespace sphinx {
struct SubconditionEvent;
class WorldService {
public:
    WorldService(World& world, Object* actor);
    ~WorldService();
    void begin_actor(Object* pawn);
    void init_handle(Object* handle);
    void add_handle(Object* handle);
    void activate_level(Object* level);
    void possession(Object* pawn);
    void configure(Object* pawn, Object* action);
    void queue_subcondition(Object* pawn, SubconditionEvent event);
    bool queue_damage(Object* pawn, Object* instigator, int32_t amount,
                      const Vec3& hit, const Vec3& momentum, Object* damage_class);
    void set_team_shuffle(Object* team, bool enabled);
    void animation_ended(Object* pawn, Object* node);
    bool active() const;
    void destroy_actor(Object* actor);
    void remove_level(const std::unordered_set<Object*>& removed);
    void forget_packages(const std::unordered_set<Object*>& removed);
    bool profile_pawn_tick(Object* pawn, float dt);
    void tick(float dt);
    std::string report() const;
    const std::string& failure() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace sphinx
}  // namespace amr
