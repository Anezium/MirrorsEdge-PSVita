#pragma once

#include <vector>

namespace amr {
class Vm;
class World;
struct Object;
struct AnimSequence;

void register_me_training_natives(Vm& vm);
void retain_me_training_assets(World& world);
void update_me_training_opponent(World& world);
Object* me_melee_target(World& world, Object* controller, float max_distance);
void tick_me_melee(World& world, Object* pawn);
bool advance_me_training_root(World& world, Object* pawn, Object* node,
                              const AnimSequence& sequence, float previous, float current);

enum class MeActionAnim { Playing, Finished, Aborted };
void start_me_action_anim(World& world, Object* action, const std::vector<Object*>& targets);
MeActionAnim update_me_action_anim(World& world, Object* action, bool stop);
}  // namespace amr
