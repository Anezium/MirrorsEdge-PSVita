// Streaming request, visibility and failure transitions, package loading
// and collection. The late-load cases use the optional SP00 data stage.
#include <cmath>
#include <cstdlib>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/actor_collision.h"
#include "core/checkpoint.h"
#include "core/instance.h"
#include "core/streaming.h"
#include "core/world.h"
#include "test.h"
#include "pkg_builder.h"
#include "core/script.h"

using namespace amr;
using namespace amrtest;

namespace {

bool has_action(const std::vector<StreamingState::Action>& actions, size_t index,
                StreamingState::ActionKind kind) {
    for (const StreamingState::Action& a : actions)
        if (a.index == index && a.kind == kind) return true;
    return false;
}

}  // namespace

TEST(streaming_initial_levels_start_loaded_and_visible) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Doctor_Ins", "Chapter1_L1_Doctor_Ins", true);
    CHECK_EQ(i, size_t(0));
    std::vector<StreamingState::Action> a = s.update();
    CHECK(a.empty());
    CHECK(s.is_loaded("Chapter1_L1_Doctor_Ins"));
    CHECK(s.is_visible("Chapter1_L1_Doctor_Ins"));
    CHECK(s.all_loaded({"Chapter1_L1_Doctor_Ins"}));
    CHECK(s.all_visible({"Chapter1_L1_Doctor_Ins"}));
}

TEST(streaming_kismet_request_loads_then_shows) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Sound_01", "Chapter1_L1_Sound_01");
    CHECK(s.request("Chapter1_L1_Sound_01", true));
    std::vector<StreamingState::Action> a = s.update();
    CHECK_EQ(a.size(), size_t(1));
    CHECK(has_action(a, i, StreamingState::ActionKind::kLoad));
    CHECK(!s.is_loaded("Chapter1_L1_Sound_01"));
    CHECK(!s.is_visible("Chapter1_L1_Sound_01"));

    s.loaded(i);
    CHECK(s.is_loaded("Chapter1_L1_Sound_01"));
    a = s.update();
    CHECK_EQ(a.size(), size_t(1));
    CHECK(has_action(a, i, StreamingState::ActionKind::kShow));
    CHECK(s.is_visible("Chapter1_L1_Sound_01"));
    CHECK(s.update().empty());
}

TEST(streaming_load_without_visibility_stays_hidden) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Music_01", "Chapter1_L1_Music_01");
    CHECK(s.request("Chapter1_L1_Music_01", false));
    std::vector<StreamingState::Action> a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kLoad));
    s.loaded(i);
    CHECK(s.update().empty());
    CHECK(s.is_loaded("Chapter1_L1_Music_01"));
    CHECK(!s.is_visible("Chapter1_L1_Music_01"));
}

TEST(streaming_volume_coverage_requests_load_and_visibility) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Roof_01", "Chapter1_L1_Roof_01");
    CHECK(s.volume_request("Chapter1_L1_Roof_01", true, true));
    std::vector<StreamingState::Action> a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kLoad));
    s.loaded(i);
    a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kShow));
    CHECK(s.is_visible("Chapter1_L1_Roof_01"));

    // Hiding is applied immediately; collection waits for the caller to service kUnload.
    s.clear_volume_requests();
    a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kHide));
    CHECK(s.is_loaded("Chapter1_L1_Roof_01"));
    CHECK(!s.is_visible("Chapter1_L1_Roof_01"));
}

TEST(streaming_kismet_request_survives_volume_loss) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Minge_01", "Chapter1_L1_Minge_01");
    s.request("Chapter1_L1_Minge_01", true);
    s.loaded(i);
    std::vector<StreamingState::Action> a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kShow));
    s.clear_volume_requests();
    CHECK(s.update().empty());
    CHECK(s.is_visible("Chapter1_L1_Minge_01"));
    CHECK(s.release_request("Chapter1_L1_Minge_01"));
    a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kHide));
}

TEST(streaming_failed_level_is_not_retried) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Missing", "Chapter1_L1_Missing");
    s.request("Chapter1_L1_Missing", true);
    std::vector<StreamingState::Action> a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kLoad));
    s.failed(i);
    CHECK(s.update().empty());
    CHECK(!s.is_loaded("Chapter1_L1_Missing"));
    CHECK(s.any_failed({"Chapter1_L1_Missing"}));
}

