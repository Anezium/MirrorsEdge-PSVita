#include "me_hud.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace amr {
namespace {
enum Label { Pause, Resume, Checkpoint, Restart, Language, Quit, Main, Training, Prologue, Objectives };

const char* default_label(Label id, MeHudLanguage language) {
    const bool fr = language == MeHudLanguage::FRA;
    switch (id) {
        case Pause: return fr ? "JEU EN PAUSE" : "GAME PAUSED";
        case Resume: return fr ? "REPRENDRE" : "RESUME GAME";
        case Checkpoint: return fr ? "DERNIER POINT DE CONTRÔLE" : "LOAD CHECKPOINT";
        case Restart: return fr ? "REDÉMARRER" : "RESTART";
        case Language: return fr ? "LANGUE" : "LANGUAGE";
        case Quit: return fr ? "QUITTER" : "QUIT";
        case Main: return fr ? "HISTOIRE" : "STORY";
        case Training: return fr ? "ENTRAÎNEMENT" : "TRAINING";
        case Prologue: return fr ? "LE FIL" : "THE EDGE";
        case Objectives: return fr ? "OBJECTIFS" : "OBJECTIVES";
    }
    return "";
}

std::string unquote(const std::string& text) {
    if (text.size() < 2 || text.front() != '"' || text.back() != '"') return text;
    return text.substr(1, text.size() - 2);
}

std::string expand(const std::string& text, MeHudLanguage language) {
    std::string out, previous;
    for (size_t i = 0; i < text.size();) {
        if (text.compare(i, 9, "%SixAxis_") == 0) {
            const auto end = text.find('%', i + 1);
            if (end != std::string::npos) { i = end + 1; continue; }
        }
        if (text.compare(i, 21, "<StringAliasBindings:") == 0 || text.compare(i, 16, "<StringAliasMap:") == 0) {
            const auto from = text.find(':', i) + 1, end = text.find('>', from);
            if (end != std::string::npos) {
                auto label = MeHud::button(text.substr(from, end - from), language);
                // PC ships separate keyboard, mouse and stick tags for one gesture.
                if (label != previous) out += label;
                previous = std::move(label);
                i = end + 1;
                continue;
            }
        }
        if (text[i] != ' ') previous.clear();
        if (text.compare(i, 2, "\\n") == 0) { out += '\n'; i += 2; }
        else if (text[i] == ' ' && !out.empty() && out.back() == ' ') ++i;
        else out += text[i++];
    }
    return out;
}
}  // namespace

std::string MeHud::button(const std::string& key, MeHudLanguage language) {
    const bool fr = language == MeHudLanguage::FRA;
    const std::string_view name = key.compare(0, 4, "GBA_") == 0 ? std::string_view(key).substr(4) : key;
    if (name == "Jump" || name == "SpaceBar" || name == "XboxTypeS_LeftShoulder") return "[L]";
    if (name == "Crouch" || name == "LeftShift" || name == "XboxTypeS_LeftTrigger") return "[R]";
    if (name == "Accept" || name == "Use" || name == "E" || name == "XboxTypeS_A")
        return fr ? "[CROIX]" : "[CROSS]";
    if (name == "Cancel" || name == "LookAt" || name == "LeftAlt" || name == "XboxTypeS_B")
        return fr ? "[ROND]" : "[CIRCLE]";
    if (name == "Fire" || name == "LeftMouseButton" || name == "XboxTypeS_RightTrigger")
        return fr ? "[CARRE]" : "[SQUARE]";
    if (name == "SwitchWeapon" || name == "RightMouseButton" || name == "XboxTypeS_Y") return "[TRIANGLE]";
    if (name == "LookBehind" || name == "Q" || name == "XboxTypeS_RightShoulder")
        return fr ? "[DROITE]" : "[RIGHT]";
    if (name == "ReactionTime" || name == "R" || name == "XboxTypeS_X") return fr ? "[GAUCHE]" : "[LEFT]";
    if (name == "InGameMenu" || name == "TAB" || name == "XboxTypeS_Back") return "[SELECT]";
    if (name == "MoveForward" || name == "Backward" || name.substr(0, 6) == "Strafe")
        return fr ? "[STICK G]" : "[L STICK]";
    if (name.substr(0, 4) == "Look" || name.substr(0, 4) == "Turn")
        return fr ? "[STICK D]" : "[R STICK]";
    return "[" + std::string(name) + "]";
}

