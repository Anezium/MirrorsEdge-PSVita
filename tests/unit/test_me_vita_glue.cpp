#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include "core/audio_ring.h"
#include "core/me_runtime.h"
#include "core/world.h"
#include "temp_dir.h"
#include "test.h"
#include "vita/me_audio_bridge.h"
#include "vita/me_hud_gxm.h"

using namespace amr;
using namespace amr::vita;

TEST(me_vita_glue_hud_straight_alpha_clip_and_order) {
    MeHudGxm stream;
    const MeHudRect rects[] = {
        {-2, -3, 5, 10, 0x80402010}, {0, 0, 1, 1, 0xffffff00},
        {960, 4, 5, 6, 0xffffffff}, {958, 540, 6, 9, 0x80402010},
        {0, 0, 5, 5, 0xffffffff}, {1, 1, 3, 3, 0x80402010},
    };
    CHECK(!stream.update(rects, 6));
    CHECK(stream.init());
    CHECK(stream.update(rects, 6));
    CHECK_EQ(stream.batch_count(), 3u);
    CHECK_EQ(stream.batch(0).quads, 2u);
    CHECK_EQ(stream.batch(1).rgba, 0xffffffffu);
    CHECK_EQ(stream.batch(2).first_quad, 3u);
    const auto& tint = stream.batch(0).tint;
    for (int i = 0; i < 4; ++i) CHECK_NEAR(tint[i], (128 >> i) / 255.f, 0.00001f);
    const auto* v = stream.vertices();
    CHECK(v[0].x == 0 && v[0].y == 0 && v[1].x == 3 && v[1].y == 0);
    CHECK(v[2].x == 3 && v[2].y == 7 && v[3].x == 0 && v[3].y == 7);
    CHECK(v[6].x == 960 && v[6].y == 544);
    std::vector<MeHudRect> full(MeHudGxm::max_quads, {1, 2, 3, 4, 0xffffffff});
    CHECK(stream.update(full.data(), full.size()));
    CHECK_EQ(stream.batch(0).quads, 512u);
    CHECK_EQ(stream.batch(1).first_quad, 512u);
    const auto last = stream.batch(stream.batch_count() - 1);
    CHECK_EQ(last.first_quad + last.quads, full.size());
    full.push_back(full.back());
    CHECK(!stream.update(full.data(), full.size()));
    CHECK_EQ(stream.batch_count(), 0u);
    const size_t overflow = MeHudGxm::max_batches + 1;
    for (size_t i = 0; i < overflow; i += 2) full[i].rgba = 0x12345678;
    CHECK(!stream.update(full.data(), overflow));
    CHECK_EQ(stream.batch_count(), 0u);
    CHECK(stream.vertices() == v);
    stream.shutdown();
    stream.shutdown();
    CHECK(!stream.vertices());
}

TEST(me_vita_glue_hud_matches_french_spans_and_pause) {
    ConfigDb db;
    std::string why;
    CHECK(merge_pc_config("TdGameUI.fra", "[TdTutorialMessages]\nJump=Sautez \xc3\xa0 "
                          "l'\xc3\xa9" "chelle\n", &db, &why));
    MeHud hud(db, MeHudLanguage::FRA);
    MeHudGxm stream;
    CHECK(stream.init());
    const auto* v = stream.vertices();
    auto compare = [&] {
        CHECK(stream.sync(hud));
        std::vector<MeHudRect> expected;
        hud.draw(expected);
        size_t next = 0;
        for (size_t i = 0; i < stream.batch_count(); ++i) {
            const auto& b = stream.batch(i);
            CHECK_EQ(b.first_quad, next);
            for (size_t j = 0; j < b.quads && next < expected.size(); ++j, ++next) {
                const auto& r = expected[next];
                CHECK_EQ(b.rgba, r.rgba);
                CHECK(v[next*4].x == r.x && v[next*4].y == r.y);
                CHECK(v[next*4+2].x == r.x+r.w && v[next*4+2].y == r.y+r.h);
            }
        }
        CHECK_EQ(next, expected.size());
        CHECK(stream.vertices() == v);
    };
    compare();
    CHECK_EQ(stream.batch_count(), 2u);
    CHECK(hud.prompt("Jump", 2000));
    hud.set_progress("Objectif", "01");
    stream.stage(hud);
    CHECK_EQ(stream.batch_count(), 2u);
    hud.press(MeHudKey::Start);
    CHECK(stream.flush());
    CHECK(stream.batch_count() > 2u);
    hud.press(MeHudKey::Start);
    compare();
    hud.press(MeHudKey::Start);
    compare();
    CHECK_EQ(stream.batch(0).rgba, 0x061525abu);
    hud.enter_game();
    hud.set_reticle(MeHudState::Reticle::Off);
    compare();
    CHECK_EQ(stream.batch_count(), 0u);
}

