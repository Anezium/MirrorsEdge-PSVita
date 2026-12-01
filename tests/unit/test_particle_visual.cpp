#include "core/particle_visual.h"
#include "vita/skin_workers.h"
#include "test.h"

#include <algorithm>
#include <cstring>

using namespace amr;
using namespace amr::particles;

namespace {
Distribution scalar(float f) {
    Distribution d;
    d.source = Distribution::Source::Constant;
    d.a.x = f;
    return d;
}
Distribution vector(float x, float y, float z) {
    Distribution d = scalar(x);
    d.vector = true;
    d.a = {x,y,z};
    return d;
}
Distribution table(float first, float last) {
    Distribution d;
    d.source = Distribution::Source::Table;
    d.lookup = {first,last,first,last};
    d.op = 1;
    d.chunk = 1;
    d.time_scale = 1;
    return d;
}
Module op(Kind kind, Distribution a, Distribution b = {}, Distribution c = {}) {
    Module m;
    m.kind = kind;
    m.value = std::move(a);
    m.extra = std::move(b);
    m.third = std::move(c);
    return m;
}
std::shared_ptr<Program> effect(unsigned count = 1) {
    auto p = std::make_shared<Program>();
    p->path = "Fixture.Effect";
    Slot& slot = p->slots.emplace_back();
    slot.present = true;
    slot.visual_name = "source";
    auto& l = slot.lods.emplace_back();
    l.enabled = l.local = l.has_spawn = true;
    l.duration = 4;
    l.bursts.push_back({0,int32_t(count),-1});
    l.modules = {op(Kind::Lifetime,scalar(2)),op(Kind::Size,vector(4,8,1))};
    l.visual = std::make_shared<VisualLod>();
    l.visual->material = {"fixture","fixture.vtex"};
    return p;
}
VisualCommand command(VisualAction action, unsigned id = 1, unsigned generation = 1) {
    VisualCommand c{};
    c.action = action;
    c.component = id;
    c.generation = generation;
    return c;
}
VisualCommand start(std::shared_ptr<const Program> p, unsigned id = 1, unsigned generation = 1) {
    auto c = command(VisualAction::Activate,id,generation);
    c.program = std::move(p);
    return c;
}
VisualCommand step(float dt = .25f, unsigned id = 1, unsigned generation = 1) {
    auto c = command(VisualAction::Step,id,generation);
    c.dt = dt;
    c.pose.origin.x = 40;
    return c;
}
VisualSimulator::Sample sample(VisualSimulator& sim, unsigned id = 1, size_t slot = 0, size_t i = 0) {
    VisualSimulator::Sample p{};
    CHECK(sim.sample(id,slot,i,&p));
    return p;
}
} // namespace

// Independent fixtures for Required and Spawn. Two-loop delay, fractional
// rates, a burst CountLow endpoint, local-space transform and disabled LOD.
TEST(particle_visual_required_spawn_lifetime) {
    auto p = effect(2);
    auto& l = p->slots[0].lods[0];
    l.duration = 1;
    l.delay = .5f;
    l.delay_first = true;
    l.loops = 2;
    l.rate = scalar(2);
    l.rate_scale = scalar(.5f);
    l.bursts[0].low = 2;
    l.modules.push_back(op(Kind::Lifetime,scalar(2)));
    p->slots[0].lods.push_back(Lod{});
    VisualSimulator s;
    s.advance({start(p),step()});
    CHECK_EQ(s.stats().live,0u);
    s.advance({step()});
    CHECK_EQ(s.stats().live,2u);
    CHECK_NEAR(sample(s).lifetime,4,1e-6);
    s.advance({step(),step(),step()});
    CHECK_EQ(s.stats().live,3u);
    s.advance({step()});
    CHECK_EQ(s.stats().live,5u);
    auto lod = step();
    lod.lod = 1;
    s.advance({lod});
    CHECK_EQ(s.stats().live,0u);
}