MeHud::MeHud(const ConfigDb& db, MeHudLanguage language) {
    state_.language = language;
    // Even before a localization database is loaded, both menu catalogs carry
    // the port's built-in strings. `loaded` still means real config sections
    // were copied; options can therefore switch language without ever facing
    // an empty fallback catalog.
    for (int i = 0; i < 2; ++i)
        for (int id = 0; id < int(catalogs_[i].labels.size()); ++id)
            catalogs_[i].labels[id] = default_label(Label(id), MeHudLanguage(i));
    load_catalog(db, language);
}

void MeHud::load_catalog(const ConfigDb& db, MeHudLanguage language) {
    auto& c = catalogs_[int(language)];
    c = {};
    auto label = [&](Label id, const char* section, const char* key, const char* file = "TdGameUI") {
        const auto* s = db.section(file, section);
        const auto* k = s ? s->find(key) : nullptr;
        c.labels[id] = k ? unquote(k->value) : default_label(id, language);
    };
    label(Pause, "TdPause", "GamePausedText");
    label(Resume, "TdPause", "ResumeGameText");
    label(Checkpoint, "TdSPPause", "LoadCheckpointText");
    label(Restart, "TdTutorialPause", "RestartText");
    label(Language, "TpCreateAccount", "FieldName_language");
    label(Quit, "TdPause", "QuitText");
    label(Main, "TdMainMenu", "StoryCaptionText");
    label(Training, "TrainingArea UIDataProvider_TdMaps", "MapName", "TdGame");
    label(Prologue, "SP01a UIDataProvider_TdMaps", "MapName", "TdGame");
    label(Objectives, "TdTrainingChallenges", "TitleText");
    for (size_t i = 0; i < c.challenges.size(); ++i) {
        const auto section = "CHALLENGE" + std::to_string(i + 1) + " UIDataProvider_TdTutorialChallenge";
        if (const auto* s = db.section("TdGame", section))
            if (const auto* title = s->find("FriendlyName")) c.challenges[i] = unquote(title->value);
    }
    if (auto* s = db.section("TdGameUI", "TdTutorialMessages")) c.tutorial = *s;
    if (auto* s = db.section("TdTuContent", "TdTutorialMessage")) c.legacy = *s;
    if (auto* s = db.section("TdTuContent", "TdTutorialFeedbackMessage")) c.feedback = *s;
    if (auto* s = db.section("Subtitles", "Subtitles")) c.captions = *s;
    if (auto* f = db.localization_file("A_VO_SP00")) c.voices = *f;
    c.loaded = true;
    if (state_.language == language) {
        refresh_prompt();
        refresh_subtitles();
        refresh_menu();
    }
}

void MeHud::set_progress(const std::string& objective, const std::string& checkpoint) {
    state_.objective = objective;
    state_.checkpoint = checkpoint;
}

bool MeHud::refresh_prompt() {
    const auto& c = catalog();
    for (auto* section : {&c.tutorial, &c.legacy, &c.feedback}) {
        if (const auto* key = section->find(prompt_key_)) {
            state_.prompt = expand(unquote(key->value), state_.language);
            return true;
        }
    }
    clear_prompt();
    return false;
}

bool MeHud::prompt(const std::string& key, uint32_t duration_ms) {
    prompt_key_ = key;
    state_.prompt_ms = duration_ms;
    return refresh_prompt();
}

void MeHud::clear_prompt() {
    prompt_key_.clear();
    state_.prompt.clear();
    state_.prompt_ms = 0;
}

bool MeHud::voice(const std::string& wave, uint32_t duration_ms) {
    stop_subtitles();
    subtitle_key_ = wave;
    duration_ = duration_ms;
    caption_ = false;
    return refresh_subtitles();
}

