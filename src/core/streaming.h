// Level streaming: WorldInfo.StreamingLevels, LevelStreamingVolume coverage
// and the Kismet actions that request a sublevel.
//
// The engine's order (docs/STREAMING.md has the evidence):
//   - a ULevelStreaming wants its package loaded when a LevelStreamingVolume
//     that contains the view location says so, or when Kismet calls
//     ULevelStreaming::SetShouldBeLoaded on it;
//   - UWorld::UpdateLevelStreaming requests the package from the loader,
//     ULevelStreaming::SetLoaded builds its ULevel and its actors join the
//     world (RouteBeginPlay), and ULevelStreaming::SetShouldBeVisible makes
//     the level visible once it is loaded;
//   - SeqAct_MultiLevelStreaming / SeqAct_LevelStreaming /
//     SeqAct_WaitForLevelsVisible are latent until every level they name is
//     loaded (and visible, for bMakeVisibleAfterLoad), then fire their output.
//
// The host and the Vita load the package synchronously on the request frame
// (Package::load_file, the same linker and tagged-property instantiation as the
// startup packages); the divergence is logged. Unloading is not implemented:
// the first 900 frames never leave the starting volumes (docs/STREAMING.md).
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "linker.h"
#include "vm.h"

namespace amr {

class World;
class Package;

// The pure state machine, without packages or objects. Unit tests drive it.
class StreamingState {
public:
    struct Level {
        std::string name;     // the streaming level key (the PackageName)
        std::string package;  // package to load
        bool loaded = false;
        bool visible = false;
        bool pending = false;  // a load is in flight
        bool failed = false;
        bool initial = false;  // loaded with the map, never unloaded
        bool kismet_load = false;
        bool kismet_visible = false;
        bool volume_load = false;
        bool volume_visible = false;
    };
    enum class ActionKind { kLoad, kShow, kHide };
    struct Action {
        size_t index = 0;
        ActionKind kind = ActionKind::kLoad;
    };

    // Registers a level. `initial` marks the levels the map loaded before the
    // first frame (they start loaded and visible).
    size_t add_level(const std::string& name, const std::string& package, bool initial = false);
    // Kismet request: SetShouldBeLoaded, plus SetShouldBeVisible when visible.
    bool request(const std::string& name, bool visible);
    // Clears a Kismet request (no unload yet; the volume state can keep it).
    bool release_request(const std::string& name);
    // Per-frame volume coverage. clear_volume_requests() runs first.
    void clear_volume_requests();
    bool volume_request(const std::string& name, bool load, bool visible);

    // Computes the desired flags and returns the transitions the caller must
    // perform. kLoad leaves the level pending until loaded()/failed().
    std::vector<Action> update();
    void loaded(size_t index);
    void failed(size_t index);

    bool is_loaded(const std::string& name) const;
    bool is_visible(const std::string& name) const;
    bool wants_loaded(const std::string& name) const;
    bool wants_visible(const std::string& name) const;
    bool all_loaded(const std::vector<std::string>& names) const;
    bool all_visible(const std::vector<std::string>& names) const;
    bool any_failed(const std::vector<std::string>& names) const;
    const Level* find(const std::string& name) const;
    size_t size() const { return levels_.size(); }
    const std::vector<Level>& levels() const { return levels_; }

private:
    std::vector<Level> levels_;
    std::map<std::string, size_t> by_name_;
};

struct StreamingEvent {
    int frame = 0;
    std::string level;    // the streaming level's PackageName
    std::string package;
    bool loaded = false;
    bool visible = false;
    size_t actors = 0;    // live actors after the change
};

struct StreamingStats {
    int levels = 0;
    int initial = 0;
    int loaded = 0;
    int failed = 0;
    int requests = 0;
    int events = 0;
    int actors_added = 0;
    int objects = 0;
    int tags_parsed = 0;
    int tags_failed = 0;
    uint64_t file_bytes = 0;
    uint64_t bytes_read = 0;
    uint64_t export_bytes = 0;
};

class Streaming {
public:
    Streaming(Linker& lk, Vm& vm, World& world);
    ~Streaming();

    // A package loader: the scenario supplies the platform's load_package call.
    using Loader =
        std::function<std::unique_ptr<Package>(const std::string& name, std::string* error)>;

    void set_loader(Loader loader) { loader_ = std::move(loader); }
    void set_release_packages(bool on) { release_packages_ = on; }
    // Frees the export bodies of every linked package and closes its file. The
    // collision build is the last reader of the cooked native tails, so the
    // scenario calls this right after it; levels that load later are released
    // as soon as they are adopted.
    void release_package_bytes();
    void set_event_sink(std::function<void(const StreamingEvent&)> sink) {
        sink_ = std::move(sink);
    }

