// Which volumes stop whom.
#include "core/actor_collision.cpp"
#include "host.h"

namespace {
const pcbench::Register volume("volume_trace", [](pcbench::Bench& b) {
    auto* volume = b.object("self");
    auto* source = b.objects.count("source") ? b.object("source") : nullptr;
    return [&b, volume, source] {
        b.loose("ret") = amr::td_volume_allows_trace(amr::collision_class(volume->cls), volume, source, b.loose("flags"));
    };
});
}  // namespace
