// Sounds that go round, on the cues of the game: each turn draws its wave, its wait and its level again (00B7FE50).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>

#include <unistd.h>

#include "core/audio_runtime.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"

using namespace amr;

namespace {
struct Folder {
    std::string path;
    Folder() {
        std::string name = (std::filesystem::temp_directory_path() / "me-loops-XXXXXX").string();
        if (mkdtemp(name.data())) path = name;
    }
    ~Folder() {
        std::error_code ignored;
        if (!path.empty()) std::filesystem::remove_all(path, ignored);
    }
};

struct Turn { std::string wave; int start = 0, end = -1; };

// One cue of a level with waves of a quarter of a second, for so many seconds.
struct Stage {
    Folder dir;
    Linker lk;
    InstanceStats instances;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    std::unique_ptr<AudioRuntime> audio;
    Object* cue = nullptr;
    AudioCueInfo info;
    std::vector<Turn> turns;
    int tick = 0;

    bool open(const char* level, const char* path) {
        const char* root = std::getenv("ME_CAMPAIGN_PLAIN");
        if (!root || !std::filesystem::exists(std::string(root) + "/" + level + ".upk")) {
            amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data");
            return false;
        }
        std::string error;
        for (const std::string name : {"Core", "Engine", "TdGame", level}) {
            auto package = Package::load_file(std::string(root) + "/" + name + ".upk", &error);
            if (!package) throw std::runtime_error(error);
            lk.add_package(std::move(package));
        }
        if (!lk.link() || !instantiate_all(lk, &instances)) throw std::runtime_error("link");
        vm = std::make_unique<Vm>(lk);
        world = std::make_unique<World>(lk, *vm);
        const std::string wanted = path;
        for (size_t i = 0; i < lk.packages().size() && !cue; ++i)
            for (auto* object : lk.package_exports(i)) {
                AudioCueInfo found;
                if (!object || !audio_capture_cue(object, &found)) continue;
                if (found.path == wanted) cue = object;
            }
        CHECK(cue != nullptr);
        if (!cue || !audio_capture_cue(cue, &info)) return false;
        std::map<std::string, AudioAsset> waves;
        std::vector<uint8_t> data;
        for (const auto& node : info.nodes) {
            if (node.wave_object.empty()) continue;
            AudioAsset asset{node.wave_package, node.wave_object, "ima", {}, "sfx", 24000, 1, 6144, 12 * 260};
            if (waves.count(asset.key())) continue;
            asset.offset = uint32_t(data.size());
            waves[asset.key()] = asset;
            data.resize(data.size() + asset.bytes);
        }
        std::vector<AudioAsset> list;
        for (const auto& wave : waves) list.push_back(wave.second);
        CHECK(audio_write_bank(dir.path + "/audio.vap", list, {}, data));
        audio = std::make_unique<AudioRuntime>(lk, *world, *vm);
        AudioRuntimeOptions options;
        options.asset_dir = dir.path;
        const bool ready = audio->initialize(options, &error);
        if (!ready) std::printf("    %s\n", error.c_str());
        CHECK(ready);
        audio->set_voice_observer([this](const AudioMixer::Event& e) {
            if (e.kind == AudioMixer::Event::Kind::Start) turns.push_back({e.wave, tick});
            if (e.kind != AudioMixer::Event::Kind::Finish || e.leaf < 0) return;
            for (auto& turn : turns)
                if (turn.end < 0 && turn.wave == e.wave) turn.end = tick;
        });
        return ready;
    }
    void run(int seconds) {
        for (int i = 0; i < seconds * 30; ++i, ++tick) audio->tick(1.f / 30.f);
    }
    int waves() const {
        std::set<std::string> names;
        for (const auto& turn : turns) names.insert(turn.wave);
        return int(names.size());
    }
};
}  // namespace

// Escape_Plaza_Spt, SeqAct_TdPlaySound 9171 and 9179: a squeak, a silence of some seconds, another squeak.
TEST(me_sound_loop_train_wheels_draw_each_squeak_again) {
    Stage stage;
    if (!stage.open("Escape_Plaza_Spt", "A_SP04.Trains.Wheel_Squeak")) return;
    float least = 0.f, most = 0.f;
    size_t choices = 0;
    for (const auto& node : stage.info.nodes) {
        if (node.cls == "SoundNodeDelay") least = node.delay_min, most = node.delay_max;
        if (node.cls == "SoundNodeRandom") choices = node.children.size();
    }
    CHECK(most > least && choices > 1);
    const auto id = stage.audio->play_director_cue(stage.cue, 1.f, 1.f);
    CHECK(id != 0);
    stage.run(300);
    const auto& turns = stage.turns;
    std::printf("    waits %.1f to %.1f s, %d choices: %d turns, %d waves\n", double(least), double(most), int(choices), int(turns.size()), stage.waves());
    CHECK(turns.size() >= size_t(300.f / (most + 1.f)) && turns.size() <= size_t(300.f / least) + 1);
    CHECK_EQ(stage.waves(), int(choices));
    std::set<int> waits;
    int again = 0, late = 0;
    for (size_t i = 1; i < turns.size(); ++i) {
        const int wait = turns[i].start - turns[i - 1].end;
        waits.insert(wait);
        again += turns[i].wave == turns[i - 1].wave;
        late += wait < int(least * 30.f) || wait > int(most * 30.f) + 2;
    }
    CHECK(waits.size() > 5);
    CHECK_EQ(again, 0);  // 00B7F0B1: a wave does not play twice in a row
    CHECK_EQ(late, 0);
    CHECK(stage.audio->mixer().playing(id) && stage.audio->mixer().endless(id));
    stage.audio->stop_director_cue(id);
    const size_t before = turns.size();
    stage.run(20);
    CHECK_EQ(turns.size(), before);
}

// Edge_Pt1_Spt 6137, Escape_St1_Spt 14371: three tones, each for a number of times drawn anew, plus one (00B7E130).
TEST(me_sound_loop_sirens_change_their_tone) {
    Stage stage;
    if (!stage.open("Escape_St1_Spt", "A_Ambience_Cops.Cops.Sirens")) return;
    CHECK(stage.audio->play_director_cue(stage.cue, 1.f, 1.f) != 0);
    stage.run(120);
    CHECK_EQ(stage.waves(), 3);
    std::set<int> lengths;
    for (const auto& turn : stage.turns)
        if (turn.end >= 0) lengths.insert((turn.end - turn.start + 4) / 7);  // turns of a quarter of a second, about
    std::printf("    %d turns, lengths of %d kinds\n", int(stage.turns.size()), int(lengths.size()));
    CHECK(lengths.size() > 3);
}
