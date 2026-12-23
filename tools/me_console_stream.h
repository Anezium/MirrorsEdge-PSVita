#pragma once
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>

#include "core/me_sp01.h"
#include "core/streaming.h"
#include "vita/present_timing.h"

namespace amr {

// Streams as slowly as the console did, on any host and the same each time.
// ME_STREAM_CONSOLE names a file of tools/console_stream_model.py. The figures
// follow the checkpoints, not the frame number: a door that opens sooner moves
// the rest of the route.
class ConsoleStream {
    std::shared_ptr<StreamModel> model_;
    std::map<std::string, int> marks_;
    struct Left { unsigned us; float late; };
    std::map<int, Left> free_;
    std::string checkpoint_;
    int since_ = 0;
    float late_ = 0;

public:
    explicit ConsoleStream(const char* path) {
        if (!path || !*path) return;
        std::ifstream file(path);
        model_ = std::make_shared<StreamModel>();
        for (std::string line; std::getline(file, line);) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line);
            std::string kind, name;
            row >> kind >> name;
            if (kind == "record") row >> model_->record_us[name];
            else if (kind == "reader") row >> model_->reader[name].bodies >> model_->reader[name].meshes;
            else if (kind == "mark") row >> marks_[name];
            else if (kind == "free") row >> free_[std::stoi(name)].us >> free_[std::stoi(name)].late;
            else row.setstate(std::ios::failbit);
            if (!row) throw std::runtime_error("console stream figures: " + line);
        }
        if (model_->record_us.empty() || model_->reader.empty() || marks_.empty() || free_.empty())
            throw std::runtime_error(std::string("console stream figures: incomplete ") + path);
    }
    explicit operator bool() const { return bool(model_); }

    // Before each game tick, as the console's frame does.
    void frame(sp01::Session& story, int frame) {
        if (!model_) return;
        auto& stream = *story.streaming;
        stream.simulate(model_);
        if (story.active_checkpoint() != checkpoint_) {
            checkpoint_ = story.active_checkpoint();
            since_ = frame;
        }
        unsigned free = 18000;
        float late = 0;
        const auto mark = marks_.find(checkpoint_);
        if (!story.awaits_levels() && mark != marks_.end()) {
            int tick = mark->second + frame - since_;
            for (const auto& other : marks_)  // stay before the next checkpoint
                if (other.second > mark->second) tick = std::min(tick, other.second - 1);
            const auto after = free_.upper_bound(tick);
            const auto& left = (after == free_.begin() ? after : std::prev(after))->second;
            free = left.us;
            late = left.late;
        }
        // The frame's own rule, fed with the time that the console had left.
        vita::ArrivalBudget budget;
        budget.sample(30333 - std::min(30333u, free), 0);
        stream.set_slice_time(budget.target_us);
        // src/vita/scene_app.cpp: nothing is prepared after a tick above 40 ms.
        late_ += late;
        stream.set_preparation_units(late_ >= 1 ? 0 : 128);
        if (late_ >= 1) late_ -= 1;
    }
};

}  // namespace amr