TEST(streaming_multiple_levels_report_readiness) {
    StreamingState s;
    const size_t a = s.add_level("A", "PackageA");
    const size_t b = s.add_level("B", "PackageB");
    s.request("A", true);
    s.request("B", false);
    std::vector<StreamingState::Action> actions = s.update();
    CHECK(has_action(actions, a, StreamingState::ActionKind::kLoad));
    CHECK(has_action(actions, b, StreamingState::ActionKind::kLoad));
    CHECK(!s.all_loaded({"A", "B"}));
    s.loaded(a);
    CHECK(!s.all_loaded({"A", "B"}));
    s.loaded(b);
    CHECK(s.all_loaded({"A", "B"}));
    CHECK(!s.all_visible({"A", "B"}));
    actions = s.update();
    CHECK(has_action(actions, a, StreamingState::ActionKind::kShow));
    CHECK(s.all_visible({"A"}));
    CHECK(!s.all_visible({"A", "B"}));
    CHECK(!s.any_failed({"A", "B"}));
}

TEST(streaming_unknown_requests_are_ignored) {
    StreamingState s;
    s.add_level("Known", "PackageKnown");
    CHECK(!s.request("Unknown", true));
    CHECK(!s.request("Unknown", false));
    CHECK(!s.release_request("Unknown"));
    CHECK(s.volume_request("Known", true, true));
    CHECK(!s.volume_request("Unknown", true, true));
    s.clear_volume_requests();
    CHECK(s.update().empty());
}

TEST(streaming_sync_visibility_applies_without_a_load) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_LSP_Pubs", "Chapter1_L1_LSP_Pubs");
    s.request("Chapter1_L1_LSP_Pubs", true);
    s.update();
    s.loaded(i);
    CHECK(s.sync_visibility(i));
    CHECK(s.is_visible("Chapter1_L1_LSP_Pubs"));
    CHECK(!s.sync_visibility(i));
}

TEST(streaming_load_rule_counts_one_package_per_budget) {
    CHECK_EQ(stream_load_frames(0), 1);
    CHECK_EQ(stream_load_frames(1), 2);
    CHECK_EQ(stream_load_frames(kStreamBytesPerFrame), 2);
    CHECK_EQ(stream_load_frames(kStreamBytesPerFrame + 1), 3);
    CHECK_EQ(stream_load_frames(10 * kStreamBytesPerFrame), 11);
    // The measured PackageName order is FIFO and one package is in flight.
    CHECK_EQ(kFirstStreamDelayFrames, 15);
}

TEST(streaming_queue_completes_fifo_one_per_frame) {
    StreamingQueue q;
    CHECK(!q.busy());
    CHECK_EQ(q.tick(), StreamingQueue::kNone);
    q.push(11, 2);
    q.push(22, 1);
    q.push(33, 3);
    CHECK(q.busy());
    CHECK_EQ(q.size(), size_t(3));
    CHECK_EQ(q.tick(), StreamingQueue::kNone);  // 11, frame 1
    CHECK_EQ(q.tick(), size_t(11));             // 11 completes on frame 2
    CHECK_EQ(q.tick(), size_t(22));             // 22 starts and completes
    CHECK_EQ(q.tick(), StreamingQueue::kNone);  // 33, frame 1
    CHECK_EQ(q.tick(), StreamingQueue::kNone);  // 33, frame 2
    CHECK_EQ(q.tick(), size_t(33));
    CHECK(!q.busy());
    CHECK_EQ(q.tick(), StreamingQueue::kNone);
}

TEST(streaming_checkpoint_record_is_the_measured_chapter_start) {
    const ChapterCheckpoint& cp = chapter1_checkpoint();
    CHECK(std::string(cp.map) == "Chapter1_L1_P");
    CHECK(std::string(cp.start_node) == "PathNode_9");
    CHECK(std::fabs(cp.location.x - 35915.6484f) < 0.001f);
    CHECK(std::fabs(cp.location.y - 1735.9916f) < 0.001f);
    CHECK(std::fabs(cp.location.z - 116781.9922f) < 0.001f);
    CHECK_EQ(cp.yaw, -32768);
    CHECK_EQ(cp.levels.size(), size_t(15));
    bool pubs = false, office = false;
    for (const CheckpointLevel& l : cp.levels) {
        if (std::string(l.package) == "Chapter1_L1_LSP_Pubs") {
            pubs = true;
            CHECK(l.load);
            CHECK(l.visible);
        }
        if (std::string(l.package) == "Chapter1_L1_Doctor_Office") office = true;
    }
    CHECK(pubs);
    CHECK(!office);  // the save stores load=0 visible=0 for Doctor_Office
    CHECK(checkpoint_start_mode("checkpoint"));
    CHECK(checkpoint_start_mode("playerstart"));
    CHECK(!checkpoint_start_mode(""));
    CHECK(!checkpoint_start_mode("continue"));
}