// Replace only the Vita port. The real runtime worker pushes through the same
// SPSC implementation; the test controls when the consumer takes a grain.
namespace amr::vita {
namespace {
AudioRing<kAudioOutputRingFrames> ring;
bool port_open = false, last_open = false, fail_open = false;
}

bool audio_out_open(int rate, void (*)(const char*), bool tone, bool threaded) {
    ring.reset();
    port_open = !fail_open && rate == 48000 && !tone && threaded;
    last_open = port_open;
    return port_open;
}

void audio_out_push(const int16_t* frames, size_t count) {
    ring.push(frames, count);
}

AudioOutStats audio_out_stats() {
    AudioOutStats out;
    const auto s = ring.stats();
    out.opened = last_open;
    out.open_error = fail_open ? -1 : 0;
    out.frames_submitted = s.submitted_frames;
    out.frames_queued = s.queued_frames;
    out.frames_dropped = s.dropped_frames;
    out.underruns = s.underrun_grains;
    return out;
}

void audio_out_close(AudioOutStats* out) {
    if (out) *out = audio_out_stats();
    port_open = false;
}
}  // namespace amr::vita

TEST(me_vita_glue_audio_ownership_and_cleanup) {
    const auto saved = audio_options();
    MeAudioBridge bridge;
    CHECK(!bridge.pump(1.f / 30));
    CHECK(!bridge.init(""));
    fail_open = true;
    CHECK(!bridge.init("ux0:data/me/audio/FRA"));
    CHECK_EQ(bridge.stats().output.open_error, -1);
    CHECK(audio_options().asset_dir == saved.asset_dir);
    fail_open = false;
    {
        MeAudioBridge owner;
        CHECK(owner.init("ux0:data/me/audio/INT"));
        CHECK(!owner.bind());
        CHECK(!bridge.init("ux0:data/me/audio/FRA"));
        bridge.shutdown();
        CHECK(port_open && audio_options().threaded);
        CHECK(audio_options().asset_dir == "ux0:data/me/audio/INT");
    }
    CHECK(!port_open && audio_options().asset_dir == saved.asset_dir);
    CHECK(audio_options().threaded == saved.threaded);
    CHECK(bridge.init("ux0:data/me/audio/FRA"));
    bridge.shutdown();
    CHECK(!port_open && !bridge.stats().output.opened);
}

