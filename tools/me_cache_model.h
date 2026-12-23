#pragma once
#include <string>

// The data cache of the console, fed by every load and store of a build made
// with -DME_CACHE_MODEL=ON. Counts only between begin and end, on one thread.
namespace cache_model {
bool built();
void begin();
void end();
void save(const std::string& path, int ticks);
}
