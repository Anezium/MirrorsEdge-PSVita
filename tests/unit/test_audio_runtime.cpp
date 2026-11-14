// Unit tests for the audio runtime: cue plan evaluation (random, mixer,
// concatenator, looping, delay, modulator), deterministic random, the IMA
// mixer and the WAV writer. Synthetic buffers only; no game data.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "core/audio_data.h"
#include "core/audio_runtime.h"
#include "test.h"

using namespace amr;

namespace {

constexpr double kPi = 3.14159265358979323846;

AudioAsset make_asset(const std::string& pkg, const std::string& obj, int rate, int ch,
                      uint32_t frames, const std::string& codec = "ima") {
    AudioAsset a;
    a.package = pkg;
    a.object = obj;
    a.codec = codec;
    a.sample_rate = rate;
    a.channels = ch;
    a.frames = frames;
    a.loop_begin = 0;
    a.loop_length = frames;
    return a;
}

std::vector<int16_t> tone(int rate, uint32_t frames, int channels, double hz, int amp) {
    std::vector<int16_t> pcm(size_t(frames) * size_t(channels));
    for (uint32_t i = 0; i < frames; ++i) {
        const int16_t v = int16_t(amp * std::sin(2.0 * kPi * hz * double(i) / double(rate)));
        for (int c = 0; c < channels; ++c) pcm[size_t(i) * size_t(channels) + size_t(c)] = v;
    }
    return pcm;
}

AudioNodeInfo node(const std::string& cls) {
    AudioNodeInfo n;
    n.cls = cls;
    return n;
}

AudioCueInfo cue_with(const std::vector<AudioNodeInfo>& nodes, int first = 0) {
    AudioCueInfo c;
    c.nodes = nodes;
    c.first_node = first;
    c.volume_multiplier = 1.0f;
    c.pitch_multiplier = 1.0f;
    c.sound_class = "Ambient";
    return c;
}

AudioAssetLookup lookup_of(const std::map<std::string, AudioAsset>& assets) {
    return [&assets](const std::string& pkg, const std::string& obj) -> const AudioAsset* {
        auto it = assets.find(pkg + "|" + obj);
        return it == assets.end() ? nullptr : &it->second;
    };
}

}  // namespace

TEST(audio_random_is_deterministic) {
    AudioRandom a(1234), b(1234);
    for (int i = 0; i < 32; ++i) CHECK_EQ(a.next(), b.next());
    AudioRandom c(1234);
    for (int i = 0; i < 1000; ++i) {
        const float v = c.uniform();
        CHECK(v >= 0.0f);
        CHECK(v < 1.0f);
    }
    CHECK(c.range(2.0f, 2.0f) == 2.0f);
    CHECK(c.range(3.0f, 1.0f) == 3.0f);
}

TEST(audio_random_weighted_picks_the_weighted_child) {
    AudioRandom rng(7);
    std::vector<float> w{0.0f, 5.0f, 0.0f};
    for (int i = 0; i < 20; ++i) CHECK_EQ(rng.weighted(w, nullptr, nullptr), 1);
    std::vector<float> zero{0, 0, 0};
    const int pick = rng.weighted(zero, nullptr, nullptr);
    CHECK(pick >= 0 && pick < 3);
    // Without replacement: every child once before a reset.
    std::vector<uint8_t> used;
    std::vector<float> uniform{1, 1, 1};
    int seen[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        const int p = rng.weighted(uniform, &used, &used);
        CHECK(p >= 0 && p < 3);
        ++seen[p];
    }
    CHECK_EQ(seen[0], 1);
    CHECK_EQ(seen[1], 1);
    CHECK_EQ(seen[2], 1);
}

