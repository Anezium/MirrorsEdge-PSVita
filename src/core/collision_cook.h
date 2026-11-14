#pragma once
#include <string>
#include <vector>
#include <cstdint>
namespace amr {
class Linker;
// Ordered source packages (sizes + 64-bit content hashes), ordered level set,
// config identity, input transforms/flags, and converter source revision.
// Hashes read actual package bytes, never trust filenames, mtimes or sidecars.
bool collision_cache_key(Linker& lk, const std::vector<std::string>& levels,
                         const std::string& coalesced, std::vector<uint8_t>* out,
                         std::string* error);
void collision_cache_inputs(Linker& lk, const std::vector<std::string>& levels,
                            std::vector<uint8_t>* out);
}  // namespace amr