bool MeHud::caption(const std::string& key, uint32_t duration_ms) {
    stop_subtitles();
    subtitle_key_ = key;
    duration_ = duration_ms;
    caption_ = true;
    return refresh_subtitles();
}

bool MeHud::refresh_subtitles() {
    cues_.clear();
    if (profile_ && !profile_->subtitles_enabled) {
        stop_subtitles();
        return false;
    }
    if (caption_) {
        if (const auto* key = catalog().captions.find(subtitle_key_))
            cues_.push_back({0, unquote(key->value)});
    } else if (const auto* wave = catalog().voices.section(subtitle_key_ + " SoundNodeWave")) {
        for (const auto& k : wave->keys) {
            float seconds = 0;
            if (k.key.compare(0, 10, "Subtitles[") != 0 || !k.read_float(&seconds, "Time") ||
                !std::isfinite(seconds) || seconds < 0 || seconds * 1000.0 >= duration_) continue;
            const auto pos = k.value.find("Text=\"");
            if (pos == std::string::npos) continue;
            std::string line;
            size_t i = pos + 6;
            for (; i < k.value.size() && k.value[i] != '"'; ++i) {
                if (k.value[i] == '\\' && i + 1 < k.value.size()) {
                    ++i;
                    line += k.value[i] == 'n' ? '\n' : k.value[i];
                } else line += k.value[i];
            }
            if (i == k.value.size()) continue;
            if (line.find_first_not_of(" \t") == std::string::npos) line.clear();
            cues_.push_back({uint32_t(std::llround(seconds * 1000.0)), std::move(line)});
        }
        std::stable_sort(cues_.begin(), cues_.end(), [](const Cue& a, const Cue& b) { return a.at < b.at; });
    }
    if (!duration_ || cues_.empty()) { stop_subtitles(); return false; }
    select_cue();
    return true;
}

void MeHud::select_cue() {
    state_.subtitle.clear();
    uint32_t end = duration_;
    for (const auto& cue : cues_) {
        if (cue.at > position_) { end = cue.at; break; }
        state_.subtitle = cue.text;
    }
    state_.subtitle_ms = end - position_;
}

void MeHud::stop_subtitles() {
    cues_.clear();
    subtitle_key_.clear();
    state_.subtitle.clear();
    position_ = duration_ = state_.subtitle_ms = 0;
}

void MeHud::tick(uint32_t elapsed_ms) {
    if (state_.save_toast_ms) {
        if (elapsed_ms >= state_.save_toast_ms) state_.save_toast_ms = 0;
        else state_.save_toast_ms -= elapsed_ms;
    }
    if (state_.menu != MeHudMenu::None) return;
    if (state_.prompt_ms) {
        if (elapsed_ms >= state_.prompt_ms) clear_prompt();
        else state_.prompt_ms -= elapsed_ms;
    }
    if (!duration_) return;
    if (elapsed_ms >= duration_ - position_) { stop_subtitles(); return; }
    position_ += elapsed_ms;
    if (elapsed_ms >= state_.subtitle_ms) select_cue();
    else state_.subtitle_ms -= elapsed_ms;
}

