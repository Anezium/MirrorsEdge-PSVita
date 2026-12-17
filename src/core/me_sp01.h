#pragma once

#include <iosfwd>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "me_runtime.h"
#include "me_world.h"
#include "streaming.h"

namespace amr::sp01 {
using Levels = std::vector<std::string>;

Levels parse_levels(std::istream& stream);
Levels read_levels(const std::string& file);
Levels packages(const Levels& levels);
void boot(MeRuntime& rt, const std::string& data, const std::string& plain,
          const Levels& levels, const std::string& language);
Object* checkpoint(World& world, const std::string& name);
Levels restore_levels(World& world, Object* start);

struct StoryState : MeNativeState {
    Object* client = nullptr;
    Object* data = nullptr;
    Object* manager = nullptr;
};

class Session {
public:
    explicit Session(MeRuntime& runtime);
    ~Session();
    void prepare(const Levels& levels, const std::string& root);
    GameStartup start();
    bool tick(const PadSample& pad);
    bool player_view(PlayerCameraPOV& view, std::string& error) const;
    float near_clip() const { return state_.near_clip; }

    MeWorld scene;
    std::unique_ptr<Streaming> streaming;
    std::vector<StreamingEvent> changes;
    std::vector<std::pair<int, int>> actions;
    std::string active_checkpoint() const;

private:
    MeRuntime& runtime_;
    bool previous_extent_;
    std::string root_;
    LevelCollisionSourceHashes hashes_;
    StoryState state_;
    MeParkourInput input_;
    std::unique_ptr<MeParkourInput> pt2_input_;
    uint32_t held_ = 0;
    std::unique_ptr<LocalPlayer> player_;
    void stream_changed(const StreamingEvent& change);
    void load_collision(const std::string& level, const std::string& directory);
    void select_checkpoint(Object* start);
};
}  // namespace amr::sp01