TEST(audio_plan_random_and_modulator) {
    std::vector<AudioNodeInfo> nodes;
    nodes.push_back(node("SoundNodeModulator"));   // 0
    nodes.push_back(node("SoundNodeRandom"));      // 1
    nodes.push_back(node("SoundNodeWave"));        // 2
    nodes.push_back(node("SoundNodeWave"));        // 3
    nodes[0].children = {1};
    nodes[0].volume_min = 0.5f;
    nodes[0].volume_max = 0.5f;
    nodes[0].pitch_min = 1.0f;
    nodes[0].pitch_max = 1.0f;
    nodes[1].children = {2, 3};
    nodes[1].weights = {0.0f, 1.0f};
    nodes[2].wave_package = "P";
    nodes[2].wave_object = "a";
    nodes[3].wave_package = "P";
    nodes[3].wave_object = "b";
    AudioCueInfo cue = cue_with(nodes);
    std::map<std::string, AudioAsset> assets;
    assets["P|a"] = make_asset("P", "a", 22050, 1, 2205);
    assets["P|b"] = make_asset("P", "b", 22050, 1, 4410);
    AudioRandom rng(3);
    AudioPlan plan;
    std::string why;
    CHECK(audio_plan_build(cue, lookup_of(assets), &rng, nullptr, &plan, &why));
    CHECK_EQ(int(plan.leaves.size()), 1);
    CHECK(plan.leaves[0].asset_key == "P|b");
    CHECK(std::fabs(double(plan.leaves[0].volume) - 0.5) < 1e-5);
    CHECK(std::fabs(double(plan.duration) - 0.2) < 1e-3);
}

TEST(audio_plan_mixer_and_concatenator) {
    std::vector<AudioNodeInfo> nodes;
    nodes.push_back(node("SoundNodeMixer"));       // 0, children 1 and 2
    nodes.push_back(node("SoundNodeWave"));        // 1
    nodes.push_back(node("SoundNodeConcatenator"));// 2, children 3 then 4
    nodes.push_back(node("SoundNodeWave"));        // 3
    nodes.push_back(node("SoundNodeWave"));        // 4
    nodes[0].children = {1, 2};
    nodes[0].input_volume = {0.5f, 1.0f};
    nodes[1].wave_package = "P";
    nodes[1].wave_object = "a";
    nodes[2].children = {3, 4};
    nodes[3].wave_package = "P";
    nodes[3].wave_object = "b";
    nodes[4].wave_package = "P";
    nodes[4].wave_object = "c";
    AudioCueInfo cue = cue_with(nodes);
    std::map<std::string, AudioAsset> assets;
    assets["P|a"] = make_asset("P", "a", 22050, 1, 2205);   // 0.1 s
    assets["P|b"] = make_asset("P", "b", 22050, 1, 4410);   // 0.2 s
    assets["P|c"] = make_asset("P", "c", 22050, 1, 2205);   // 0.1 s
    AudioRandom rng(4);
    AudioPlan plan;
    CHECK(audio_plan_build(cue, lookup_of(assets), &rng, nullptr, &plan, nullptr));
    CHECK_EQ(int(plan.leaves.size()), 3);
    // Mixer child 1 at t=0 with 0.5; concatenator child b at t=0, c at 0.2.
    CHECK(plan.leaves[0].asset_key == "P|a");
    CHECK(std::fabs(double(plan.leaves[0].volume) - 0.5) < 1e-5);
    CHECK(plan.leaves[1].asset_key == "P|b");
    CHECK(std::fabs(double(plan.leaves[1].delay) - 0.0) < 1e-5);
    CHECK(plan.leaves[2].asset_key == "P|c");
    CHECK(std::fabs(double(plan.leaves[2].delay) - 0.2) < 1e-3);
    CHECK(std::fabs(double(plan.duration) - 0.3) < 1e-3);
}

TEST(audio_plan_looping_and_delay) {
    std::vector<AudioNodeInfo> nodes;
    nodes.push_back(node("SoundNodeLooping"));  // 0
    nodes.push_back(node("SoundNodeDelay"));    // 1
    nodes.push_back(node("SoundNodeWave"));     // 2
    nodes[0].children = {1};
    nodes[0].loop_indefinitely = true;
    nodes[1].children = {2};
    nodes[1].delay_min = 0.05f;
    nodes[1].delay_max = 0.05f;
    nodes[2].wave_package = "P";
    nodes[2].wave_object = "a";
    AudioCueInfo cue = cue_with(nodes);
    std::map<std::string, AudioAsset> assets;
    assets["P|a"] = make_asset("P", "a", 22050, 1, 2205);
    AudioRandom rng(5);
    AudioPlan plan;
    CHECK(audio_plan_build(cue, lookup_of(assets), &rng, nullptr, &plan, nullptr));
    CHECK_EQ(int(plan.leaves.size()), 1);
    CHECK_EQ(int(plan.leaves[0].loop_count), 0);
    CHECK(std::fabs(double(plan.leaves[0].delay) - 0.05) < 1e-5);
}

