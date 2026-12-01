#pragma once
#include "collision.h"
#include <map>
#include <memory>
#include <string>
#include <vector>
namespace amr {
// Depth-one immutable payload worker. All methods except the private worker
// run on the game owner. It never sees World/VM/Linker/NameTable pointers.
class AsyncLevelLoader {
public:
    static constexpr size_t kBudget = 32u * 1024u * 1024u;
    struct Result {
        std::unique_ptr<CollisionGeometry> geometry;
        std::vector<std::string> sources;
        std::string error;
        uint64_t request_us=0, start_us=0, finish_us=0, take_us=0, idle_us=0, overlap_us=0, busy_declines=0;
        uint64_t prepare_us = 0, wait_us = 0;
        CollisionGeometry::LevelPrepareCost cost;
    };
    AsyncLevelLoader(const std::string& directory, const std::string& package_dir,
                     const std::string& coalesced, const std::string& pack_id, unsigned format = 1);
    ~AsyncLevelLoader();
    bool prefetch(const std::string& level, bool demand = false);
    Result take(const std::string& level);
    void cancel(const std::string& level);
    const std::string& error() const { return error_; }
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::map<std::string, std::pair<std::string, size_t>> entries_;
    std::string error_;
};
}