TEST(particle_visual_location_velocity_acceleration) {
    auto p = effect();
    auto& l = p->slots[0].lods[0];
    auto& mods = l.modules;
    mods.push_back(op(Kind::Location,vector(3,4,0)));
    mods.push_back(op(Kind::Velocity,vector(2,0,0),scalar(5)));
    mods.push_back(op(Kind::Acceleration,vector(4,0,0)));
    mods.push_back(op(Kind::AccelerationOverLife,vector(0,8,0)));
    mods.push_back(op(Kind::VelocityOverLife,vector(2,.5f,1)));
    VisualSimulator s;
    s.advance({start(p),step()});
    const auto a = sample(s);
    // Initial radial velocity (3,4,0) plus (2,0,0). Accelerations add
    // (1,2,0), then relative velocity scaling yields (12,3,0).
    CHECK_NEAR(a.velocity.x,12,1e-5);
    CHECK_NEAR(a.velocity.y,3,1e-5);
    CHECK_NEAR(a.position.x,6,1e-5);
    CHECK_NEAR(a.position.y,4.75,1e-5);
    s.advance({step()});
    const auto b = sample(s);
    CHECK_NEAR(b.velocity.x,14,1e-5);
    CHECK_NEAR(b.velocity.y,4,1e-5);
}

TEST(particle_visual_primitive_and_emitter_location) {
    auto p = effect();
    auto sphere = op(Kind::Sphere,vector(2,0,0),scalar(3),scalar(2));
    sphere.axes = 1u; // +X only
    sphere.flag1 = sphere.flag2 = true;
    p->slots[0].lods[0].modules.push_back(sphere);
    p->slots.push_back(effect()->slots[0]);
    auto sibling = op(Kind::Sibling,{});
    sibling.mode = 1;
    sibling.flag1 = true;
    sibling.scale = .5f;
    sibling.visual = std::make_shared<VisualModule>();
    sibling.visual->source_key = "source";
    p->slots[1].visual_name = "destination";
    p->slots[1].lods[0].modules.push_back(sibling);
    auto cylinder = op(Kind::Cylinder,vector(0,3,0),scalar(4),scalar(7));
    cylinder.mode = 2;
    cylinder.axes = 4; // +Y only, axial axis locked to zero
    cylinder.flag1 = cylinder.flag2 = cylinder.flag3 = true;
    cylinder.visual = std::make_shared<VisualModule>();
    cylinder.visual->cylinder_velocity = scalar(.5f);
    p->slots.push_back(effect()->slots[0]);
    p->slots[2].lods[0].modules.push_back(cylinder);
    VisualSimulator s;
    s.advance({start(p),step()});
    const auto a = sample(s);
    CHECK_NEAR(a.position.x,6.5,1e-5);
    CHECK_NEAR(a.velocity.x,6,1e-5);
    const auto b = sample(s,1,1);
    CHECK_NEAR(b.position.x,7.25,1e-5);
    CHECK_NEAR(b.velocity.x,3,1e-5);
    const auto c = sample(s,1,2);
    CHECK_NEAR(c.position.y,7.5,1e-5);
    CHECK_NEAR(c.position.z,0,1e-5);
}

TEST(particle_visual_color_size_rotation) {
    const auto p = effect();
    auto& mods = p->slots[0].lods[0].modules;
    mods.push_back(op(Kind::Color,vector(.2f,.4f,.6f),scalar(.8f)));
    mods.push_back(op(Kind::ColorScale,vector(.5f,1,2),scalar(.25f)));
    auto multiply = op(Kind::SizeLife,vector(2,3,9));
    multiply.flag1 = multiply.flag2 = true;
    mods.push_back(multiply);
    mods.push_back(op(Kind::Rotation,scalar(.25f)));
    mods.push_back(op(Kind::RotationRate,scalar(.5f)));
    VisualSimulator s;
    s.advance({start(p),step()});
    auto a = sample(s);
    CHECK_NEAR(a.color.x,.1,1e-6);
    CHECK_NEAR(a.color.z,1.2,1e-6);
    CHECK_NEAR(a.alpha,.2,1e-6);
    CHECK_NEAR(a.size.x,8,1e-6);
    CHECK_NEAR(a.size.y,24,1e-6);
    CHECK_NEAR(a.size.z,1,1e-6);
    CHECK_NEAR(a.rotation,2.35619449,1e-6);
    CHECK_NEAR(a.rotation_rate,3.14159265,1e-6);

    const auto q = effect();
    auto& more = q->slots[0].lods[0].modules;
    more.push_back(op(Kind::SizeScale,vector(.5f,3,1)));
    auto time = op(Kind::SizeTime,table(1,5));
    time.value.vector = true;
    time.value.lookup = {1,5,1,1,1,5,3,3};
    time.value.chunk = 3;
    time.flag1 = true;
    more.push_back(time);
    more.push_back(op(Kind::ColorLife,vector(.1f,.2f,.3f),table(1,0)));
    s.advance({start(q,1,2),step(.25f,1,2)});
    a = sample(s);
    CHECK_NEAR(a.size.x,4,1e-6);
    CHECK_NEAR(a.size.y,24,1e-6);
    CHECK_NEAR(a.color.z,.3,1e-6);
    CHECK_NEAR(a.alpha,.875,1e-6);
}

