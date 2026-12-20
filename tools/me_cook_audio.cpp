#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/audio_data.h"
#include "core/audio_runtime.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/streaming.h"
#include "core/world.h"

#define STB_VORBIS_HEADER_ONLY
#include "../third_party/stb_vorbis.c"

namespace fs = std::filesystem;
using namespace amr;

namespace {

struct Options {
    fs::path root, output, loc, levels, plain;
    bool packed = true, native_rate = false;
    std::vector<std::string> languages;
};

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

std::vector<uint8_t> read_bytes(const fs::path& path) {
    const auto size = fs::file_size(path);
    require(size && size <= INT32_MAX, "invalid file size: " + path.string());
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    std::ifstream file(path, std::ios::binary);
    require(bool(file.read(reinterpret_cast<char*>(bytes.data()), bytes.size())), "read " + path.string());
    return bytes;
}

void write_bytes(const fs::path& path, const void* data, size_t size) {
    std::ofstream file(path, std::ios::binary);
    file.write(static_cast<const char*>(data), size);
    file.close();
    require(bool(file), "write " + path.string());
}

std::vector<int16_t> decode(const Package& pkg, const AudioWaveInfo& wave) {
    const std::string label = wave.package + "." + wave.path;
    require(wave.payload_bytes && wave.payload_bytes <= INT32_MAX && wave.channels > 0 &&
            wave.channels <= 2 && wave.sample_rate > 0, label + ": invalid format");
    std::vector<uint8_t> bytes(wave.payload_bytes);
    require(pkg.read_range(wave.payload_offset, bytes.data(), bytes.size()), label + ": short payload");
    std::vector<int16_t> pcm;
    if (wave.codec == AudioCodec::Pcm16) {
        pcm.resize(bytes.size() / 2);
        for (size_t i = 0; i < pcm.size(); ++i)
            pcm[i] = int16_t(bytes[2 * i] | (uint16_t(bytes[2 * i + 1]) << 8));
    } else {
        require(wave.codec == AudioCodec::OggVorbis, label + ": unknown codec");
        int error = 0;
        std::unique_ptr<stb_vorbis, decltype(&stb_vorbis_close)> stream(
            stb_vorbis_open_memory(bytes.data(), int(bytes.size()), &error, nullptr), stb_vorbis_close);
        require(bool(stream), label + ": Vorbis open error " + std::to_string(error));
        const auto info = stb_vorbis_get_info(stream.get());
        const auto frames = stb_vorbis_stream_length_in_samples(stream.get());
        require(info.channels == wave.channels && info.sample_rate == unsigned(wave.sample_rate) &&
                frames && frames <= unsigned(INT32_MAX / wave.channels) &&
                (!wave.raw_pcm_bytes || uint64_t(frames) * wave.channels * 2 == unsigned(wave.raw_pcm_bytes)),
                label + ": Vorbis/tag mismatch");
        pcm.resize(size_t(frames) * wave.channels);
        const int got = stb_vorbis_get_samples_short_interleaved(stream.get(), wave.channels,
                                                                  pcm.data(), int(pcm.size()));
        require(got == int(frames) && !stb_vorbis_get_error(stream.get()),
                label + ": decoded " + std::to_string(got) + "/" + std::to_string(frames));
    }
    require(!pcm.empty() && pcm.size() % wave.channels == 0, label + ": no complete frames");
    return pcm;
}

struct Totals {
    uint64_t bytes = 0, resident = 0, largest = 0;
    size_t files = 0, subtitles = 0, spoken = 0;
    double seconds = 0, sp00_seconds = 0;
    std::map<std::pair<int, int>, int> formats;
};

// Offline 24 kHz voice/effect profile. A windowed sinc low pass before
// decimation keeps high frequency content from aliasing into the voice band.
void resample_mono(AudioWaveInfo& w, std::vector<int16_t>& pcm) {
    constexpr int target = 24000, radius = 24, phases = 320;
    constexpr double pi = 3.141592653589793;
    if (w.channels != 1 || w.sample_rate == target ||
        (w.category != "sfx" && w.category != "dialogue")) return;
    const double cutoff = 0.94 * std::min(1., double(target) / w.sample_rate);
    static std::map<int, std::vector<float>> tables;
    auto& taps = tables[w.sample_rate];
    if (taps.empty()) {
        for (int j = 0; j < phases; ++j) {
            double sum = 0;
            for (int k = 1-radius; k <= radius; ++k) {
                const double x = pi * (k - double(j)/phases);
                const double sinc = x == 0 ? cutoff : std::sin(x*cutoff)/x;
                const double tap = sinc * (0.5 + 0.5 * std::cos(x/radius));
                taps.push_back(float(tap));
                sum += tap;
            }
            for (size_t i = taps.size()-2*radius; i < taps.size(); ++i) taps[i] /= sum;
        }
    }
    const auto scale = [&](uint32_t n) {
        return uint32_t((uint64_t(n)*target + w.sample_rate/2) / w.sample_rate);
    };
    std::vector<int16_t> dst(std::max(1u, scale(w.pcm_frames)));
    for (size_t i = 0; i < dst.size(); ++i) {
        const uint64_t t = i * w.sample_rate;
        const int base = int(t / target);
        const auto* tap = taps.data() + (t % target * phases / target) * 2 * radius;
        double sample = 0;
        for (int k = 1-radius; k <= radius; ++k)
            sample += *tap++ * pcm[std::clamp(base+k, 0, int(pcm.size())-1)];
        dst[i] = int16_t(std::clamp(std::lround(sample), -32768L, 32767L));
    }
    const auto end = scale(w.xma.loop_begin + w.xma.loop_length);
    w.xma.loop_begin = scale(w.xma.loop_begin);
    w.xma.loop_length = end - w.xma.loop_begin;
    w.sample_rate = target;
    w.pcm_frames = uint32_t(dst.size());
    pcm.swap(dst);
}

Totals convert(const fs::path& dir, const Linker& lk, AudioInventory& inv, const Options& options) {
    fs::create_directories(dir);
    std::vector<AudioAsset> rows;
    std::vector<uint8_t> payload;
    std::map<std::string, uint32_t> offsets;
    std::map<std::string, const Package*> sources;
    for (const auto& p : lk.packages()) sources.emplace(p->name(), p.get());
    // The same forced export can be embedded in several sublevels. Share
    // identical ADPCM on disk but keep every package/object key in the index.
    std::map<std::vector<uint8_t>, std::string> files;
    std::string manifest = audio_manifest_header();
    Totals total;
    for (auto& w : inv.waves) {
        auto pcm = decode(*sources.at(w.package), w);
        w.pcm_frames = uint32_t(pcm.size() / w.channels);
        audio_cook_channels(w, pcm);
        if (!options.native_rate) resample_mono(w, pcm);
        require(w.subtitles.size() == size_t(w.subtitle_count), w.path + ": missing subtitle data");
        std::vector<uint8_t> encoded;
        require(ima_encode(pcm.data(), w.pcm_frames, w.channels, &encoded) &&
                encoded.size() == ima_encoded_size(w.pcm_frames, w.channels), w.path + ": IMA encode");
        total.subtitles += w.subtitles.size();
        total.spoken += !w.spoken_text.empty();
        const double seconds = double(w.pcm_frames) / w.sample_rate;
        total.seconds += seconds;
        if (w.package != "A_M_Menu") total.sp00_seconds += seconds;
        ++total.formats[{w.sample_rate, w.channels}];
        total.resident += encoded.size();
        total.largest = std::max(total.largest, uint64_t(encoded.size()));
        auto [it, added] = files.try_emplace(std::move(encoded));
        const auto& data = it->first;
        auto& file = it->second;
        if (added) {
            const size_t id = total.files++;
            char relative[64];
            std::snprintf(relative, sizeof relative, "files/%03zu/%03zu.ima", id / 128, id % 128);
            file = relative;
            if (options.packed) {
                offsets[file] = uint32_t(payload.size());
                payload.insert(payload.end(), data.begin(), data.end());
            } else {
                if (id % 128 == 0) fs::create_directories((dir / file).parent_path());
                write_bytes(dir / file, data.data(), data.size());
                require(read_bytes(dir / file) == data, file + ": IMA readback failed");
            }
            total.bytes += data.size();
        }
        if (options.packed) {
            rows.push_back({w.package, w.path, "ima", {}, w.category, w.sample_rate, w.channels,
                            w.pcm_frames, uint32_t(data.size()), w.xma.loop_begin, w.xma.loop_length,
                            w.volume, w.pitch, offsets.at(file)});
            continue;
        }
        const auto line = audio_manifest_line(w, "ima", w.category, file, uint32_t(data.size()));
        require(!line.empty() && line.back() == '\n', w.path + ": truncated manifest line");
        manifest += line;
    }
    if (options.packed) {
        const auto path = (dir / "audio.vap").string();
        require(audio_write_bank(path, rows, inv.cues, payload), "cannot write " + path);
        std::string error;
        auto bank = AudioBank::open(path, error);
        require(bank && bank->size() == rows.size(), "bank readback: " + error);
        for (const auto& row : rows) {
            AudioAsset asset;
            std::vector<uint8_t> data;
            require(bank->find(row.key(), &asset) && bank->read(asset, data) &&
                    data.size() == row.bytes && std::equal(data.begin(), data.end(), payload.begin()+row.offset),
                    "bad VAP1 wave " + row.key());
        }
        total.bytes = fs::file_size(path);
        // Existing SP01 scene switching checks this path before opening the bank.
        manifest = "# VAP1 audio.vap\n";
    }
    write_bytes(dir / "audio-manifest.txt", manifest.data(), manifest.size());
    total.bytes += manifest.size();
    return total;
}

uint64_t verify(const fs::path& dir, MeRuntime& runtime, World& world,
                const AudioInventory& inv, std::ostream& report) {
    auto& lk = runtime.linker;
    for (const auto& pkg : lk.packages()) pkg->release_bytes();
    size_t samples = 0, nonzero = 0;
    int peak = 0;
    uint64_t fingerprint = 0;
    AudioRuntime audio(lk, world, *runtime.vm);
    audio.set_output_sink([&](const int16_t* pcm, size_t frames) {
        samples += 2 * frames;
        for (size_t i = 0; i < 2 * frames; ++i) {
            nonzero += pcm[i] != 0;
            peak = std::max(peak, std::abs(int(pcm[i])));
            fingerprint = (fingerprint ^ uint16_t(pcm[i])) * 1099511628211ULL;
        }
    });
    AudioRuntimeOptions opts;
    opts.asset_dir = dir.string();
    std::string error;
    if (!audio.initialize(opts, &error)) throw std::runtime_error(error);
    require(audio.ready() && audio.stats().assets == inv.wave_objects &&
            audio.stats().assets_resident == inv.wave_objects, "manifest count/key mismatch");
    for (const auto& wave : inv.waves)
        require(audio.mixer().has_asset(wave.package + "|" + wave.path), "missing asset " + wave.path);

    // Live capture uses the original synthesized imports, not Linker::find
    // on the streamed LOC packages. Check every branch, not just RNG picks.
    const auto has_wave = [&](const AudioNodeInfo& n) {
        return audio.mixer().has_asset(n.wave_package + "|" + n.wave_object);
    };
    const Class* type = lk.find_class("Engine.SoundCue");
    int checked = 0;
    for (Object* o : lk.objects()) {
        if (!o || !o->package || !inv.cues_per_package.count(o->package->name()) || !o->is_a(type)) continue;
        AudioCueInfo live;
        require(audio_capture_cue(o, &live, has_wave), "cannot capture " + o->path());
        const auto* expected = inv.cue_by_path(live.package, live.path);
        require(expected && live.nodes.size() == expected->nodes.size(), "incomplete cue " + o->path());
        for (size_t i = 0; i < live.nodes.size(); ++i) {
            const auto& n = live.nodes[i];
            const auto& ref = expected->nodes[i];
            require(n.cls == ref.cls && n.children == ref.children, "different graph: " + o->path());
            if (n.cls == "SoundNodeWave")
                require(n.wave_package == ref.wave_package && n.wave_object == ref.wave_object && has_wave(n),
                        "unmapped " + n.path);
        }
        ++checked;
    }
    require(checked == inv.cue_objects, "incomplete live cue census");
    report << "AudioRuntime ready=1 live_cues=" << checked << " assets=" << audio.stats().assets << '\n';
    auto play = [&](const std::string& name, int seconds = 3) {
        auto* cue = audio.find_cue(name);
        require(cue != nullptr, "cue not found: " + name);
        const auto id = audio.play_director_cue(cue, 1.f, 1.f);
        require(id != 0, "cue did not start: " + name);
        samples = nonzero = peak = 0;
        fingerprint = 14695981039346656037ULL;
        for (int i = 0; i < seconds * 60; ++i) audio.tick(1.f / 60);
        audio.flush_output();
        require(samples == size_t(seconds) * 96000 && nonzero && !audio.stats().errors &&
                !audio.stats().output_failed, "silent/error: " + name);
        const uint64_t signature = fingerprint;
        report << "PCM " << name << " nonzero=" << nonzero << '/' << samples << " peak=" << peak
               << " fingerprint=" << std::hex << signature << std::dec << '\n';
        audio.stop_director_cue(id);
        nonzero = 0;
        audio.tick(1.f / 60);
        audio.flush_output();
        require(!audio.mixer().playing(id) && !nonzero, "cue did not drain: " + name);
        return signature;
    };
    play("A_Material_Footstep.MetalGantry._02_Female_FootStepWalk");
    play("A_Character_Effects.Movement.Vault");
    play("A_Ambience_Wind.Wind.WindHard");
    play("A_VO_SP00_CUE.Single.A_VO_SP00_Opening_1_1_Merc_Cue");
    // Hint 4 is byte-identical in FRA and INT. Hint 5 discriminates them.
    const std::string celeste = "A_VO_SP00_CUE.Single.A_VO_SP00_Hint_5_1_Celeste_Cue";
    const uint64_t voice = play(celeste, 9);
    const auto before = audio.stats().encoded_bytes;
    require(play(celeste, 9) == voice, "voice replay changed the PCM");
    require(audio.stats().encoded_bytes == before, "voice replay grew the cache");
    play("A_M_Menu.Menu.Menu");
    require(audio.stats().ima_blocks && !audio.stats().errors && !audio.stats().output_failed, "IMA mix failed");
    report << "mix_rate=48000 channels=2 ima_blocks=" << audio.stats().ima_blocks
           << " probe_cached_ima_bytes=" << audio.stats().encoded_bytes
           << " replay_cache_growth=0 errors=0 failures=0\n";
    audio.shutdown_output();
    return voice;
}

uint64_t cook(const Options& options, const std::string& lang, std::ostream& report) {
    const auto dir = options.output / lang;
    require(!fs::exists(dir), "expected a new language directory: " + dir.string());
    MeRuntime runtime;
    if (!options.levels.empty()) {
        auto levels = sp01::read_levels(options.levels.string());
        sp01::boot(runtime, options.root.string(), options.plain.string(), levels, lang);
        auto& lk = runtime.linker;
        World world(lk, *runtime.vm);
        Streaming assets(lk, *runtime.vm, world);
        auto localized = [&](const std::string& name) {
            return options.loc / (name + "_" + (lang == "INT" ? "int" : lang) + ".upk");
        };
        assets.set_loader([&](const std::string& name, std::string* error) {
            return Package::load(name, read_bytes(localized(name)), error);
        });
        auto sources = levels;
        sources.emplace_back("TdGame");
        for (const auto& level : levels) {
            const auto name = level + "_LOC";
            if (!fs::exists(localized(name))) continue;
            require(assets.load_asset_package(name), "cannot stream " + name);
            sources.push_back(name);
        }
        require(!assets.stats().tags_failed && sources.size() > levels.size()+1, "missing SP01 LOC");
        AudioInventory inv;
        std::string error;
        if (!audio_build_inventory(lk, sources, &inv, &error)) throw std::runtime_error(error);
        require(!inv.graph_missing && !inv.wave_problems, "incomplete SP01 audio graph");
        const auto total = convert(dir, lk, inv, options);
        report << lang << " waves=" << inv.wave_objects << " files=" << total.files
               << " disk_bytes=" << total.bytes << '\n';
        return 0;
    }
    require(runtime.boot(options.root.string(), lang, [](const auto& s) { std::puts(s.c_str()); },
                         MeRuntime::Use::OfflineCook), "SP00 boot failed");
    auto& lk = runtime.linker;
    World world(lk, *runtime.vm);
    Streaming assets(lk, *runtime.vm, world);
    const auto music = options.root / "game/TdGame/CookedPC/Audio/A_M_Menu.upk";
    assets.set_loader([&](const std::string& name, std::string* error) {
        // Use a language-neutral package name: the runtime imports only know
        // the originating map and forced-export path, not the chosen locale.
        auto path = name == "A_M_Menu" ? music : options.loc / (name + "_" + lang + ".upk");
        if (name != "A_M_Menu" && lang == "INT" && !fs::exists(path))
            path = options.loc / (name + "_int.upk");
        auto pkg = Package::load(name, read_bytes(path), error);
        require(bool(pkg), path.string() + ": " + *error);
        return pkg;
    });
    std::vector<std::string> levels{"TdGame"};
    for (const auto& pkg : lk.packages())
        if (!pkg->name().compare(0, 9, "Tutorial_")) levels.push_back(pkg->name());
    // No music group is exported by SP00. Use the game's real menu loop as
    // a separate music probe rather than assigning a track to the tutorial.
    for (const std::string name : {"Tutorial_p_LOC", "Tutorial_Aud_LOC", "A_M_Menu"}) {
        require(assets.load_asset_package(name), "cannot stream " + name);
        levels.push_back(name);
    }
    require(!assets.stats().tags_failed, "streamed audio tag failures");
    AudioInventory inv;
    std::string error;
    if (!audio_build_inventory(lk, levels, &inv, &error)) throw std::runtime_error(error);
    for (const auto& w : inv.waves) require(w.problem.empty(), w.package + "." + w.path + ": " + w.problem);
    require(!inv.graph_missing, "unresolved graph edges: " + std::to_string(inv.graph_missing));
    for (const auto& pkg : lk.packages()) {
        if (std::find(levels.begin(), levels.end(), pkg->name()) == levels.end()) continue;
        int waves = 0, cues = 0;
        for (size_t i = 0; i < pkg->exports().size(); ++i) {
            const auto cls = pkg->class_name_of_export(i);
            waves += cls == "SoundNodeWave";
            cues += cls == "SoundCue";
        }
        require(inv.waves_per_package[pkg->name()] == waves && inv.cues_per_package[pkg->name()] == cues,
                pkg->name() + ": incomplete export census");
    }
    report << "\n[" << lang << "]\n";
    for (const auto& name : levels)
        report << name << " cues=" << inv.cues_per_package[name] << " waves=" << inv.waves_per_package[name] << '\n';
    for (const auto& item : inv.cue_node_classes) report << item.first << '=' << item.second << '\n';
    for (const auto& item : inv.sound_classes) report << "class " << item.first << '=' << item.second << '\n';
    int empty = 0;
    for (const auto& cue : inv.cues) {
        if (!cue.waves.empty()) continue;
        ++empty;
        report << "no wave connected: " << cue.package << '.' << cue.path << '\n';
    }
    report << "cues=" << inv.cue_objects << " with_waves=" << inv.cue_objects - empty
           << " empty=" << empty << " nodes=" << inv.graph_nodes << " empty_slots=" << inv.empty_slots
           << " unresolved=" << inv.graph_missing << '\n';
    const auto total = convert(dir, lk, inv, options);
    report << "SP00+TdGame cues=" << inv.cue_objects - inv.cues_per_package["A_M_Menu"]
           << " waves=" << inv.wave_objects - inv.waves_per_package["A_M_Menu"]
           << " seconds=" << total.sp00_seconds << '\n';
    for (const auto& [format, count] : total.formats)
        report << "rate=" << format.first << " channels=" << format.second << " waves=" << count << '\n';
    report << "waves=" << inv.wave_objects << " vorbis=" << inv.codec_counts["vorbis"]
           << " pcm16=" << inv.codec_counts["pcm16"] << " subtitles=" << total.subtitles
           << " spoken_text=" << total.spoken << " seconds=" << total.seconds << '\n'
           << "ima_files=" << total.files << " disk_bytes=" << total.bytes << " MB=" << total.bytes / 1e6
           << " MiB=" << total.bytes / 1048576.0 << " max_cached_ima_bytes=" << total.resident
           << " largest_ima_bytes=" << total.largest << '\n';
    return verify(dir, runtime, world, inv, report);
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc < 3) {
        std::fprintf(stderr, "usage: me_cook_audio <data root> <output root> [--loc <expanded LOC dir>] "
                             "[--lang FRA|INT] ... [--levels <SP01 zone.levels>] [--plain <dir>] "
                             "[--format vap|loose] [--rate 24000|native]\n");
        return 2;
    }
    Options options;
    options.root = argv[1];
    options.output = argv[2];
    options.plain = options.loc = options.root / "plain";
    for (int i = 3; i < argc; ++i) {
        const std::string key = argv[i];
        require(i + 1 < argc, "missing value for " + key);
        const std::string value = argv[++i];
        if (key == "--levels") options.levels = value;
        else if (key == "--plain") options.plain = value;
        else if (key == "--format" && (value == "loose" || value == "vap")) options.packed = value == "vap";
        else if (key == "--rate" && (value == "24000" || value == "native")) options.native_rate = value == "native";
        else if (key == "--loc") options.loc = value;
        else if (key == "--lang" && (value == "FRA" || value == "INT")) options.languages.push_back(value);
        else throw std::runtime_error("invalid option: " + key + " " + value);
    }
    if (options.languages.empty()) options.languages = {"FRA", "INT"};
    std::ostringstream report;
    report << std::fixed << std::setprecision(6)
           << (options.levels.empty() ? "SP00 GOG 41238 / v536 lic43 / IMA ADPCM\n"
              "Includes TdGame shared exports and one separate menu music probe (A_M_Menu).\n" : "SP01 IMA ADPCM\n");
    std::map<std::string, uint64_t> voices;
    for (const auto& lang : options.languages) voices[lang] = cook(options, lang, report);
    if (options.levels.empty() && voices.size() == 2) {
        require(voices["FRA"] != voices["INT"], "FRA and INT produced identical Hint 5 PCM");
        report << "\nFRA/INT Celeste PCM differs: yes\n";
    }
    const auto text = report.str();
    write_bytes(options.output / "report.txt", text.data(), text.size());
    std::fputs(text.c_str(), stdout);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_cook_audio: %s\n", e.what());
    return 1;
}
