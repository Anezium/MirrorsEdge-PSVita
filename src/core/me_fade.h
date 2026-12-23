#pragma once

namespace amr {

class Vm;
class World;
struct Object;

// ME_WHITE_FADES_OFF: a respawn from black, a restart from the menu at once and no fade of the game drawn.
extern bool white_fades_off;

// The fade of TdHUD as the last step on the picture, under the HUD and the menus.
struct MeScreenFade {
    float amount = 0.f;  // 0: nothing to draw, 1: the colour alone
    float color[3]{};
    // The picture that hides a reload of the level scripts. It covers the HUD too.
    bool movie = false;

    // FadeInEffect, the material of the PC, on a finished display colour.
    float power() const;
    float gain() const { return 2.5f * amount; }
    void apply(float rgb[3]) const;
};

// The PC gives its player the chain Startup_INT.FX_PostProcess. TdHUD looks there for the effect
// it fades with, and fades nothing without it. The other effects of that chain are not drawn here.
void me_give_fade_effect(World& w, Vm& vm, Object* local_player);
// ATdHUD::TickSpecial 0x012679d0, the part that moves the fade.
void me_tick_hud(Vm& vm, Object* hud, float dt);
MeScreenFade me_screen_fade(World& w);
// True when a SeqAct_TdFadeEffect ends with the fade of the HUD, and not after its own FadeTime.
bool me_fade_node_follows_hud(World& w, Object* node);
// The fade of a HUD that starts, for a checkpoint that the PC enters through LoadMap.
void me_restart_start_fade(World& w);

}  // namespace amr
