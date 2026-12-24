#pragma once

#include "names.h"

namespace amr {

class Vm;
class World;
struct Object;

// ME_WHITE_FADES_OFF: a death and a respawn in black, a restart from the menu at once and no fade of the game drawn.
extern bool white_fades_off;
// death_flat.flag: the picture of a death without the part that reads the depth of the scene.
extern bool death_flat;

// The fade of TdHUD as the last step on the picture, under the HUD and the menus.
struct MeScreenFade {
    float amount = 0.f;  // 0: nothing to draw, 1: the colour alone
    float color[3]{};
    // The picture that hides a reload of the level scripts. It covers the HUD too.
    bool movie = false;
    // DeathAmount of the effect that darkens the scene before the grade and before this fade. 0: no effect.
    float death = 0.f;

    // FadeInEffect, the material of the PC, on a finished display colour.
    float power() const;
    float gain() const { return 2.5f * amount; }
    void apply(float rgb[3]) const;

    // DeathMaterial on the linear colour of the scene, a = death, x and y from the middle of the screen in widths
    // and heights: min(1, out[0] + a depth / death_reach) (out[1] - out[2] (x^2 + (1.5 y)^2)).
    static constexpr float death_reach = 16777215.f / 8500.f;
    void death_terms(float out[3]) const;
};

// The PC gives its player the chain Startup_INT.FX_PostProcess. The scripts of the HUD look there for the effects
// they show, and show nothing without them. Only the fade and the death of that chain are drawn here.
void me_give_screen_effects(World& w, Vm& vm, Object* local_player);
// DeathAmount of TdHudEffectManager, 0 while the effect does not show.
float me_death_amount(World& w, Object* hud);
// ATdHUD::TickSpecial 0x012679d0, the parts that move the fade and the death.
void me_tick_hud(Vm& vm, Object* hud, float dt);
// 0x01267670: what is under the crosshair, for the aim help of a gun, the focus and the Runner Vision.
void me_look_ahead(World& w, Object* hud);
// ATdDirectionalFlareEmitter::TickSpecial 0x011b3270.
void me_tick_flare(World& w, Object* flare, Object* camera);
MeScreenFade me_screen_fade(World& w);
void me_set_material_scalar(Object* instance, Name parameter, float value);
float me_material_scalar(World& w, Object* instance, const char* parameter);  // 0 when no script has set it
// The TdHudEffect classes, me_hud_effects.cpp: a hit starts one, each tick moves the ones that run. `direction` is where
// the blow or the fall came from, for the effects that have a DirectionName.
void me_start_hud_effect(World& w, Object* effect, float strength, float direction);
void me_step_hud_effect(World& w, Object* effect, float dt);
void me_step_saturation_effect(World& w, Object* effect, float real);
void me_step_hud_effects(World& w, Object* hud, float dt, float real);
// True when each SeqAct_TdFadeEffect ends with the fade of the HUD, and not after its own FadeTime.
bool me_fade_nodes_follow_hud(World& w);
// 01258da0: a node without a player or a HUD does not wait.
bool me_fade_node_ended(World& w, Object* node);
// The fade of a HUD that starts, for a checkpoint that the PC enters through LoadMap.
void me_restart_start_fade(World& w);

}  // namespace amr