TEST(particle_visual_height_point_and_dynamic) {
    auto p = effect();
    auto& mods = p->slots[0].lods[0].modules;
    mods.push_back(op(Kind::Location,vector(0,0,4)));
    auto height = op(Kind::KillHeight,scalar(4));
    height.flag1 = height.flag2 = true;
    mods.push_back(height);
    auto point = op(Kind::AttractorPoint,vector(3,0,4),scalar(5/std::sqrt(3.f)),table(0,10));
    point.flag3 = true;
    mods.push_back(point);
    auto dynamic = op(Kind::Dynamic,{});
    dynamic.visual = std::make_shared<VisualModule>();
    dynamic.visual->dynamic.push_back({scalar(2),1,false,false,true});
    dynamic.visual->dynamic.push_back({scalar(.4f),0,false,true,false});
    mods.push_back(dynamic);
    VisualSimulator s;
    s.advance({start(p),step()});
    const auto a = sample(s);
    CHECK_NEAR(a.position.z,4,1e-6);
    CHECK_NEAR(a.position.x,.25,1e-6);
    CHECK_NEAR(a.velocity.x,1,1e-6);
    CHECK_NEAR(a.dynamic[0],2,1e-6);
    CHECK_NEAR(a.dynamic[1],.4,1e-6);
    const auto q = effect();
    q->slots[0].lods[0].modules.push_back(height);
    s.advance({start(q,1,2),step(.25,1,2)});
    CHECK_EQ(s.stats().live,0u);
}

TEST(particle_visual_orbit_and_subuv) {
    auto p = effect();
    auto& l = p->slots[0].lods[0];
    auto orbit = op(Kind::Orbit,vector(5,0,0),vector(0,0,0),vector(0,0,1));
    orbit.visual = std::make_shared<VisualModule>();
    orbit.visual->orbit_options = {1,1,1};
    l.modules.push_back(orbit);
    l.visual->subuv = 2;
    l.visual->columns = 4;
    l.visual->rows = 2;
    l.modules.push_back(op(Kind::SubUV,table(2,6)));
    VisualSimulator s;
    s.advance({start(p),step()});
    auto a = sample(s);
    CHECK_NEAR(a.orbit.x,0,1e-5);
    CHECK_NEAR(a.orbit.y,5,1e-5);
    CHECK_EQ(a.first,2);
    CHECK_EQ(a.second,3);
    CHECK_NEAR(a.blend,.5,1e-6);
    const auto q = effect();
    auto& random = q->slots[0].lods[0];
    random.visual->subuv = 4;
    random.visual->columns = random.visual->rows = 2;
    random.modules.push_back(op(Kind::SubUV,{}));
    s.advance({start(q,1,2),step(.25,1,2)});
    a = sample(s);
    CHECK_EQ(a.second, (a.first+1)%4);
    CHECK_EQ(a.first, unsigned(a.blend*4));
    s.advance({step(.25,1,2)});
    CHECK_EQ(sample(s).first,a.first);
    CHECK_NEAR(sample(s).blend,a.blend,1e-6);
}

TEST(particle_visual_generation_stubs_and_caps) {
    const auto ambient = effect(1100);
    ambient->path = "Fixture.LeavesFalling";
    const auto contact = effect(3);
    contact->path = "Fixture.ImpactNPC";
    const auto death = effect(4);
    death->path = "Fixture.Bubble_Death";
    const auto stub = effect(990);
    stub->slots[0].lods[0].visual->sprite = false;
    VisualSimulator s;
    s.advance({start(ambient),start(contact,2),start(death,3),start(stub,4),
               step(.25,1),step(.25,2),step(.25,3),step(.25,4)});
    CHECK_EQ(s.stats().live,1024u);
    CHECK_EQ(s.stats().requested,1107u);
    CHECK_EQ(s.stats().shed,83u);
    CHECK(sample(s,2,0,2).lifetime > 0);
    CHECK(sample(s,3,0,3).lifetime > 0);
    s.advance({start(contact,2,2),step(.25,2,2),command(VisualAction::Kill,2,1)});
    CHECK(sample(s,2).lifetime > 0);
    s.advance({command(VisualAction::Kill,2,2),command(VisualAction::Deactivate,3),step(.1,3)});
    VisualSimulator::Sample ignored;
    CHECK(!s.sample(2,0,0,&ignored));
    CHECK(s.sample(3,0,0,&ignored)); // drain
    s.advance({command(VisualAction::Remove,3)});
    CHECK(!s.sample(3,0,0,&ignored));
}