TEST(me_vita_glue_audio_threaded_frames_pause_and_ring_pressure) {
    amrtest::TempDir bank("me-glue-XXXXXX");
    std::ofstream(bank.path + "/audio-manifest.txt")
        << "wave\tTest\tA\tima\t48000\t1\t512\t260\tunused.ima\tsfx\t0\t0\t1\t1\n";
    Linker linker;
    Vm vm(linker);
    World world(linker, vm);
    MeAudioBridge bridge;
    CHECK(bridge.init(bank.path));
    bridge.set_master_volume(1.5f);
    CHECK_EQ(bridge.master_volume(), 1.f);
    register_audio_runtime(vm, world);
    const bool ready = bridge.bind();
    CHECK(ready);
    if (!ready) return;
    CHECK(audio_instance()->stats().output_threaded);
    bridge.set_master_volume(std::numeric_limits<float>::quiet_NaN());
    CHECK_EQ(bridge.master_volume(), 0.f);
    CHECK(!bridge.pump(0));
    CHECK(!bridge.pump(std::numeric_limits<float>::infinity()));
    CHECK(bridge.pump(1.f / 30));
    bridge.set_paused(true);
    CHECK(bridge.paused() && bridge.pump(1.f / 60));
    audio_instance()->flush_output();
    CHECK_EQ(bridge.stats().samples_mixed, 4800u);
    CHECK_EQ(bridge.stats().active_voices, 0);
    std::vector<int16_t> pcm(2500 * 2, -1);
    CHECK_EQ(ring.pop(pcm.data(), 2500), 2400u);
    CHECK(std::all_of(pcm.begin(), pcm.end(), [](int16_t x) { return x == 0; }));
    CHECK_EQ(bridge.stats().output.underruns, 1u);
    for (int i = 0; i < 25; ++i) CHECK(bridge.pump(1.f / 60));
    // No explicit flush: shutdown must join the producer before port close.
    bridge.shutdown();
    bridge.shutdown();
    CHECK(!bridge.stats().output.opened && !port_open && !bridge.paused());
    CHECK_EQ(bridge.stats().samples_mixed, 44800u);
    CHECK_EQ(bridge.stats().output.frames_dropped, 20000u - kAudioOutputRingFrames);
    CHECK(!bridge.pump(1.f / 60));
}

TEST(me_vita_glue_audio_localized_sp00) {
    const char* root = std::getenv("ME_AUDIO_DATA_ROOT");
    const char* banks = std::getenv("ME_AUDIO_BANKS");
    if (!root || !banks) return;
    for (const std::string lang : {"FRA", "INT"}) {
        MeRuntime runtime;
        const bool booted = runtime.boot(root, lang, [](const auto&) {});
        CHECK(booted);
        if (!booted) return;
        World world(runtime.linker, *runtime.vm);
        MeAudioBridge bridge;
        CHECK(bridge.init(std::string(banks) + "/" + lang));
        register_audio_natives(*runtime.vm, world);
        const bool ready = bridge.bind();
        CHECK(ready);
        if (!ready) return;
        auto* audio = audio_instance();
        auto* cue = audio->find_cue("A_VO_SP00_CUE.Single.A_VO_SP00_Hint_5_1_Celeste_Cue");
        const auto id = audio->play_director_cue(cue, 1, 1);
        CHECK(id != 0);
        auto audible = [&] {
            for (int i = 0; i < 8; ++i) CHECK(bridge.pump(1.f / 30));
            audio->flush_output();
            std::vector<int16_t> pcm(12800 * 2);
            CHECK_EQ(ring.pop(pcm.data(), 12800), 12800u);
            return std::any_of(pcm.begin(), pcm.end(), [](int16_t x) { return x != 0; });
        };
        bridge.set_paused(true);
        CHECK(!audible());
        CHECK_EQ(audio->mixer().stats().voices_started, 0);
        bridge.set_paused(false);
        bridge.set_master_volume(0);
        CHECK(!audible());
        bridge.set_master_volume(1);
        bool played = false;
        for (int i = 0; i < 12 && !played; ++i) played = audible();
        CHECK(played && bridge.stats().active_voices > 0);
        audio->stop_director_cue(id);
        CHECK_EQ(bridge.stats().active_voices, 0);
        CHECK_EQ(bridge.stats().output.frames_dropped, 0u);
        CHECK_EQ(bridge.stats().output.underruns, 0u);
        CHECK_EQ(audio->stats().errors, 0);
    }
}
