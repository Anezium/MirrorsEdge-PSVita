#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/me_campaign.h"
#include "core/me_hud.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/package.h"
#include "core/world.h"
#include "temp_dir.h"
#include "test.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

#ifdef ME_TEST_COOK_AUDIO
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

using namespace amr;

#ifdef ME_COUNT_MIX_ALLOCATIONS
// Standalone Linux target only. Count C++ allocations on the actual output
// worker between two sink callbacks, after its PCM and decoder scratch warm up.
static thread_local bool counting = false;
static std::atomic<unsigned> allocations{0};
extern "C" void* __real__Znwm(size_t);
extern "C" void* __real__Znam(size_t);
extern "C" void* __wrap__Znwm(size_t n) {
    if (counting) ++allocations;
    return __real__Znwm(n);
}
extern "C" void* __wrap__Znam(size_t n) {
    if (counting) ++allocations;
    return __real__Znam(n);
}
#endif

namespace {
uint32_t play(AudioMixer& mixer, const std::string& key, AudioSubtitlePolicy policy = {},
              float pitch = 1.f) {
    AudioPlan plan;
    plan.leaves.emplace_back().asset_key = key;
    return mixer.play(plan, "Dialogue", "Voice", nullptr, 1, pitch, false, false, policy);
}

TEST(me_captions_policy_cursor_priority_clear_and_generation) {
    amrtest::TempDir dir("me-captions-XXXXXX");
    const auto path = dir.path + "/audio.vst";
    AudioWaveInfo a;
    a.package = "One_LOC";
    a.path = "Group.Nested.Voice";
    a.manual_wrap = a.single_line = a.mature = true;
    a.subtitles = {{"Caf\xe9", 0}, {" ", .25f}, {"suite", .5f}};
    auto b = a;
    b.package = "Two_LOC";
    b.subtitles = {{"other", 0}};
    auto c = b;
    c.suppress_subtitles = true;
    c.path = "Radio";
    CHECK(audio_write_captions(path, "FRA", {b, a, c}));
    AudioMixer mixer;
    CHECK(!mixer.load_captions(dir.path + "/missing"));
    CHECK(mixer.load_captions(path));
    const auto first = a.package + "|" + a.path, second = b.package + "|" + b.path;
    CHECK_EQ(mixer.captions().find(first).flags(), 14u);
    std::vector<uint8_t> bytes;
    const std::vector<int16_t> pcm(96000, 50);
    CHECK(ima_encode(pcm.data(), pcm.size(), 1, &bytes));
    for (auto wave : {a, b, c}) {
        AudioAsset asset;
        asset.package = wave.package;
        asset.object = wave.path;
        asset.codec = "ima";
        asset.sample_rate = 48000;
        asset.channels = 1;
        asset.frames = pcm.size();
        mixer.add_asset(asset, bytes);
    }
    const auto game = std::this_thread::get_id();
    std::atomic<unsigned> renders{0};
    CHECK(mixer.configure_output(true, [&](const int16_t*, size_t) {
        if (std::this_thread::get_id() != game) ++renders;
#ifdef ME_COUNT_MIX_ALLOCATIONS
        counting = renders < 64;
#endif
    }));
    ConfigDb db;
    MeProfile profile;
    MeHud hud(db, MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    auto step = [&](bool paused = false) {
        mixer.tick(1.f / 64, paused);
        hud.sync_captions(mixer, nullptr);
    };
    const auto owner = play(mixer, first, {5, false}, 2.f);
    CHECK(play(mixer, second, {3, false}));
    CHECK(play(mixer, second, {9, true}));
    CHECK(play(mixer, "Two_LOC|Radio", {10, false}));
    step();
    CHECK(hud.state().subtitle == "Café");
    CHECK_EQ(mixer.caption().instance, owner);
    CHECK(mixer.caption().key == first);
    for (int i = 0; i < 32; ++i) step(true);
    CHECK_NEAR(mixer.caption().position, .03125, .0001);
    for (int i = 0; i < 7; ++i) step();
    CHECK(hud.state().subtitle == "other");
    for (int i = 0; i < 8; ++i) step();
    CHECK(hud.state().subtitle == "suite");
    profile.subtitles_enabled = false;
    step();
    CHECK(hud.state().subtitle.empty());
    profile.subtitles_enabled = true;
    profile.language = MeHudLanguage::INT;
    hud.bind_profile(&profile);
    step();
    CHECK(hud.state().subtitle.empty());
    profile.language = MeHudLanguage::FRA;
    hud.bind_profile(&profile);
    for (int i = 0; i < 14; ++i) step();
    mixer.flush_output();
    CHECK_EQ(renders.load(), 64u);
#ifdef ME_COUNT_MIX_ALLOCATIONS
    CHECK_EQ(allocations.load(), 0u);
#endif
    CHECK(hud.state().subtitle == "suite");
    mixer.stop(owner);
    step();
    CHECK(hud.state().subtitle == "other");
    mixer.invalidate_captions();
    step();
    CHECK(hud.state().subtitle.empty());
    CHECK(play(mixer, first) != owner);
    step();
    CHECK(hud.state().subtitle == "Café");
    mixer.shutdown_output();
    AudioCaptions bad;
    std::filesystem::resize_file(path, 15);
    CHECK(!bad.load(path) && !bad.size());
}

TEST(me_captions_missing_sidecar_preserves_legacy_and_scene) {
    ConfigDb db;
    std::string why;
    CHECK(merge_pc_config("A_VO_SP00.int", "[Legacy SoundNodeWave]\n"
        "Subtitles[0]=(Text=\"Caf\xe9\", Time=0)\n[Empty SoundNodeWave]\nSpokenText=\"unused\"\n", &db, &why));
    CHECK(merge_pc_config("Subtitles.int", "[Subtitles]\nScene01[0]=\"Scene!\"\n", &db, &why));
    MeHud hud(db, MeHudLanguage::INT);
    AudioMixer mixer;
    CHECK(hud.voice("Legacy", 1000));
    CHECK(!hud.voice("unknown", 500));
    CHECK(!hud.voice("Empty", 500));
    hud.sync_captions(mixer, nullptr);
    CHECK(hud.state().subtitle == "Café");
    CHECK(hud.caption("Scene01[0]", 1000));
    CHECK(!hud.caption("missing", 10));
    hud.tick(999);
    CHECK(hud.state().subtitle == "Scene!");
    hud.tick(1);
    CHECK(hud.state().subtitle.empty());
}

const char* opening = "Edge_Pt1_CS_LOC|A_VO_CS01.Single.A_VO_CS01B_Faith_";
const char* celeste = "Edge_Pt2_Spt_LOC|A_VO_SP01_1.Single.A_VO_SP01_1_IGE1_1_Celeste_";
const char* intro = "Escape_Intro_Spt_LOC|A_VO_SP01_2.Single.A_VO_SP01_2_1_1_Faith_";
const char* kate = "Escape_Off_CS_LOC|A_VO_CS03.Single.A_VO_CS03_Kate_";
const char* office = "Escape_Off_Spt_LOC|A_VO_SP01_3.Single.A_VO_SP01_3_2_4_Faith_";

void timeline(const AudioCaptions& bank, const char* key, std::initializer_list<float> times) {
    const auto row = bank.find(key);
    CHECK_EQ(row.count(), times.size());
    unsigned i = 0;
    for (float t : times) {
        CHECK_EQ(row.time(i), t);
        ++i;
    }
}

// ME_CAPTION_BANKS contains edge (--levels zone0.levels), flight (--chapter
// sp01b --sets all) and sp00 (loose), each containing FRA and INT cook output.
void check_banks(const std::string& root) {
    for (std::string lang : {"FRA", "INT"}) {
        for (std::string name : {"edge", "flight", "sp00"}) {
            const auto dir = std::string(root) + "/" + name + "/" + lang;
            AudioCaptions bank;
            CHECK(bank.load(dir + "/audio.vst"));
            CHECK(bank.language() == lang);
            unsigned count = 0;
            for (unsigned i = 0; i < bank.size(); ++i) count += bank.at(i).count();
            if (name == "edge") {
                CHECK_EQ(count, 146u);
                timeline(bank, opening, {0, 1, 10, 14});
                timeline(bank, celeste, {0, 1.7f, 3.5f, 5.9f});
                CHECK(bank.find(std::string(celeste) + "Radio_").flags() & AudioCaptions::Suppress);
            } else if (name == "flight") {
                CHECK_EQ(count, 190u);
                timeline(bank, intro, {0, 1.5f, 6.3f, 7.7f});
                timeline(bank, office, {0});
                timeline(bank, kate, {0, 2.9f, 4.3f, 5.5f, 6.8f, 9.4f, 10.9f, 13.6f, 15.4f,
                    18.5f, 23.2f, 26.1f, 28.1f, 30.4f, 35, 36.3f, 39, 43.7f, 50.5f, 56.5f,
                    59.5f, 61.8f, 66, 69.5f, 72.6f, 77.5f, 80.3f, 84.5f, 89.9f, 93.6f, 99.7f, 102.9f});
                CHECK(bank.find(kate).text(0) == " ");
                CHECK(bank.find(kate).text(1) == (lang == "FRA" ? "Kate..." : "Kate."));
                if (lang == "FRA") CHECK(bank.find(kate).text(8).find("appelé") != std::string_view::npos);
            } else CHECK_EQ(count, lang == "FRA" ? 22u : 24u);
        }
    }
}

TEST(me_captions_retail_roundtrip) {
    if (const auto* root = std::getenv("ME_CAPTION_BANKS")) check_banks(root);
    else std::puts("    SKIP: ME_CAPTION_BANKS unset");
}

#ifdef ME_TEST_COOK_AUDIO
// Opt in to fresh retail cooks with the expanded overlay directory. No
// shell command interpolation or writes to any source package directory.
TEST(me_captions_cooker_both_modes) {
    const auto* loc = std::getenv("ME_CAPTION_COOK_LOC");
    if (!loc) { std::puts("    SKIP: ME_CAPTION_COOK_LOC unset"); return; }
    const auto* data = std::getenv("ME_DATA_ROOT");
    const auto* edge = std::getenv("ME_SP01_STAGE");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    CHECK(data && edge && plain);
    if (!data || !edge || !plain) return;
    amrtest::TempDir tmp("me-caption-cook-XXXXXX");
    auto cook = [&](const char* name, std::vector<std::string> flags) {
        std::vector<std::string> args{ME_TEST_COOK_AUDIO, data, tmp.path + "/" + name, "--loc", loc};
        args.insert(args.end(), flags.begin(), flags.end());
        std::vector<char*> argv;
        for (auto& arg : args) argv.push_back(arg.data());
        argv.push_back(nullptr);
        pid_t pid;
        if (posix_spawn(&pid, argv.front(), nullptr, nullptr, argv.data(), environ)) return false;
        int result = 0;
        return waitpid(pid, &result, 0) == pid && WIFEXITED(result) && !WEXITSTATUS(result);
    };
    CHECK(cook("edge", {"--levels", std::string(edge) + "/zone0.levels",
                        "--plain", std::string(edge) + "/plain", "--format", "vap"}));
    CHECK(cook("flight", {"--chapter", "sp01b", "--sets", "all", "--plain", plain}));
    CHECK(cook("sp00", {"--format", "loose"}));
    check_banks(tmp.path);
}
#endif

Object* action(World& w, const char* package, int id) {
    for (auto* o : w.linker().objects())
        if (o && o->package && o->package->name() == package && o->export_index + 1 == id)
            return o;
    throw std::runtime_error(std::string(package) + " missing action " + std::to_string(id));
}

TEST(me_captions_retail_kismet_to_hud) {
    const auto* banks = std::getenv("ME_CAPTION_BANKS");
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* edge = std::getenv("ME_SP01_STAGE");
    const auto* flight = std::getenv("ME_FLIGHT_STAGE");
    if (!banks || !data || !edge || !flight) { std::puts("    SKIP: retail stages unset"); return; }
    namespace fs = std::filesystem;
    for (std::string lang : {"FRA", "INT"}) for (int zone : {-1, 0, 2}) {
        const auto stage = zone < 0 ? fs::path(edge) : fs::path(flight) / ("E" + std::to_string(zone));
        const auto levels = sp01::read_levels((stage / (zone < 0 ? "zone0.levels" : "zone.levels")).string());
        amrtest::TempDir tmp("me-caption-stage-XXXXXX");
        fs::create_directory_symlink(fs::absolute(stage) / (zone < 0 ? "zone0" : "collision"), tmp.path + "/zone0");
        fs::create_directory_symlink(fs::absolute(stage) / "plain", tmp.path + "/plain");
        fs::copy_file(stage / "alc3.sources", tmp.path + "/alc3.sources");
        MeRuntime rt;
        sp01::boot(rt, data, (stage / "plain").string(), levels, lang);
        sp01::Session story(rt);
        const auto saved = audio_options();
        AudioRuntimeOptions options;
        options.asset_dir = std::string(banks) + (zone < 0 ? "/edge/" : "/flight/") + lang;
        audio_set_options(options);
        story.prepare(levels, tmp.path);
        audio_set_options(saved);
        auto& hud = story.enable_hud(lang == "FRA" ? MeHudLanguage::FRA : MeHudLanguage::INT);
        CHECK(story.start().error.empty());
        auto& world = story.scene.world;
        auto& k = *world.kismet();
        auto& audio = *audio_instance(*rt.vm);
        CHECK(audio.ready());
        auto check = [&](const char* package, std::initializer_list<int> ids, const char* key) {
            audio.invalidate_captions();
            bool started = false, suppressed = false;
            std::vector<std::string> voices;
            audio.set_voice_observer([&](const AudioMixer::Event& e) {
                if (e.kind != AudioMixer::Event::Kind::Start || e.wave.find("A_VO") == e.wave.npos) return;
                voices.push_back(e.package + "|" + e.wave);
                if (voices.back() == key) started = true;
                if (voices.back() == std::string(celeste) + "Radio_") suppressed = e.subtitle.suppressed;
            });
            for (int id : ids) CHECK(k.activate_input(action(world, package, id), 0));
            if (key == intro) {
                auto* merc = audio.find_cue("Escape_Intro_Spt.A_VO_SP01_2_CUE.Single.A_VO_SP01_2_1_2_Merc_Cue");
                CHECK(merc && audio.play_director_cue(merc, 1, 1));
            }
            const auto row = audio.mixer().captions().find(key);
            CHECK(row.count());
            // Some graphs start with radio noise or delay the dialogue leaf.
            // Sample within one frame of each key relative to the leaf start.
            for (int f = 0; !started && f < 120; ++f) audio.tick(1.f / 120);
            CHECK(started);
            float clock = 0;
            for (unsigned i = 0; i < row.count(); ++i) {
                const float target = row.time(i) + .01f;
                while (clock < target) {
                    const float dt = std::min(target - clock, 1.f / 30);
                    audio.tick(dt);
                    clock += dt;
                }
                const auto line = row.text(i);
                if (line.find_first_not_of(" \t\r\n") == line.npos) CHECK(hud.state().subtitle.empty());
                else {
                    CHECK(audio.mixer().caption().key == key);
                    CHECK_NEAR(audio.mixer().caption().position, row.time(i), 1.f / 30);
                    CHECK(hud.state().subtitle == line);
                }
            }
            audio.set_voice_observer({});
            auto saw = [&](std::string_view suffix) {
                return std::any_of(voices.begin(), voices.end(), [&](const auto& voice) {
                    return voice.find(suffix) != voice.npos && !audio.mixer().captions().find(voice).count();
                });
            };
            if (key == celeste) CHECK(suppressed && saw("IGE1_2_Faith_"));
            if (key == intro) CHECK(saw("SP01_2_1_2_Merc_"));
            if (key == kate) CHECK(saw("CS03_Faith_") && saw("CS03_Merc_"));
        };
        if (zone < 0) {
            check("Edge_Pt1_CS", {183}, opening);
            check("Edge_Pt2_Spt", {8224, 8223, 8221}, celeste);
        } else {
            if (zone == 0) check("Escape_Intro_Spt", {1985}, intro);
            else {
                check("Escape_Off_CS", {382, 383, 381}, kate);
                check("Escape_Off_Spt", {10841}, office);
            }
            audio.invalidate_captions();
            auto* engine = world.game_engine();
            world.set_bool(engine, "bSubtitlesEnabled", true);
            world.set_bool(engine, "bSubtitlesForcedOff", false);
            for (int id : {1996, 10863, 10864}) {
                if ((id == 1996) != (zone == 0)) continue;
                CHECK(k.activate_input(action(world, zone ? "Escape_Off_Spt" : "Escape_Intro_Spt", id), 0));
                audio.tick(.01f);
                CHECK(k.subtitle() && !k.subtitle()->text.empty());
                if (k.subtitle()) {
                    CHECK(hud.state().subtitle == k.subtitle()->text);
                    CHECK(hud.state().subtitle.find("<Strings:") == std::string::npos);
                }
                audio.invalidate_captions();
                CHECK(hud.state().subtitle.empty());
            }
        }
    }
}
}  // namespace