TEST(particle_visual_order_quad_fov_and_worker_identity) {
    const auto p = effect(100);
    auto far = step(.125f,1);
    far.pose.origin = {80,5,0};
    far.fov = 90;
    far.player_owned = true;
    auto near = step(.125f,2);
    near.pose.origin.x = 40;
    VisualSimulator a, b;
    amr::vita::SkinWorkers lanes(2);
    const auto commands = std::vector<VisualCommand>{start(p),start(p,2),far,near};
    a.advance(commands);
    unsigned dispatches = 0;
    b.advance(commands,[&](const auto& main,const auto& worker) {
        ++dispatches;
        lanes.run_auxiliary(main,worker);
    });
    CHECK_EQ(dispatches,1u);
    VisualView view;
    view.aspect = 2;
    VisualFrame f, g;
    a.build(view,f);
    b.build(view,g);
    CHECK_EQ(f.batches.size(),1u);
    CHECK_EQ(f.vertices.size(),800u);
    CHECK_EQ(f.vertices.size(),g.vertices.size());
    CHECK(std::memcmp(f.vertices.data(),g.vertices.data(),f.vertices.size()*sizeof(ParticleVertex))==0);
    CHECK_NEAR(f.vertices[0].position.x,80,1e-5);
    CHECK_NEAR(f.vertices[0].position.y,6,1e-5); // camera-lateral 2x warp
    CHECK_NEAR(f.vertices[0].position.z,4,1e-5);
    CHECK_EQ(f.vertices[400].corner,0);
    CHECK_NEAR(f.vertices[400].position.x,40,1e-5);
    CHECK(f.pixels > 0);
    build_particle_probe(view,40,f);
    CHECK_EQ(f.vertices.size()*sizeof(ParticleVertex),81920u);
    CHECK_EQ(f.batches[0].count+f.batches[1].count,40u);
    CHECK(f.batches[0].two_tap && f.batches[1].two_tap);
    CHECK_EQ(f.batches[0].columns*f.batches[0].rows,16);
    CHECK_EQ(f.batches[1].columns*f.batches[1].rows,4);
    CHECK(f.vertices[4*f.batches[1].first].first < 4);
    CHECK(f.batches[0].material->texture != f.batches[1].material->texture);
    build_particle_probe(view,0,g);
    CHECK_EQ(g.vertices.size(),f.vertices.size());
    CHECK_EQ(g.batches[0].count+g.batches[1].count,0u);
    CHECK_EQ(g.pixels,0);
    CHECK_NEAR(f.pixels,960.*544.*10.,.01f);
}

TEST(particle_visual_hdr_alpha_and_world_orbit) {
    auto p = effect();
    auto& l = p->slots[0].lods[0];
    l.local = false;
    auto color = op(Kind::Color,vector(9.73f,.235f,.077f),scalar(3));
    color.flag1 = true; // Editor clamp must have no runtime effect.
    l.modules.push_back(color);
    l.modules.push_back(op(Kind::ColorScale,vector(1,1,1),scalar(.25f)));
    auto orbit = op(Kind::Orbit,vector(2,0,0));
    orbit.visual = std::make_shared<VisualModule>();
    orbit.visual->orbit_options = {1,0,0};
    l.modules.push_back(orbit);
    auto move = step();
    move.pose.axes[0] = {0,1,0};
    move.pose.axes[1] = {-1,0,0};
    move.pose.scale = {3,1,1};
    VisualSimulator sim;
    sim.advance({start(p),move});
    CHECK_NEAR(sample(sim).alpha,.75f,1e-6);
    VisualFrame frame;
    sim.build(VisualView{},frame);
    CHECK_EQ(frame.vertices.size(),4u);
    if (frame.vertices.size() != 4) return;
    const auto& first = frame.vertices.front();
    CHECK_EQ(first.corner_index(),0u);
    CHECK_EQ(frame.vertices.back().corner_index(),3u);
    CHECK_EQ(first.rgb_scale(),16.f);
    CHECK_NEAR(first.rgba[0]*first.rgb_scale()/255.f,9.73f,.032f);
    CHECK_NEAR(first.rgba[1]*first.rgb_scale()/255.f,.235f,.032f);
    CHECK_NEAR(first.rgba[3]/255.f,.75f,.003f);
    CHECK_NEAR((first.position.y+frame.vertices.back().position.y)*.5f,6.f,1e-5);
}
