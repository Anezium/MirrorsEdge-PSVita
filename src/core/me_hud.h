#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "config.h"
#include "me_save.h"

namespace amr {

enum class MeHudMenu { None, Pause, Main, Objectives, Options };
enum class MeHudKey { Up, Down, Left, Right, Cross, Circle, Start, Select };
enum class MeHudAction {
    None, Pause, Resume, LastCheckpoint, Restart, Language, QuitToMenu, StartSP00, StartSP01, Objectives,
    Continue, Options, PerformanceMode, OptionChanged
};

struct MeHudState {
    enum class Reticle { Off, Dot };
    Reticle reticle = Reticle::Dot;
    MeHudLanguage language = MeHudLanguage::INT;
    MeHudMenu menu = MeHudMenu::None;
    int selection = 0;
    std::string title, prompt, subtitle, objective, checkpoint;
    std::vector<std::string> items;
    uint32_t prompt_ms = 0, subtitle_ms = 0;
    uint32_t save_toast_ms = 0;
};

// Solid spans in a 960x544 top-left canvas, straight 0xRRGGBBAA in painter's
// order. The same list can feed a software overlay or a GXM quad batch.
struct MeHudRect {
    int16_t x, y, w, h;
    uint32_t rgba;
};

class MeHud {
public:
    // Copy just the HUD sections. No references to the runtime or its VM.
    MeHud(const ConfigDb& db, MeHudLanguage language);
    void load_catalog(const ConfigDb& db, MeHudLanguage language);
    const MeHudState& state() const { return state_; }
    void set_reticle(MeHudState::Reticle mode) { state_.reticle = mode; }
    void set_progress(const std::string& objective, const std::string& checkpoint);
    // TdTutorialMessages key or TdTuContent MCDesc[n]. Zero holds until cleared.
    bool prompt(const std::string& key, uint32_t duration_ms = 0);
    void clear_prompt();
    // SoundNodeWave export name (without class) or Subtitles.SceneXX[n].
    // Cue times are offsets; the caller supplies the end of the sound/line.
    bool voice(const std::string& wave, uint32_t duration_ms);
    bool caption(const std::string& key, uint32_t duration_ms);
    void stop_subtitles();
    void tick(uint32_t elapsed_ms);
    void main_menu(bool sp01_available);
    void enter_game();
    void set_resume_only(bool value) { resume_only_ = value; refresh_menu(); }
    void set_checkpoint_available(bool value) { checkpoint_available_ = value; refresh_menu(); }
    MeHudAction press(MeHudKey pressed_edge);
    void draw(std::vector<MeHudRect>& out) const;
    static std::string button(const std::string& action_or_key, MeHudLanguage language);

    // Optional persistent-profile UX. Binding is non-owning and deliberately
    // opt-in: an unbound HUD keeps the exact legacy menu shape used by the
    // original runtime tests. With a directory, option edits are written
    // through me_save.cpp immediately and notify_saved() confirms success.
    void bind_profile(MeProfile* profile, std::string save_dir = {});
    MeProfile* profile() { return profile_; }
    const MeProfile* profile() const { return profile_; }
    const std::string& save_dir() const { return save_dir_; }
    const std::string& save_error() const { return save_error_; }
    void notify_saved(uint32_t duration_ms);

private:
    struct Catalog {
        std::array<std::string, 10> labels;
        std::array<std::string, 4> challenges;
        ConfigSection tutorial, legacy, feedback, captions;
        ConfigFile voices;
        bool loaded = false;
    };
    struct Cue { uint32_t at; std::string text; };
    MeHudState state_;
    Catalog catalogs_[2];
    std::string prompt_key_, subtitle_key_;
    bool sp01_ = false, caption_ = false;
    bool resume_only_ = false;
    bool checkpoint_available_ = false;
    std::vector<Cue> cues_;
    uint32_t position_ = 0, duration_ = 0;
    MeProfile* profile_ = nullptr;
    std::string save_dir_, save_error_;
    MeHudMenu options_return_ = MeHudMenu::Main;
    std::vector<MeHudAction> menu_actions_;
    const Catalog& catalog() const { return catalogs_[int(state_.language)]; }
    void refresh_menu();
    bool refresh_prompt();
    bool refresh_subtitles();
    void select_cue();
    void apply_profile_identity();
    void enter_options();
    void leave_options();
    MeHudAction edit_option(int row, bool increase);
    bool persist_options();
};

}  // namespace amr