void MeHud::refresh_menu() {
    const auto& labels = catalog().labels;
    const bool fr = state_.language == MeHudLanguage::FRA;
    state_.items.clear();
    state_.title.clear();
    menu_actions_.clear();
    auto add = [&](const std::string& item, MeHudAction action) {
        state_.items.push_back(item);
        menu_actions_.push_back(action);
    };
    if (state_.menu == MeHudMenu::Pause) {
        state_.title = labels[Pause];
        if (!profile_) {
            state_.items = {labels[Resume], labels[Checkpoint], labels[Restart],
                            labels[Language] + (fr ? " : FRA" : " : INT"),
                            labels[Quit]};
            if (resume_only_) state_.items.resize(checkpoint_available_ ? 2 : 1);
            return;
        }
        add(labels[Resume], MeHudAction::Resume);
        if (!resume_only_ || checkpoint_available_) add(labels[Checkpoint], MeHudAction::LastCheckpoint);
        if (!resume_only_) add(labels[Restart], MeHudAction::Restart);
        add("Options", MeHudAction::Options);
        if (!resume_only_) add(labels[Quit], MeHudAction::QuitToMenu);
    } else if (state_.menu == MeHudMenu::Objectives) {
        state_.title = labels[Objectives];
        for (const auto& title : catalog().challenges)
            if (!title.empty()) state_.items.push_back(title);
        state_.items.push_back("[SELECT] " + labels[Resume]);
        state_.selection = int(state_.items.size()) - 1;
    } else if (state_.menu == MeHudMenu::Main) {
        if (!profile_) {
            state_.title = labels[Main];
            state_.items = {"SP00  " + labels[Training]};
            if (sp01_) state_.items.push_back("SP01  " + labels[Prologue]);
            return;
        }
        state_.title = "MIRROR'S EDGE";
        add(fr ? "Continuer" : "Continue", MeHudAction::Continue);
        std::string sp00 = fr ? "SP00 - Entraînement" : "SP00 - Training";
        if (profile_->sp00_completed) sp00 += " [OK]";
        add(sp00, MeHudAction::StartSP00);
        if (sp01_) add("SP01 - Prologue", MeHudAction::StartSP01);
        add("Options", MeHudAction::Options);
    } else if (state_.menu == MeHudMenu::Options) {
        state_.title = "OPTIONS";
        if (!profile_) return;
        const bool quality = profile_->perf_mode == MePerfMode::Quality30;
        add((fr ? "Mode graphique : " : "Graphics mode : ") +
            std::string(quality ? (fr ? "Qualité (30 FPS)" : "Quality (30 FPS)")
                                : "Performance (60 FPS)"),
            MeHudAction::PerformanceMode);
        add((fr ? "Langue : " : "Language : ") +
            std::string(fr ? "Français (FRA)" : "English (INT)"), MeHudAction::Language);
        add((fr ? "Sensibilité : " : "Sensitivity : ") +
            std::to_string(int(std::lround(profile_->look_sensitivity * 100.0f))) + "%",
            MeHudAction::OptionChanged);
        add((fr ? "Axe Y inversé : " : "Invert Y axis : ") +
            std::string(profile_->invert_y ? (fr ? "Oui" : "On") : (fr ? "Non" : "Off")),
            MeHudAction::OptionChanged);
        add((fr ? "Sous-titres : " : "Subtitles : ") +
            std::string(profile_->subtitles_enabled ? (fr ? "Oui" : "On") : (fr ? "Non" : "Off")),
            MeHudAction::OptionChanged);
        add((fr ? "Réticule : " : "Reticle : ") +
            std::string(profile_->reticle == MeReticle::Dot ? (fr ? "Point" : "Dot") : (fr ? "Aucun" : "Off")),
            MeHudAction::OptionChanged);
        add((fr ? "Volume audio : " : "Audio volume : ") +
            std::to_string(profile_->audio_volume) + "%", MeHudAction::OptionChanged);
    }
}

void MeHud::enter_game() {
    clear_prompt();
    stop_subtitles();
    set_progress({}, {});
    state_.menu = MeHudMenu::None;
    state_.selection = 0;
    refresh_menu();
}

void MeHud::main_menu(bool sp01_available) {
    enter_game();
    sp01_ = sp01_available;
    state_.menu = MeHudMenu::Main;
    refresh_menu();
}

void MeHud::bind_profile(MeProfile* profile, std::string save_dir) {
    profile_ = profile;
    save_dir_ = std::move(save_dir);
    save_error_.clear();
    if (!profile_ && state_.menu == MeHudMenu::Options) state_.menu = options_return_;
    apply_profile_identity();
    refresh_menu();
}

void MeHud::apply_profile_identity() {
    if (!profile_) return;
    state_.language = profile_->language;
    state_.reticle = profile_->reticle == MeReticle::Dot ? MeHudState::Reticle::Dot
                                                         : MeHudState::Reticle::Off;
    refresh_prompt();
    refresh_subtitles();
}

void MeHud::notify_saved(uint32_t duration_ms) {
    state_.save_toast_ms = duration_ms;
}

