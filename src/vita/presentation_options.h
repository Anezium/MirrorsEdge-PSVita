#pragma once
#include <string>

namespace amr { namespace vita {
// Queue restores the pre-CS CPU wait placement. Both modes retain the CS
// final-scene fragment sync and update-relative callback wait for scanout safety.
struct PresentationOptions {
    enum class Sync { Queue, Gpu };
    enum class Log { Deferred, Immediate, Summary };
    Sync sync = Sync::Queue;
    Log log = Log::Summary;
    bool set(const std::string& key, const std::string& value) {
        if (key == "present_sync") {
            if (value == "queue") sync = Sync::Queue;
            else if (value == "gpu") sync = Sync::Gpu;
            else return false;
        } else if (key == "present_log") {
            if (value == "deferred") log = Log::Deferred;
            else if (value == "immediate") log = Log::Immediate;
            else if (value == "summary") log = Log::Summary;
            else return false;
        } else return false;
        return true;
    }
    const char* sync_name() const { return sync == Sync::Queue ? "queue" : "gpu"; }
    const char* log_name() const {
        return log == Log::Deferred ? "deferred" : log == Log::Immediate ? "immediate" : "summary";
    }
};
}}
