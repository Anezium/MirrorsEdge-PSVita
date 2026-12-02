#pragma once
#include "movement.h"
#include <memory>
#include <functional>
#include <map>
#include "cache_hash.h"
#include "async_level_loader.h"
namespace amr {
// Per-level immutable collision. The order of resident entries is activation order.
// Equal-time contacts retain the first local BVH hit, then the first resident level.
// This differs from legacy global median-tree traversal on ambiguous contacts.
struct LevelCollisionIdentity {
    std::vector<uint8_t> key;
    std::vector<std::string> sources;
    std::string digest;
};
using LevelCollisionCodeHashes = std::map<std::string,std::pair<uint64_t,Sha256Digest>>;
bool level_collision_identity(Linker& lk, const std::string& level,
                              const std::string& coalesced, LevelCollisionIdentity* out,
                              std::string* error, LevelCollisionCodeHashes* code_hashes = nullptr, unsigned format = 1);
class LevelCollisionWorld final : public CollisionWorld {
public:
    std::string cache_dir, cook_dir, coalesced;
    bool cache_disabled = false;
    bool verify_corners = false;
    unsigned format = 1;
    std::unique_ptr<AsyncLevelLoader> async_loader;
    std::function<void(const std::string&)> log;
    // Adopt an already prepared private level; never rewrites resident arrays.
    bool adopt(const std::string&, std::unique_ptr<CollisionGeometry>);
    bool add(Linker& lk, const std::string& level, std::string* error);
    bool replace_static_mesh(Linker& lk, Object* component);
    void drop(const std::string& level);
    void forget_objects(const std::unordered_set<Object*>& removed);
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*,
                        const Vec3* requested_delta = nullptr,
                        const LineTraceQuery* query = nullptr) override;
    bool line_trace(const Vec3&, const Vec3&, const Vec3&, SweepHit*, const Object* = nullptr,
                    float = -2.f, bool = false, SweepContact = SweepContact::Any,
                    const LineTraceQuery* = nullptr) override;
    CollisionHit trace(const Vec3&, const Vec3&, const Vec3& = {}, const Object* = nullptr,
                       float = -2.f, bool = false, SweepContact = SweepContact::Any,
                       const Vec3* requested_delta = nullptr,
                       const LineTraceQuery* query = nullptr) const;
    bool point_check(const Vec3&, const Vec3&, CollisionHit* = nullptr, bool complex = false) const override;
    const CollisionStats& stats() const override { return stats_; }
    bool contains(const Vec3&, float) const override;
    bool triangle_vertices(size_t index, Vec3 out[3]) const;
    const CollisionGeometry* level(const std::string&) const;
    size_t size() const { return levels_.size(); }
    size_t fallbacks() const { return fallbacks_; }
private:
    struct Entry { std::string name; std::unique_ptr<CollisionGeometry> geometry; };
    std::vector<Entry> levels_;
    CollisionStats stats_;
    size_t fallbacks_ = 0;
    LevelCollisionCodeHashes code_hashes_;
    bool check_corners(const std::string&, const CollisionGeometry&, std::string*) const;
    void message(const std::string& s) const;
    void update_stats();
};
void set_level_collision_world(std::unique_ptr<LevelCollisionWorld> world);
LevelCollisionWorld* level_collision_world();
} // namespace amr