TEST(audio_mixer_plays_and_finishes) {
    const int rate = 22050;
    const uint32_t frames = 2205;  // 0.1 s
    std::vector<int16_t> pcm = tone(rate, frames, 1, 440.0, 12000);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 1, &enc));
    AudioAsset asset = make_asset("P", "tone", rate, 1, frames);
    AudioMixer mixer;
    mixer.set_output_rate(48000);
    mixer.add_asset(asset, enc);
    std::vector<AudioMixer::Event> events;
    mixer.set_event_sink([&](const AudioMixer::Event& e) { events.push_back(e); });
    AudioPlan plan;
    AudioLeaf leaf;
    leaf.asset_key = asset.key();
    plan.leaves.push_back(leaf);
    const uint32_t id = mixer.play(plan, "cue", "Ambient", nullptr, 1.0f, 1.0f);
    CHECK(id != 0);
    CHECK(mixer.playing(id));
    mixer.tick(0.2f);
    CHECK(!mixer.playing(id));
    bool started = false, finished = false;
    for (const auto& e : events) {
        if (e.kind == AudioMixer::Event::Kind::Start) started = true;
        if (e.kind == AudioMixer::Event::Kind::Finish && e.leaf < 0) finished = true;
    }
    CHECK(started);
    CHECK(finished);
    double rms = 0;
    for (int16_t s : mixer.block()) rms += double(s) * double(s);
    rms = std::sqrt(rms / double(mixer.block().size())) / 32768.0;
    CHECK(rms > 0.01);
    CHECK_EQ(int(mixer.block().size()), int(0.2 * 48000 * 2));
}

TEST(audio_mixer_fade_and_stop) {
    const uint32_t frames = 4410;
    std::vector<int16_t> pcm = tone(22050, frames, 1, 220.0, 8000);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 1, &enc));
    AudioAsset asset = make_asset("P", "tone", 22050, 1, frames);
    AudioMixer mixer;
    mixer.add_asset(asset, enc);
    int stops = 0, finishes = 0;
    mixer.set_event_sink([&](const AudioMixer::Event& e) {
        if (e.kind == AudioMixer::Event::Kind::Stop) ++stops;
        if (e.kind == AudioMixer::Event::Kind::Finish && e.leaf < 0) ++finishes;
    });
    AudioPlan plan;
    plan.leaves.push_back(AudioLeaf{asset.key()});
    const uint32_t id = mixer.play(plan, "cue", "Default", nullptr, 1.0f, 1.0f);
    mixer.tick(0.02f);
    mixer.fade(id, 0.02f, 0.0f);
    mixer.tick(0.05f);
    CHECK(!mixer.playing(id));
    CHECK(finishes >= 1);
    const uint32_t id2 = mixer.play(plan, "cue2", "Default", nullptr, 1.0f, 1.0f);
    mixer.stop(id2);
    CHECK(stops >= 1);
    CHECK(!mixer.playing(id2));
}

TEST(audio_wav_roundtrip) {
    std::vector<int16_t> pcm(4800 * 2);
    for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = int16_t((int(i) * 37) % 20000 - 10000);
    const std::string path = "audio-test.wav";
    CHECK(audio_write_wav_samples(path, pcm.data(), 4800, 48000, 2));
    std::vector<int16_t> back;
    int rate = 0, channels = 0;
    std::string error;
    CHECK(audio_read_wav(path, &back, &rate, &channels, &error));
    CHECK_EQ(rate, 48000);
    CHECK_EQ(channels, 2);
    CHECK_EQ(int(back.size()), int(pcm.size()));
    for (size_t i = 0; i < pcm.size(); ++i) CHECK_EQ(int(back[i]), int(pcm[i]));
    std::remove(path.c_str());
}

TEST(audio_capture_and_instance_volume) {
    const uint32_t frames = 2205;
    std::vector<int16_t> pcm = tone(22050, frames, 1, 300.0, 9000);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 1, &enc));
    AudioAsset asset = make_asset("P", "tone", 22050, 1, frames);
    AudioMixer mixer;
    mixer.add_asset(asset, enc);
    mixer.set_capture(true);
    AudioPlan plan;
    plan.leaves.push_back(AudioLeaf{asset.key()});
    const uint32_t id = mixer.play(plan, "cue", "Default", nullptr, 0.8f, 1.0f);
    mixer.tick(0.05f);
    CHECK_EQ(int(mixer.captured().size()), int(mixer.block().size()));
    CHECK(std::fabs(double(mixer.instance_volume(id)) - 0.8) < 1e-5);
    mixer.adjust_volume(id, 0.0f, 0.4f);
    CHECK(std::fabs(double(mixer.instance_volume(id)) - 0.4) < 1e-5);
}