TEST(streaming_unload_then_reenter_reloads) {
    StreamingState s;
    size_t i=s.add_level("Room","Room");
    s.volume_request("Room",true,true); s.update(); s.loaded(i); s.update();
    s.clear_volume_requests();
    auto a=s.update();
    CHECK(has_action(a,i,StreamingState::ActionKind::kHide));
    CHECK(has_action(a,i,StreamingState::ActionKind::kUnload));
    s.unloaded(i);
    CHECK(!s.is_loaded("Room")); CHECK(s.update().empty());
    s.volume_request("Room",true,true);
    CHECK(has_action(s.update(),i,StreamingState::ActionKind::kLoad));
    s.loaded(i); s.sync_visibility(i); CHECK(s.is_visible("Room"));
}
TEST(streaming_cancel_pending_and_reenter) {
    StreamingState s; size_t i=s.add_level("Room","Room");
    s.request("Room",true); s.update(); s.release_request("Room");
    CHECK(has_action(s.update(),i,StreamingState::ActionKind::kUnload));
    s.unloaded(i); s.request("Room",true);
    CHECK(has_action(s.update(),i,StreamingState::ActionKind::kLoad));
}
TEST(streaming_initial_request_can_be_released) {
    StreamingState s; size_t i=s.add_level("Room","Room",true);
    s.release_request("Room"); CHECK(!s.wants_loaded("Room"));
    CHECK(has_action(s.update(),i,StreamingState::ActionKind::kUnload));
}
TEST(streaming_queue_cancel_active_and_queued) {
    StreamingQueue q; q.push(0,5);q.push(1,3);q.push(2,2);
    CHECK_EQ(q.tick(),StreamingQueue::kNone); q.cancel(0); q.cancel(1);
    CHECK_EQ(q.size(),size_t(1)); CHECK_EQ(q.tick(),StreamingQueue::kNone); CHECK_EQ(q.tick(),size_t(2));
    CHECK(!q.busy());
}

TEST(streaming_path_index_collects_duplicates_and_allows_same_path_reload) {
    PathIndex p; Object a,b,c;
    p.add("pkg.room.actor",&a);p.add("pkg.room.actor",&b);p.add("other",&c);
    p.remove({&a});size_t n=0;auto refs=p.lookup("pkg.room.actor",&n);
    CHECK_EQ(n,size_t(1));CHECK(refs && refs[0]==&b);
    p.remove({&b});CHECK(!p.contains("pkg.room.actor"));CHECK(p.contains("other"));
    p.add("pkg.room.actor",&a);refs=p.lookup("pkg.room.actor",&n);CHECK_EQ(n,size_t(1));CHECK(refs[0]==&a);
}

TEST(streaming_path_index_repairs_wrapping_clusters_and_keeps_candidate_order) {
    // These keys all start probing at slot 1023 in the initial table.
    PathIndex p;
    Object a, b, c, d;
    p.add("key502", &a);
    p.add("key1149", &b);
    p.add("key1422", &a);
    p.add("key1422", &a);
    for (auto* object : {&a, &c, &a, &b, &d}) p.add("key1691", object);
    p.add("key1978", &c);
    p.compact();
    p.remove({&a});
    CHECK_EQ(p.size(), size_t(3));
    CHECK(!p.contains("key502") && !p.contains("key1422"));
    CHECK(p.contains("key1149") && p.contains("key1978"));
    size_t n = 0;
    auto refs = p.lookup("key1691", &n);
    CHECK(refs && n == 3 && refs[0] == &c && refs[1] == &b && refs[2] == &d);
    p.add("key2445", &a);
    p.remove({&d});  // only the candidate list shrinks
    refs = p.lookup("key1691", &n);
    CHECK(refs && n == 2 && refs[0] == &c && refs[1] == &b);
    p.remove({&c, &b});
    CHECK_EQ(p.size(), size_t(1));
    CHECK(p.contains("key2445"));
    p.remove({&a});
    CHECK_EQ(p.size(), size_t(0));
    p.add("key502", &d);
    CHECK(p.contains("key502"));
}

