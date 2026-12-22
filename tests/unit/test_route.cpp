#include "automation/report.h"
#include "test.h"

TEST(route_waits_for_observed_signal_and_accepts_it_on_the_deadline) {
    std::istringstream input("check A 1\nuntil open 60\nrun 100 0 0 10 2\ncheck B 2\n");
    const auto path = route::read(input);
    route::View v{0,0,0,0,1,false,"A"};
    route::Player ready(path,30,"A"), late(path,30,"A");
    for (int i = 0; i < 1800; ++i) {
        CHECK_EQ(ready.tick(v).ly,128);
        late.tick(v);
    }
    CHECK(!late.done() && !ready.done() && !ready.max_stale);
    CHECK(ready.tick(v,[](const std::string& name) { return name == "open"; }).ly < 5);
    late.tick(v);
    CHECK(late.failure == "timeout line 2");
}

TEST(route_enter_times_out_without_traversal_and_tracks_running_separately) {
    std::istringstream input("check A 1\nenter 100 0 0 10 60\nrun 200 0 0 10 10\ncheck B 2\n");
    route::Player p(route::read(input),30,"A");
    route::View v{0,0,0,0,1,false,"A"};
    for (int i=0; i<1800; ++i) CHECK(p.tick(v).ly < 5);
    CHECK(!p.done() && !p.max_stale);
    p.tick(v);
    CHECK(p.failure == "timeout line 2");
}

TEST(route_steers_from_observation_and_requires_checkpoint) {
    std::istringstream file("check A 1\njump 100 0 0 10 1\ncheck B 1\n");
    route::Player p(route::read(file),30,"A");
    route::View v{0,0,0,0,1,false,"A"};
    auto pad = p.tick(v);
    CHECK(pad.ly < 5 && pad.key == route::Key::Jump);
    v.yaw = 16384;
    CHECK(p.tick(v).lx < 5);
    v.x = 100;
    p.tick(v);
    CHECK(!p.done());
    for (int i=0; i<30; ++i) p.tick(v);
    CHECK(!p.failure.empty());
}

TEST(route_planned_hazard_requires_death_before_deadline) {
    for (float x : {0.f, 100.f}) {
        std::istringstream file("check A 1\ndie 100 0 0 5 7\ncheck B 1\n");
        route::Player p(route::read(file),30,"A");
        route::View v{x,0,0,0,1,false,"A"};
        for (int i=0; i<211; ++i) p.tick(v);
        CHECK(!p.failure.empty() && p.planned == 0);
        CHECK((p.max_stale >= 150) == (x == 0));
    }
}

TEST(route_retries_only_after_observed_death) {
    std::istringstream file("check A 1\ndie 100 0 0 5 1\nuse 0.1\ncheck B 1\n");
    route::Player p(route::read(file),60,"A");
    route::View v{100,0,0,0,1,false,"A"};
    p.tick(v);
    CHECK(!p.deaths);
    v.dead = true;
    for (int i=0; i<100; ++i) p.tick(v);
    v.dead = false;
    for (int i=0; i<6; ++i) CHECK(p.tick(v).key == route::Key::Use);
    v.checkpoint = "B";
    p.tick(v);
    CHECK(p.done() && p.failure.empty() && p.deaths == 1 && p.planned == 1);
}

TEST(route_events_need_the_observed_move_and_bad_lines_are_refused) {
    std::istringstream file("check A 1\nevent interact 1\ncheck B 1\n");
    route::Player p(route::read(file),30,"A");
    route::View v{0,0,0,0,1,false,"A"};
    p.tick(v);
    CHECK(p.line() == 2);
    v.move = 39;
    p.tick(v);
    CHECK(p.line() == 3);
    for (auto op : {"run 1 2 3 0 5","use -1","jump 1 2","event invalid 2","wait 3 junk","put 0 0 0"}) {
        std::istringstream bad(std::string("check A 1\n")+op+"\ncheck B 1\n");
        bool rejected = false;
        try { route::read(bad); } catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected);
    }
}

TEST(route_fallbacks_need_a_dispatch_for_each_handled_call) {
    std::istringstream file("check A 1\ncheck B 2\n");
    FILE* out = std::tmpfile();
    CHECK(out);
    if (!out) return;
    route::Report report(out,30,route::read(file),"A");
    std::map<std::string,std::map<std::string,int>> stops{
        {"X",{{"action X is not simulated",5},{"output with no linked op",13}}},
        {"Y",{{"action Y is not simulated",2}}},
        {"Z",{{"latent action needs a system this runtime does not have",1}}}};
    report.dispatched["X"] = 4;
    report.dispatched["Other"] = 7;
    report.action_counts(stops);
    CHECK(report.actions == 4 && report.handled_actions == 4);
    report.dispatched["X"] = 5;
    report.dispatched["Y"] = 2;
    report.action_counts(stops);
    CHECK(report.actions == 1 && report.handled_actions == 7);
    std::fclose(out);
}

TEST(route_visible_pawn_missing_from_display_fails_run) {
    std::istringstream file("check A 1\ncheck B 2\n");
    FILE* out = std::tmpfile();
    CHECK(out);
    if (!out) return;
    auto steps = route::read(file);
    route::Report report(out,30,steps,"A");
    route::Player player(steps,30,"A");
    report.memory = report.actors = 1;
    for (auto name : {"A","B"}) {
        report.checkpoint(name);
        player.tick({0,0,0,0,1,false,name});
    }
    CHECK(!report.failed(player));
    report.missing_draws = 0;
    CHECK(!report.failed(player));
    report.missing_draws = 1;
    CHECK(report.failed(player));
    std::fclose(out);
}

TEST(route_census_only_on_report_rows) {
    std::istringstream file("check A 1\ncheck B 2\n");
    FILE* out = std::tmpfile();
    CHECK(out);
    if (!out) return;
    route::Report report(out,30,route::read(file),"A");
    route::View view{0,0,0,0,1,false,"A"};
    std::vector<int> samples;
    for (int frame=0; frame<=1822; ++frame) {
        report.frame = frame;
        if (frame == 43) view.checkpoint = "B";
        view.dead = frame >= 61 && frame < 99;
        if (report.begin_frame(view,frame < 48 ? 0 : 2,frame == 1822))
            samples.push_back(frame);
    }
    const std::vector<int> expected{0,43,48,61,99,1800,1822};
    CHECK(samples == expected);
    CHECK(report.reached == 2 && !report.order);
    std::fclose(out);
}