void MeHud::enter_options() {
    options_return_ = state_.menu == MeHudMenu::Pause ? MeHudMenu::Pause : MeHudMenu::Main;
    state_.menu = MeHudMenu::Options;
    state_.selection = 0;
    refresh_menu();
}

void MeHud::leave_options() {
    state_.menu = options_return_;
    state_.selection = 0;
    refresh_menu();
}

bool MeHud::persist_options() {
    if (!profile_) return false;
    if (save_dir_.empty()) return true;
    std::string error;
    if (!save_me_profile(save_dir_, *profile_, error)) {
        save_error_ = error;
        return false;
    }
    save_error_.clear();
    notify_saved(900);
    return true;
}

MeHudAction MeHud::edit_option(int row, bool increase) {
    using Action = MeHudAction;
    if (!profile_) return Action::None;
    Action action = Action::OptionChanged;
    switch (row) {
        case 0:
            profile_->perf_mode = profile_->perf_mode == MePerfMode::Performance60
                ? MePerfMode::Quality30 : MePerfMode::Performance60;
            action = Action::PerformanceMode;
            break;
        case 1:
            profile_->language = profile_->language == MeHudLanguage::FRA ? MeHudLanguage::INT
                                                                          : MeHudLanguage::FRA;
            state_.language = profile_->language;
            refresh_prompt();
            refresh_subtitles();
            action = Action::Language;
            break;
        case 2: {
            const int before = int(std::lround(profile_->look_sensitivity * 10.0f));
            int tenths = before + (increase ? 1 : -1);
            tenths = std::max(5, std::min(20, tenths));
            if (tenths == before) return Action::None;
            profile_->look_sensitivity = tenths / 10.0f;
            break;
        }
        case 3:
            profile_->invert_y = !profile_->invert_y;
            break;
        case 4:
            profile_->subtitles_enabled = !profile_->subtitles_enabled;
            if (!profile_->subtitles_enabled) stop_subtitles();
            break;
        case 5:
            profile_->reticle = profile_->reticle == MeReticle::Dot ? MeReticle::Off : MeReticle::Dot;
            state_.reticle = profile_->reticle == MeReticle::Dot ? MeHudState::Reticle::Dot
                                                                 : MeHudState::Reticle::Off;
            break;
        case 6: {
            int volume = profile_->audio_volume + (increase ? 10 : -10);
            volume = std::max(0, std::min(100, volume));
            if (volume == profile_->audio_volume) return Action::None;
            profile_->audio_volume = uint8_t(volume);
            break;
        }
        default:
            return Action::None;
    }
    persist_options();
    refresh_menu();
    return action;
}

MeHudAction MeHud::press(MeHudKey key) {
    using Key = MeHudKey;
    using Action = MeHudAction;
    if (state_.menu == MeHudMenu::None) {
        if (key == Key::Select) {
            state_.menu = MeHudMenu::Objectives;
            refresh_menu();
            return Action::Objectives;
        }
        if (key != Key::Start) return Action::None;
        state_.menu = MeHudMenu::Pause;
        state_.selection = 0;
        refresh_menu();
        return Action::Pause;
    }
    const int count = int(state_.items.size());
    int& row = state_.selection;
    if (state_.menu == MeHudMenu::Objectives) {
        if (key != Key::Select && key != Key::Circle && key != Key::Start && key != Key::Cross)
            return Action::None;
        state_.menu = MeHudMenu::None;
        row = 0;
        refresh_menu();
        return Action::Resume;
    }
    if (!count) return Action::None;
    if (key == Key::Up || key == Key::Down) row = (row + (key == Key::Up ? count - 1 : 1)) % count;
    if (profile_ && state_.menu == MeHudMenu::Options) {
        if (key == Key::Circle || key == Key::Start) {
            leave_options();
            return Action::None;
        }
        if (key == Key::Left || key == Key::Right || key == Key::Cross)
            return edit_option(row, key != Key::Left);
        return Action::None;
    }
    if (profile_ && state_.menu == MeHudMenu::Main) {
        if (key != Key::Cross || row >= int(menu_actions_.size())) return Action::None;
        const auto action = menu_actions_[row];
        if (action == Action::Options) enter_options();
        return action;
    }
    if (profile_ && state_.menu == MeHudMenu::Pause) {
        if (key == Key::Circle || key == Key::Start) {
            state_.menu = MeHudMenu::None;
            row = 0;
            refresh_menu();
            return Action::Resume;
        }
        if (key != Key::Cross || row >= int(menu_actions_.size())) return Action::None;
        const auto action = menu_actions_[row];
        if (action == Action::Resume) {
            state_.menu = MeHudMenu::None;
            row = 0;
            refresh_menu();
        } else if (action == Action::Options) {
            enter_options();
        }
        return action;
    }
    if (state_.menu == MeHudMenu::Main) {
        if (key == Key::Cross) return row ? Action::StartSP01 : Action::StartSP00;
        return Action::None;
    }
    if (key == Key::Circle || key == Key::Start || (key == Key::Cross && row == 0)) {
        state_.menu = MeHudMenu::None;
        row = 0;
        refresh_menu();
        return Action::Resume;
    }
    if (row == 3 && (key == Key::Left || key == Key::Right || key == Key::Cross)) {
        const auto next = state_.language == MeHudLanguage::FRA ? MeHudLanguage::INT : MeHudLanguage::FRA;
        if (!catalogs_[int(next)].loaded) return Action::None;
        state_.language = next;
        refresh_prompt();
        refresh_subtitles();
        refresh_menu();
        return Action::Language;
    }
    if (key == Key::Cross) {
        if (row == 1) return Action::LastCheckpoint;
        if (row == 2) return Action::Restart;
        if (row == 4) return Action::QuitToMenu;
    }
    return Action::None;
}