TEST(streaming_path_index_reuses_pools_across_growth_and_multiple_unloads) {
    PathIndex p;
    Object group[7];
    for (size_t i = 0; i < 4096; ++i)
        p.add("map." + std::to_string(i), &group[i % 7]);
    for (size_t pass = 0; pass < 7; ++pass) {
        p.remove({&group[pass]});
        for (size_t i = 0; i < 4096; ++i) {
            auto refs = p.lookup("map." + std::to_string(i), nullptr);
            if (i % 7 <= pass) CHECK(!refs);
            else CHECK(refs && *refs == &group[i % 7]);
        }
        p.compact();
    }
    CHECK_EQ(p.size(), size_t(0));
}

namespace {
template <class Verify>
void check_late_pc_package(const std::string& late, Verify verify) {
    const char* data = std::getenv("ME_SP00_DATA");
    if (!data) return;
    const std::string plain = std::string(data) + "/plain/";
    const auto load = [&](const std::string& name, std::string* error) {
        return Package::load_file(plain + name + ".upk", Package::Mode::kStream, error);
    };
    // Stop startup before the package under test, then feed it to the
    // same incremental reader as a newly requested level.
    Linker lk;
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"}) {
        if (name == late) break;
        std::string error;
        auto pkg = load(name, &error);
        CHECK(pkg);
        if (!pkg) return;
        lk.add_package(std::move(pkg));
    }
    const bool ready = lk.link() && instantiate_all(lk, nullptr);
    CHECK(ready);
    if (!ready) return;
    Vm vm(lk);
    World world(lk, vm);
    Streaming stream(lk, vm, world);
    stream.set_loader(load);
    const bool loaded = stream.load_asset_package(late);
    CHECK(loaded);
    if (loaded) verify(lk, world, stream.stats());
}
}  // namespace

TEST(streaming_me_sp00_late_swing_volume_reads_the_pc_state_frame) {
    check_late_pc_package("Tutorial_p", [](Linker& lk, World& world, const StreamingStats&) {
        auto* bar = lk.find("Tutorial_p.TheWorld.PersistentLevel.TdSwingVolume_2");
        CHECK(bar && (bar->flags & RF_HasStack));
        if (!bar) return;
        // Reading LatentAction as a 16-bit field leaves these properties at
        // class defaults even though the package itself linked successfully.
        const auto n = world.get_vec(bar, "WallNormal");
        CHECK_NEAR(n.x*n.x + n.y*n.y + n.z*n.z, 1.f, .001f);
        const auto shape = actor_shape(world, bar);
        CHECK(shape.kind == ActorShape::Kind::Bounds);
        CHECK(shape.component && shape.component->outer == bar);
    });
}

TEST(streaming_me_sp00_default_objects_with_has_stack_omit_the_frame) {
    check_late_pc_package("Tp", [](Linker& lk, World&, const StreamingStats& stats) {
        // Tp's instances are class defaults. TpSystem and TpSystemBase
        // carry HasStack, but their bodies contain only NetIndex and None.
        int defaults = 0, flagged = 0;
        for (auto* object : lk.package_exports(lk.packages().size() - 1)) {
            if (!object || !(object->flags & RF_ClassDefaultObject)) continue;
            ++defaults;
            if (object->flags & RF_HasStack) ++flagged;
        }
        CHECK_EQ(flagged, 2);
        CHECK_EQ(stats.objects, defaults);
    });
}

TEST(streaming_linker_unload_reuses_slots_and_clears_bytecode_constants) {
    Linker lk; CHECK(lk.link());
    amrtest::PkgBuilder b;
    int core=b.import("Core","Package",0,"Core");
    int cls=b.import("Core","Class",core,"Object");
    int exp=b.add_export(cls,0,0,"Item"); b.body(exp).i32(0); b.put_name(b.body(exp),"None");
    const auto bytes=b.build(); std::string error; std::vector<Object*> exports;
    CHECK(lk.link_package(Package::load("Room",bytes,&error),&exports,&error));
    CHECK_EQ(exports.size(),size_t(1)); auto* dead=exports[0]; uint32_t id=dead->id;
    CHECK(lk.find("Room.Item")==dead);
    Class* script=lk.find_class("Core.Class"); CHECK(script);
    script->script.assign(10,0); script->script[0]=EX_ObjectConst;
    std::memcpy(script->script.data()+1,&id,4);script->script[9]=EX_EndOfScript;
    CHECK(lk.unload_package("Room",{dead})); CHECK(!lk.object(id));CHECK(!lk.find("Room.Item"));
    CHECK_EQ(mem_u32(script->script.data()+1),0u);
    size_t slots=lk.objects().size();
    for(int i=0;i<20;++i) {
        exports.clear(); CHECK(lk.link_package(Package::load("Room",bytes,&error),&exports,&error));
        CHECK_EQ(lk.objects().size(),slots); CHECK(lk.find("Room.Item")==exports[0]);
        CHECK(lk.unload_package("Room",{exports[0]}));
    }
}

