#include "automation/route.h"
#include "test.h"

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
