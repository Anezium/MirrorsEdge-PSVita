// The decode of kept clips and meshes on the reader thread: every asset of the first two chapters, bit for bit,
// and what happens when the thread is late.
#include "test.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "core/animtree.h"
#include "core/decode_ahead.h"
#include "core/me_campaign.h"
#include "core/me_matinee.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/object_set.h"
#include "core/world.h"

using namespace amr;

namespace {
template<class T> struct Set {
    Set(T& place, T value) : place_(place), before_(place) { place = value; }
    ~Set() { place_ = before_; }
    T& place_;
    const T before_;
};

struct Assets { std::vector<Object*> clips, meshes; };

// The assets of the packages in memory that `seen` does not have yet. Their bytes are kept, and the packages closed.
Assets keep_all(Linker& lk, std::set<std::string>& seen) {
    Assets assets;
    std::vector<Object*> all;
    for (size_t i = 0; i < lk.packages().size(); ++i)
        for (auto* object : lk.package_exports(i)) {
            if (!object || !object->cls || !object->props || object->export_index < 0 || !object->package ||
                (object->flags & RF_ClassDefaultObject)) continue;
            const bool clip = object->cls->name == names().make("AnimSequence");
            if (!clip && object->cls->name != names().make("SkeletalMesh")) continue;
            if (!seen.insert(object->package->name() + "." + std::to_string(object->export_index)).second) continue;
            (clip ? assets.clips : assets.meshes).push_back(object);
            all.push_back(object);
        }
    animtree_retain_native_assets(lk, all, "test", true);
    for (const auto& package : lk.packages()) package->release_bytes();
    CHECK(take_native_export_errors().empty());
    return assets;
}

// Asks for all of them and takes them. With decode_ahead_check the cache decodes each one twice and compares.
void take_all(Linker& lk, const Assets& assets, bool late) {
    const auto before = animtree_ahead_work(lk);
    size_t bad = 0;
    for (const auto* list : {&assets.clips, &assets.meshes})
        for (size_t i = 0; i < list->size(); i += 32) {
            const std::vector<Object*> some(list->begin() + ptrdiff_t(i),
                                            list->begin() + ptrdiff_t(std::min(i + 32, list->size())));
            animtree_decode_ahead(lk, some, true);
            CHECK_EQ(animtree_decoded_ahead(lk, true), !late);
            for (auto* object : some) {
                std::string error;
                const bool ok = list == &assets.clips ? animtree_cached_sequence(lk, object, error) != nullptr
                                                      : animtree_cached_mesh(lk, object) != nullptr;
                if (!ok && bad++ < 5) std::printf("    %s: %s\n", object->path().c_str(), error.c_str());
                CHECK(ok);
                CHECK_EQ(object->package->retained_native_export_bytes(size_t(object->export_index)), 0u);
            }
        }
    const auto after = animtree_ahead_work(lk);
    const auto count = assets.clips.size() + assets.meshes.size();
    CHECK_EQ(after.asked - before.asked, count);
    CHECK_EQ(after.taken - before.taken, late ? 0u : count);
    CHECK_EQ(after.late - before.late, late ? count : 0u);
    CHECK_EQ(after.waiting_bytes, 0u);
}

void every_asset(const char* map) {
    const char* data = std::getenv("ME_SP01_DATA");
    std::string plain;
    for (const char* name : {"ME_CAMPAIGN_PLAIN", "ME_PLAZA_PLAIN", "ME_MATERIAL_PLAIN"})
        if (const char* folder = std::getenv(name); folder && plain.empty() &&
            std::filesystem::exists(std::filesystem::path(folder) / (std::string(map) + ".upk"))) plain = folder;
    if (!data || plain.empty()) {
        amrtest::skip("set ME_SP01_DATA to the staged data and ME_CAMPAIGN_PLAIN or ME_PLAZA_PLAIN to the packages");
        return;
    }
    Set check(decode_ahead_check, true);
    Set slow(decode_ahead_slow, false);
    std::set<std::string> seen;
    size_t clips = 0, meshes = 0;
    for (const auto& zone : campaign::chapter_for_map(map)->zones) {
        MeRuntime rt;
        sp01::boot(rt, data, plain, zone, "INT");
        World world(rt.linker, *rt.vm);
        const auto assets = keep_all(rt.linker, seen);
        take_all(rt.linker, assets, false);
        clips += assets.clips.size();
        meshes += assets.meshes.size();
    }
    std::printf("    %s: %zu clips and %zu meshes, the same bits\n", map, clips, meshes);
    CHECK(clips && meshes);
}
}  // namespace