TEST(streaming_package_resolution_survives_earlier_slot_removal) {
    Linker lk;
    CHECK(lk.link());
    PkgBuilder b;
    const int core = b.import("Core", "Package", 0, "Core");
    const int cls = b.import("Core", "Class", core, "Object");
    const int item = b.add_export(cls, 0, 0, "Item");
    b.body(item).i32(0);
    b.put_name(b.body(item), "None");
    const auto bytes = b.build();
    std::string error;
    std::vector<Object*> first, second;
    CHECK(lk.link_package(Package::load("First", bytes, &error), &first, &error));
    CHECK(lk.link_package(Package::load("Second", bytes, &error), &second, &error));
    if (first.empty() || second.empty()) return;
    auto* pkg = second.front()->package;
    auto* imported = lk.resolve(pkg, cls);
    CHECK(imported);
    CHECK(lk.unload_package("First", {first.front()}));
    CHECK(lk.resolve(pkg, 1) == second.front());
    CHECK(lk.resolve(pkg, cls) == imported);
    CHECK(!lk.resolve(pkg, INT32_MIN));
    CHECK(!lk.resolve(pkg, 2));
}

TEST(streaming_linker_unload_preserves_survivors_in_a_large_removal_set) {
    // VM-created objects need not have distinct linker IDs. Only their
    // addresses identify which references to clear during collection.
    std::vector<Object> peers(4096);
    Linker lk;
    CHECK(lk.link());
    PkgBuilder builder;
    const int core = builder.import("Core", "Package", 0, "Core");
    const int cls = builder.import("Core", "Class", core, "Object");
    for (int i = 0; i < 128; ++i) {
        const int e = builder.add_export(cls, 0, 0, "Item" + std::to_string(i));
        builder.body(e).i32(0);
        builder.put_name(builder.body(e), "None");
    }
    const auto bytes = builder.build();
    std::string error;
    std::vector<Object*> keep, drop;
    CHECK(lk.link_package(Package::load("Keep", bytes, &error), &keep, &error));
    CHECK(lk.link_package(Package::load("Drop", bytes, &error), &drop, &error));
    CHECK_EQ(keep.size(), 128u);
    CHECK_EQ(drop.size(), keep.size());
    if (keep.size() != 128 || drop.size() != keep.size()) return;

    std::unordered_set<Object*> removed(drop.begin(), drop.end());
    for (size_t i = 0; i < peers.size(); i += 2) removed.insert(&peers[i]);
    std::vector<uint32_t> ids;
    for (size_t i = 0; i < keep.size(); ++i) {
        ids.push_back(keep[i]->id);
        keep[i]->outer = &peers[2 * i];
        keep[i]->archetype = &peers[2 * i + 1];
    }
    CHECK(lk.unload_package("Drop", removed));
    for (size_t i = 0; i < keep.size(); ++i) {
        CHECK(!lk.find("Drop.Item" + std::to_string(i)));
        CHECK(lk.find("Keep.Item" + std::to_string(i)) == keep[i]);
        Object* live = lk.object(ids[i]);
        CHECK(live == keep[i]);
        if (!live) continue;
        CHECK(!live->outer);
        CHECK(live->archetype == &peers[2 * i + 1]);
    }
}

TEST(streaming_vm_collects_outer_closure_and_fixes_survivors) {
    Linker lk; Vm vm(lk); Object level;
    Property ref; ref.pk=PropKind::Object;ref.array_dim=1;ref.elem_size=sizeof(Object*);ref.offset=0;
    Class cls; cls.linked=true;cls.props_size=sizeof(Object*);cls.all_props={&ref};
    Object* child=vm.new_object(&cls,&level,Name{});
    Object* grandchild=vm.new_object(&cls,child,Name{});
    Object* keeper=vm.new_object(&cls,nullptr,Name{});
    std::memcpy(keeper->props,&grandchild,sizeof grandchild);
    vm.state_of(grandchild).code_offset=123;
    auto removed=vm.unload_candidates({&level}); CHECK(removed.count(child));CHECK(removed.count(grandchild));CHECK(!removed.count(keeper));
    vm.unload_objects(removed);Object* out=keeper;
    std::memcpy(&out,keeper->props,sizeof out);CHECK(out==nullptr);
    Object* replacement=vm.new_object(&cls,nullptr,Name{});CHECK_EQ(vm.state_of(replacement).code_offset,-1);
    vm.unload_objects({keeper,replacement});
}
