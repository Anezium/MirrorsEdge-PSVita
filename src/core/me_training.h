#pragma once

namespace amr {
class Vm;
class World;
struct Object;
struct AnimSequence;

void register_me_training_natives(Vm& vm);
void retain_me_training_assets(World& world);
void update_me_training_opponent(World& world);
void tick_me_melee(World& world, Object* pawn, Object* move);
bool advance_me_training_root(World& world, Object* pawn, Object* node,
                              const AnimSequence& sequence, float previous, float current);

enum class MeTrainingAnim { Playing, Finished, Aborted };
void start_me_training_anim(World& world, Object* action, Object* pawn);
MeTrainingAnim update_me_training_anim(World& world, Object* action, bool stop);
}  // namespace amr