namespace {
// A five-column face with two spare rows above the cap height and one
// below. Decode first, so neither wrapping nor centring splits UTF-8 bytes.
std::u32string letters(const std::string& utf8) {
    std::u32string out;
    for (size_t i = 0; i < utf8.size();) {
        const uint8_t lead = utf8[i++];
        int n = lead < 128 ? 0 : lead < 194 || lead > 244 ? -1 : lead < 224 ? 1 : lead < 240 ? 2 : 3;
        char32_t c = n > 0 ? lead & (63 >> n) : lead;
        while (n > 0 && i < utf8.size() && (utf8[i] & 0xc0) == 0x80) {
            c = c * 64 + (utf8[i++] & 63);
            --n;
        }
        if (n != 0) c = '?';
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c >= 0xe0 && c <= 0xfe && c != 0xf7) c -= 32;
        if (c == 0xa0 || c == 0x202f || c == '\t') c = ' ';
        if (c == 0x2019 || c == 0x2018) c = '\'';
        if (c == 0x2013 || c == 0x2014) c = '-';
        if (c == 0x153 || c == 0x152) out += U"OE";
        else if (c == 0x2026) out += U"...";
        else if (c != '\r') out += c;
    }
    return out;
}

using Glyph = std::array<uint8_t, 10>;
Glyph glyph(char32_t c) {
    static constexpr uint8_t alphabet[][7] = {
        {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, {15,16,16,16,16,16,15},
        {30,17,17,17,17,17,30}, {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
        {15,16,16,19,17,17,15}, {17,17,17,31,17,17,17}, {14,4,4,4,4,4,14},
        {7,2,2,2,2,18,12}, {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17}, {17,25,25,21,19,19,17}, {14,17,17,17,17,17,14},
        {30,17,17,30,16,16,16}, {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4}, {17,17,17,17,17,17,14},
        {17,17,17,17,17,10,4}, {17,17,17,21,21,27,17}, {17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31}
    };
    static constexpr uint8_t digits[][7] = {
        {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31},
        {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14}
    };
    Glyph g{};
    if (c == 0xc7) { c = 'C'; g[9] = 8; }
    for (auto base : {0xc0, 0xc8, 0xcc, 0xd2, 0xd9}) {
        if (int(c) < base || int(c) > base + 3) continue;
        const int accent = int(c) - base;
        c = base == 0xc0 ? 'A' : base == 0xc8 ? 'E' : base == 0xcc ? 'I' : base == 0xd2 ? 'O' : 'U';
        g[0] = accent == 0 ? 8 : accent == 1 ? 2 : accent == 2 ? 4 : 10;
        g[1] = accent == 2 ? 10 : accent == 3 ? 0 : 4;
        break;
    }
    if (c == 0xc4 || c == 0xd6 || c == 0xff) {
        c = c == 0xc4 ? 'A' : c == 0xd6 ? 'O' : 'Y';
        g[0] = 10;
    }
    if (c >= 'A' && c <= 'Z') std::copy_n(alphabet[c-'A'], 7, g.begin()+2);
    else if (c >= '0' && c <= '9') std::copy_n(digits[c-'0'], 7, g.begin()+2);
    else switch (c) {
        case ' ': break;
        case '[': return {0,0,14,8,8,8,8,8,14};
        case ']': return {0,0,14,2,2,2,2,2,14};
        case '(': return {0,0,2,4,8,8,8,4,2};
        case ')': return {0,0,8,4,2,2,2,4,8};
        case '\'': return {0,0,4,4,8};
        case '"': case 0xab: case 0xbb: return {0,0,10,10};
        case '/': return {0,0,1,1,2,4,8,16,16};
        case '-': g[5] = 14; break;
        case '+': return {0,0,0,4,4,31,4,4};
        case '!': return {0,0,4,4,4,4,4,0,4};
        case '.': g[8] = 4; break;
        case ',': g[8] = 4; g[9] = 8; break;
        case ':': case ';': g[4] = g[7] = 4; g[8] = c == ';' ? 8 : 0; break;
        case '%': return {0,0,25,25,2,4,8,19,19};
        default: return {0,0,14,17,1,2,4,0,4};
    }
    return g;
}
}  // namespace

void MeHud::draw(std::vector<MeHudRect>& out) const {
    out.clear();
    constexpr uint32_t white = 0xffffffff, legacy_red = 0xe32132ff, ink = 0x081623e0;
    constexpr uint32_t runner_red = 0xd91e2aff, charcoal = 0x20242aff, paper = 0xf7f7f2f4;
    auto rect = [&](int x, int y, int w, int h, uint32_t rgba) {
        out.push_back({int16_t(x), int16_t(y), int16_t(w), int16_t(h), rgba});
    };
    auto line = [&](std::u32string_view text, int x, int y, int scale, uint32_t color = 0xffffffff) {
        for (char32_t c : text) {
            if (x + scale * 5 > 944) break;
            const auto rows = glyph(c);
            for (int j = 0; j < 10; ++j) {
                for (int i = 0; i < 5;) {
                    if (!(rows[j] & (16 >> i))) { ++i; continue; }
                    const int start = i++;
                    while (i < 5 && (rows[j] & (16 >> i))) ++i;
                    rect(x + start*scale, y + j*scale, (i-start)*scale, scale, color);
                }
            }
            x += 6 * scale;
        }
    };
    auto toast = [&] {
        if (!state_.save_toast_ms) return;
        const bool fr = state_.language == MeHudLanguage::FRA;
        const auto text = letters(fr ? "SAUVEGARDE..." : "SAVING...");
        const int width = int(text.size()) * 12 + 28;
        const int x = 960 - 24 - width;
        rect(x, 16, width, 34, ink);
        rect(x, 16, 4, 34, runner_red);
        line(text, x + 14, 22, 2);
    };

    if (profile_ && state_.menu == MeHudMenu::Main) {
        const bool fr = state_.language == MeHudLanguage::FRA;
        rect(0, 0, 960, 544, 0x06111dd8);
        rect(66, 74, 848, 416, 0x00000038);
        rect(56, 64, 848, 416, paper);
        rect(56, 64, 848, 10, runner_red);
        rect(56, 64, 10, 416, runner_red);
        line(letters(state_.title), 96, 94, 4, charcoal);
        line(letters(fr ? "COURSE LIBRE" : "RUNNER NETWORK"), 98, 146, 1, runner_red);
        int y = 194;
        for (int i = 0; i < int(state_.items.size()); ++i, y += 62) {
            const bool selected = state_.selection == i;
            if (selected) {
                rect(88, y - 8, 756, 50, runner_red);
                rect(88, y - 8, 8, 50, charcoal);
            } else {
                rect(88, y - 8, 756, 50, 0xffffff70);
                rect(88, y - 8, 8, 50, runner_red);
            }
            line(letters(state_.items[i]), 112, y + 6, 2, selected ? white : charcoal);
        }
        if (profile_->sp00_completed) {
            line(letters((fr ? "SP00 TERMINE  MEILLEUR DEFI " : "SP00 COMPLETE  BEST CHALLENGE ") +
                         std::to_string(profile_->sp00_best_challenge)), 96, 448, 1, runner_red);
        }
        if (!profile_->last_checkpoint_name.empty()) {
            line(letters((fr ? "POINT DE CONTROLE " : "CHECKPOINT ") + profile_->last_checkpoint_name),
                 96, 464, 1, charcoal);
        } else {
            line(letters(fr ? "SELECTIONNER UN CHAPITRE" : "SELECT A CHAPTER"), 96, 464, 1, charcoal);
        }
        toast();
        return;
    }

    if (state_.menu == MeHudMenu::Options) {
        const bool fr = state_.language == MeHudLanguage::FRA;
        rect(0, 0, 960, 544, 0x061525ab);
        rect(56, 58, 620, 452, ink);
        rect(56, 58, 8, 66, runner_red);
        line(letters(state_.title), 88, 74, 3);
        int y = 132;
        for (int i = 0; i < int(state_.items.size()); ++i, y += 42) {
            if (state_.selection == i) rect(72, y, 552, 34, runner_red);
            line(letters(state_.items[i]), 88, y + 7, 2);
        }
        line(letters(fr ? "[GAUCHE]/[DROITE] MODIFIER  [ROND] RETOUR"
                        : "[LEFT]/[RIGHT] CHANGE  [CIRCLE] BACK"), 88, 480, 1);
        toast();
        return;
    }

    if (state_.menu != MeHudMenu::None) {
        rect(0, 0, 960, 544, 0x061525ab);
        rect(56, 88, 566, 356, ink);
        rect(56, 88, 8, 68, legacy_red);
        line(letters(state_.title), 88, 104, 3);
        int y = 170;
        for (int i = 0; i < int(state_.items.size()); ++i, y += 50) {
            if (state_.selection == i) rect(72, y, 534, 42, legacy_red);
            line(letters(state_.items[i]), 88, y+10, 2);
        }
        toast();
        return;
    }
    auto panel = [&](const std::string& text, int top, bool bottom) {
        if (text.empty()) return;
        const auto buffer = letters(text);
        std::u32string_view rest(buffer);
        std::array<std::u32string_view, 5> lines;
        int count = 0, width = 0;
        while (!rest.empty() && count < int(lines.size())) {
            size_t n = std::min<size_t>(rest.size(), 68);
            const auto newline = rest.find('\n');
            if (newline <= n) n = newline;
            else if (n < rest.size()) {
                const auto space = rest.rfind(' ', n);
                if (space != rest.npos && space) n = space;
            }
            lines[count++] = rest.substr(0, n);
            width = std::max(width, int(n)*12);
            rest.remove_prefix(n);
            while (!rest.empty() && (rest[0] == '\n' || rest[0] == ' ')) rest.remove_prefix(1);
        }
        const int height = count*24 + 16;
        if (bottom) top -= height;
        rect(464-width/2, top, width+32, height, ink);
        if (!bottom) rect(464-width/2, top, 4, height, legacy_red);
        for (int i = 0; i < count; ++i)
            line(lines[i], 480-int(lines[i].size())*6, top+8+24*i, 2);
    };
    if (!state_.objective.empty() || !state_.checkpoint.empty()) {
        rect(24, 16, 912, 34, ink);
        line(letters(state_.checkpoint + "  " + state_.objective), 36, 22, 2);
    }
    panel(state_.prompt, 68, false);
    panel(state_.subtitle, 516, true);
    if (state_.reticle == MeHudState::Reticle::Dot) {
        rect(477, 269, 6, 6, ink);
        rect(478, 270, 4, 4, white);
    }
    toast();
}

}  // namespace amr
