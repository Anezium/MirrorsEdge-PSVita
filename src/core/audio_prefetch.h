#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace amr {

class AudioBank;
struct AudioAsset;

// Optional, one-shot IMA reads. Only the scenario owner calls this interface.
// The worker has no world, mixer or script references.
class AudioPrefetch {
public:
    // Returns null without starting a thread for a missing or invalid W1 plan.
    static std::shared_ptr<AudioPrefetch> start(const std::string& directory);
    // A VAP1 plan shares the already open file. Storage is reserved before
    // launch and transferred to the mixer on first use.
    static std::shared_ptr<AudioPrefetch> start_bank(std::shared_ptr<AudioBank> bank,
                                                     std::vector<AudioAsset> assets);
    uint32_t reserved() const;
    ~AudioPrefetch();
    AudioPrefetch(const AudioPrefetch&) = delete;
    AudioPrefetch& operator=(const AudioPrefetch&) = delete;

    // Never waits for a read. On a miss, leave output untouched and let the
    // normal loader open the asset. A successful transfer consumes the entry.
    bool take(const std::string& path, uint32_t bytes, std::vector<uint8_t>& output);
    void discard();
    bool finished() const;
    std::string summary() const;

private:
    struct Impl;
    explicit AudioPrefetch(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace amr
