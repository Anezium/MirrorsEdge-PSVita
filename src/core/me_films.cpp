#include "core/me_films.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "core/me_menus.h"
#include "core/names.h"

namespace amr {

namespace {

const ConfigSection* section(const ConfigDb& config, const char* name) {
    const auto* file = config.file_for_config("Engine");
    return file ? file->section(name) : nullptr;
}

std::string engine_text(const ConfigDb& config, const char* key) {
    const auto* list = section(config, "TdGame.TdGameEngine");
    const auto* found = list ? list->find(key) : nullptr;
    return found ? found->value : std::string();
}

}  // namespace

// 00f91f70: the units of a second, then "first,last, key". The key goes to the end of the line.
std::vector<MeFilmLine> me_film_lines(const std::string& text) {
    std::vector<MeFilmLine> out;
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line)) return out;
    const double unit = std::atof(line.c_str());
    if (!(unit > 0.)) return out;
    while (std::getline(in, line)) {
        const auto first = line.find(','), second = first == std::string::npos ? first : line.find(',', first + 1);
        if (second == std::string::npos) continue;
        auto from = line.find_first_not_of(" \t", second + 1);
        auto to = line.find_last_not_of(" \t\r");
        if (from == std::string::npos || to < from) continue;
        const auto time = [&](size_t at) { return uint32_t(std::atof(line.c_str() + at) * 1000. / unit); };
        out.push_back({time(0), time(first + 1), line.substr(from, to - from + 1)});
    }
    return out;
}

MeFilms::MeFilms(const std::string& folder, const std::string& language, MeFilmScreen* screen) : folder_(folder), screen_(screen) {
    std::ifstream in(folder + "/films.tsv");
    std::string line;
    std::map<std::string, int> chosen;  // as me_voice_dir: the language, else English, else any one
    std::getline(in, line);
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> cell;
        std::istringstream row(line);
        for (std::string one; std::getline(row, one, '\t');) cell.push_back(one);
        if (cell.size() < 5) continue;
        const auto spoken = NameTable::lower(cell[3]);
        const int fits = spoken == "-" || spoken == NameTable::lower(language) ? 3 : spoken == "int" ? 2 : 1;
        if (fits <= chosen[NameTable::lower(cell[0])]) continue;
        const double seconds = std::strtod(cell[1].c_str(), nullptr);
        if (seconds > 0.) chosen[NameTable::lower(cell[0])] = fits, films_[NameTable::lower(cell[0])] = {NameTable::lower(cell[0]), seconds, cell[2], folder + "/" + cell[4]};
    }
}

void MeFilms::settings(const ConfigDb& config) {
    config_ = {};
    config_.language = config.language;
    const auto keep = [&](const ConfigFile* from, std::initializer_list<const char*> names) {
        if (!from) return;
        ConfigFile file;
        file.path = from->path, file.name = from->name, file.stem = from->stem;
        for (const char* name : names)
            if (const auto* found = from->section(name)) file.sections.push_back(*found);
        config_.files.push_back(std::move(file));
    };
    keep(config.file_for_config("Engine"), {"TdGame.TdGameEngine", "FullScreenMovie", "LoadMovies"});
    keep(config.localization_file("Subtitles"), {"Subtitles"});
}

std::string MeFilms::story_film(const std::string& map) const {
    const auto* list = section(config_, "LoadMovies");
    const auto* found = list ? list->find(map) : nullptr;
    return found && !found->value.empty() ? found->value : engine_text(config_, "DefaultLoadGameMovie");
}

std::string MeFilms::loading_film(const std::string& map, const std::function<int(int)>& dice) const {
    if (map.empty()) return engine_text(config_, "DefaultLoadGameMovie");
    const bool race = NameTable::lower(map).find("tt_") != std::string::npos;
    const int most = std::atoi(engine_text(config_, race ? "NumberOfTTMovies" : "NumberOfSPMovies").c_str());
    char number[16];
    std::snprintf(number, sizeof number, "%02d", dice(most));
    return engine_text(config_, race ? "DefaultLoadTTMapMoviePrefix" : "DefaultLoadSPMapMoviePrefix") + number;
}

bool MeFilms::play(const std::string& name, bool loop, bool may_skip) {
    if (playing_) return false;
    const auto refuse = [&](const char* why) {
        if (log) log("film " + name + ": " + why + ", the game goes on without it");
        return false;
    };
    const auto it = films_.find(NameTable::lower(name));
    if (it == films_.end()) return refuse("not installed");
    if (screen_ && !screen_->open(it->second, loop)) {
        screen_->close();
        return refuse("does not start");
    }
    playing_ = &it->second;
    loop_ = loop;
    may_skip_ = may_skip;
    if (const auto* list = section(config_, "FullScreenMovie"))
        for (const auto& key : list->keys)
            if (NameTable::lower(key.key) == "skippablemovies" && NameTable::lower(key.value) == playing_->name) may_skip_ = true;
    seconds_ = 0.;
    std::ifstream in(folder_ + "/" + playing_->name + ".txt", std::ios::binary);
    std::ostringstream text;
    if (in) text << in.rdbuf();
    lines_ = me_film_lines(text.str());
    return true;
}

void MeFilms::stop() {
    if (!playing_) return;
    playing_ = nullptr;
    lines_ = {};
    if (screen_) screen_->close();
}

void MeFilms::step(float dt) {
    if (!playing_) return;
    if (screen_) {
        seconds_ = screen_->seconds();
        if (screen_->over()) stop();
        return;
    }
    seconds_ += dt;
    if (seconds_ < playing_->seconds) return;
    if (loop_) seconds_ = std::fmod(seconds_, playing_->seconds);
    else stop();  // 00ac9710
}

bool MeFilms::released(uint32_t button) {
    constexpr uint32_t keys = MeMenuPad::Start | MeMenuPad::Select | MeMenuPad::Cross | MeMenuPad::Circle;
    if (!playing_ || !skip_allowed_ || !may_skip_ || !(button & keys)) return false;
    stop();
    return true;
}

bool MeFilms::installed(const std::string& name) const { return films_.count(NameTable::lower(name)) != 0; }

const MeFilmLine* MeFilms::line() const {
    const auto now = uint32_t(seconds_ * 1000. + .5);
    for (const auto& line : lines_)
        if (line.from <= now && now <= line.to) return &line;
    return nullptr;
}

std::string MeFilms::subtitle() const {
    const auto* now = line();
    return now ? localize(config_, "Subtitles", now->key, "Subtitles") : std::string();
}

}  // namespace amr