    // Reads WorldInfo.StreamingLevels and every LevelStreamingVolume, and marks
    // the streaming levels whose package is one of `startup_levels` as loaded
    // (the map already adopted their actors).
    bool initialize(const std::vector<std::string>& startup_levels, std::string* err);

    // Frame 0 before World::begin_play routes BeginPlay: applies the starting
    // volume coverage and loads what it requests.
    void level_start();
    // The packages loaded by level_start plus the startup level packages; the
    // scenario builds the collision world from this list once.
    std::vector<std::string> loaded_levels() const;
    // One frame before the actor ticks: volume coverage from the view location,
    // pending loads, visibility transitions and the streaming-level flags.
    void tick(int frame);
    void set_view_location(const Vec3& loc);
    // Kismet entries.
    bool request(const std::string& name, bool visible, bool count = true);
    bool release_request(const std::string& name);
    bool level_loaded(const std::string& name) const;
    bool level_visible(const std::string& name) const;
    bool all_loaded(const std::vector<std::string>& names) const;
    bool all_visible(const std::vector<std::string>& names) const;
    bool any_failed(const std::vector<std::string>& names) const;
    bool has_level(const std::string& name) const;

    const StreamingStats& stats() const { return stats_; }
    // Re-reads the loaded packages' read accounting after the collision
    // rebuilds (which read their native tails).
    void refresh_read_stats();
    const StreamingState& state() const { return state_; }
    void print_summary() const;
    const std::vector<std::string>& log() const { return log_; }

private:
    struct Volume {
        Object* actor = nullptr;
        std::vector<std::string> levels;
        // Local-space convex half-spaces: W + Nx*X + Ny*Y + Nz*Z <= 0 inside.
        struct Plane {
            float w = 0.f;
            float n[3] = {0.f, 0.f, 0.f};
        };
        std::vector<Plane> planes;
        Vec3 location{0.f, 0.f, 0.f};
        Rot3 rotation{0, 0, 0};
        float scale = 1.f;
        uint8_t usage = 0;
        bool disabled = false;
        bool enabled = false;
        bool has_geometry = false;
    };

    struct LevelObject {
        Object* streaming = nullptr;  // the Engine.LevelStreaming object
        Object* level = nullptr;      // Engine.Level once loaded
    };

    void bind();
    bool read_levels(const std::set<std::string>& startup, std::string* err);
    void read_volumes();
    void load_level(size_t index);
    void apply_visibility(size_t index, bool visible);
    void write_flags(size_t index);
    void emit(int frame, size_t index, bool loaded, bool visible);
    Vec3 view_location() const;
    bool point_in_volume(const Volume& v, const Vec3& p) const;
    void note(const std::string& text);
    Object* find_object(const std::string& path) const;

    Linker& lk_;
    Vm& vm_;
    World& world_;
    Loader loader_;
    bool release_packages_ = false;
    bool release_after_load_ = false;
    bool initialized_ = false;
    bool level_started_ = false;
    int frame_ = 0;
    Vec3 view_{0.f, 0.f, 0.f};
    bool view_override_ = false;

    StreamingState state_;
    std::map<std::string, LevelObject> objects_;
    std::map<std::string, std::string> package_of_;
    std::vector<std::string> startup_levels_;
    std::set<std::string> startup_packages_;
    std::vector<Volume> volumes_;
    StreamingStats stats_;
    std::vector<std::string> log_;
    std::function<void(const StreamingEvent&)> sink_;

    // Property offsets read once from the engine classes.
    struct Refs {
        Property* package_name = nullptr;
        Property* loaded_level = nullptr;
        Property* should_load = nullptr;
        Property* should_visible = nullptr;
        Property* is_visible = nullptr;
        Property* load_pending = nullptr;
        Property* unload_pending = nullptr;
        Property* should_block = nullptr;
        Property* requested_unload = nullptr;
        Property* streaming_levels = nullptr;
        Property* b_disabled = nullptr;
        Property* streaming_usage = nullptr;
        Property* collision_component = nullptr;
        Property* brush_agg_geom = nullptr;
        Property* convex_elems = nullptr;
        Property* face_plane = nullptr;
        Property* editor_volumes = nullptr;
    } refs_;
};

// Host hooks, the same shape as the Kismet ones: the scenario creates the
// instance, World::begin_play calls streaming_level_start, World::tick calls
// streaming_tick and the Kismet natives reach streaming_instance().
void register_streaming(Vm& vm, World& world, Streaming::Loader loader, bool release_packages);
Streaming* streaming_instance();
void streaming_level_start();
void streaming_tick(int frame);
void streaming_print_summary();

}  // namespace amr
