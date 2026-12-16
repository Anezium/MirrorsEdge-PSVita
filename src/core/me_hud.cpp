#include "me_hud.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace amr {
namespace {
enum Label { Pause, Resume, Checkpoint, Restart, Language, Quit, Main, Training, Prologue, Objectives };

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
    load_catalog(db, language);
}

void MeHud::load_catalog(const ConfigDb& db, MeHudLanguage language) {
    auto& c = catalogs_[int(language)];
    c = {};
    auto label = [&](Label id, const char* section, const char* key, const char* file = "TdGameUI") {
        const auto* s = db.section(file, section);
        const auto* k = s ? s->find(key) : nullptr;
        c.labels[id] = k ? unquote(k->value) : key;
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
    state_.items.clear();
    state_.title.clear();
    if (state_.menu == MeHudMenu::Pause) {
        state_.title = labels[Pause];
        state_.items = {labels[Resume], labels[Checkpoint], labels[Restart],
                        labels[Language] + (state_.language == MeHudLanguage::FRA ? " : FRA" : " : INT"),
                        labels[Quit]};
        if (resume_only_) state_.items.resize(checkpoint_available_ ? 2 : 1);
    } else if (state_.menu == MeHudMenu::Objectives) {
        state_.title = labels[Objectives];
        for (const auto& title : catalog().challenges)
            if (!title.empty()) state_.items.push_back(title);
        state_.items.push_back("[SELECT] " + labels[Resume]);
        state_.selection = int(state_.items.size()) - 1;
    } else if (state_.menu == MeHudMenu::Main) {
        state_.title = labels[Main];
        state_.items = {"SP00  " + labels[Training]};
        if (sp01_) state_.items.push_back("SP01  " + labels[Prologue]);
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
    if (key == Key::Up || key == Key::Down) row = (row + (key == Key::Up ? count - 1 : 1)) % count;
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
    constexpr uint32_t white = 0xffffffff, red = 0xe32132ff, ink = 0x081623e0;
    auto rect = [&](int x, int y, int w, int h, uint32_t rgba) {
        out.push_back({int16_t(x), int16_t(y), int16_t(w), int16_t(h), rgba});
    };
    auto line = [&](std::u32string_view text, int x, int y, int scale) {
        for (char32_t c : text) {
            if (x + scale * 5 > 944) break;
            const auto rows = glyph(c);
            for (int j = 0; j < 10; ++j) {
                for (int i = 0; i < 5;) {
                    if (!(rows[j] & (16 >> i))) { ++i; continue; }
                    const int start = i++;
                    while (i < 5 && (rows[j] & (16 >> i))) ++i;
                    rect(x + start*scale, y + j*scale, (i-start)*scale, scale, white);
                }
            }
            x += 6 * scale;
        }
    };
    if (state_.menu != MeHudMenu::None) {
        rect(0, 0, 960, 544, 0x061525ab);
        rect(56, 88, 566, 356, ink);
        rect(56, 88, 8, 68, red);
        line(letters(state_.title), 88, 104, 3);
        int y = 170;
        for (int i = 0; i < int(state_.items.size()); ++i, y += 50) {
            if (state_.selection == i) rect(72, y, 534, 42, red);
            line(letters(state_.items[i]), 88, y+10, 2);
        }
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
        if (!bottom) rect(464-width/2, top, 4, height, red);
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
}

}  // namespace amr
