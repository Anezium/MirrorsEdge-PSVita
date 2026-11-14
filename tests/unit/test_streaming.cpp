// The streaming state machine, without packages or engine objects. The full
// host/Vita path (package load, linker, tagged properties, actor adoption) is
// exercised by amr_world and the Vita3K run (REPORT-N); these cases pin the
// request, visibility and failure transitions.
#include <cmath>
#include <string>
#include <vector>

#include "core/checkpoint.h"
#include "core/streaming.h"
#include "test.h"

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

    // Leaving the volume hides the level but does not unload it.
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