TEST(decode_ahead_every_asset_of_edge) { every_asset("Edge_p"); }
TEST(decode_ahead_every_asset_of_flight) { every_asset("Escape_p"); }

TEST(decode_ahead_every_asset_of_the_tutorial) {
    const char* root = std::getenv("D");
    if (!root) {
        amrtest::skip("set D to the expanded GOG data root");
        return;
    }
    Set check(decode_ahead_check, true);
    Set slow(decode_ahead_slow, false);
    MeRuntime rt;
    if (!rt.boot(root, "INT", [](const std::string&) {}, MeRuntime::Use::OfflineCook)) {
        amrtest::skip("no tutorial in D");
        return;
    }
    World world(rt.linker, *rt.vm);
    std::set<std::string> seen;
    const auto assets = keep_all(rt.linker, seen);
    CHECK(assets.clips.size() > 1000 && assets.meshes.size() > 10);
    std::printf("    %zu clips and %zu meshes\n", assets.clips.size(), assets.meshes.size());

    // What nobody asks for any more: the level left, before or after the decode.
    ObjectSet leaving;
    std::vector<Object*> some(assets.meshes.begin(), assets.meshes.begin() + 4);
    for (auto* mesh : some) leaving.insert(mesh);
    animtree_decode_ahead(rt.linker, some, false);
    animtree_decode_ahead(rt.linker, some, false);
    CHECK_EQ(animtree_ahead_work(rt.linker).asked, 0u);
    for (int tick = 0; tick < 3; ++tick) animtree_next_ahead(rt.linker);  // the fourth has not been handed over
    animtree_decode_ahead(rt.linker, {assets.clips.front()}, true);
    CHECK_EQ(animtree_ahead_work(rt.linker).asked, 4u);
    animtree_remove_level(world, leaving);
    animtree_next_ahead(rt.linker);
    CHECK_EQ(animtree_ahead_work(rt.linker).asked, 4u);
    CHECK_EQ(animtree_ahead_work(rt.linker).dropped, 3u);
    std::string error;
    CHECK(animtree_decoded_ahead(rt.linker, true));
    CHECK(animtree_ahead_work(rt.linker).waiting_bytes > 0);
    CHECK(animtree_cached_sequence(rt.linker, assets.clips.front(), error));
    CHECK_EQ(animtree_ahead_work(rt.linker).waiting_bytes, 0u);

    // The thread is too late for the first half, and in time for the second.
    Assets first, second;
    for (size_t i = 1; i < assets.clips.size(); ++i) (i % 2 ? first : second).clips.push_back(assets.clips[i]);
    for (size_t i = 0; i < assets.meshes.size(); ++i) (i % 2 ? first : second).meshes.push_back(assets.meshes[i]);
    {
        Set late(decode_ahead_late, true);
        take_all(rt.linker, first, true);
    }
    take_all(rt.linker, second, false);
}

TEST(decode_ahead_comparison_sees_one_bit) {
    AnimSequence clip;
    clip.tracks.resize(2);
    clip.tracks[1].pos.push_back({1, 2, 3});
    clip.tracks[1].rot.push_back({0, 0, 0, 1});
    auto other = clip;
    CHECK(same_decode(clip, other));
    other.tracks[1].rot[0].x = -0.f;
    CHECK(!same_decode(clip, other));
    SkelMesh mesh;
    mesh.vertices.resize(3);
    mesh.indices = {0, 1, 2};
    auto copy = mesh;
    CHECK(same_decode(mesh, copy));
    copy.vertices[2].weight[3] = 1;
    CHECK(!same_decode(mesh, copy));
    copy = mesh;
    copy.indices[1] = 2;
    CHECK(!same_decode(mesh, copy));
}
