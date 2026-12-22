#include "test.h"
#include "../../tools/me_beam_material.h"

namespace {
using namespace amr;
using namespace amr::me;
using namespace amr::me::graph;

// The cone of the PC as a graph: two textures read at the reflection of the eye.
Program cone(float opacity, float bias_scale, int along = 2, int spot = 2) {
    Program p;
    p.textures = {nullptr,nullptr};
    const int r = p.emit({Op::Reflect});
    const int root = p.emit({Op::Power,p.emit({Op::Multiply,p.emit({Op::Add,p.select(r,4),p.constant(8)}),p.constant(.85f)}),
                             p.constant(.5f)});
    const int at = p.emit({Op::Add,p.emit({Op::Divide,p.select(r,3),root}),p.constant(.5f)});
    const int uv = p.emit({Op::Coord,0,0,0,{1,1}});
    Node side{Op::Sample,p.emit({Op::Append,p.select(at,1),p.select(uv,2)}),0};
    side.clamp_v = true;
    const int a = p.select(p.emit(side),along);
    const int b = p.select(p.emit({Op::Sample,at,1}),spot);
    const int depth = p.select(p.emit({Op::View,0,1}),4);
    const int eye = p.emit({Op::Clamp,p.emit({Op::Multiply,depth,p.constant(.005f)}),p.constant(0),p.constant(1)});
    const int all = p.emit({Op::Multiply,p.constant(opacity),p.emit({Op::Multiply,eye,p.emit({Op::Multiply,a,b})})});
    p.coverage = p.emit({Op::Fade,all,p.constant(.5f),0,{bias_scale}});
    p.emission = p.emit({Op::Constant,0,0,0,{1,.8f,.6f,1},3});
    p.color = p.emit({Op::Multiply,p.emission,p.coverage});
    return p;
}

Program shaft(float strength, bool card, float speed = .006f) {
    Program p;
    p.textures = {nullptr};
    const int uv = p.emit({Op::Coord,0,0,0,{1,1}});
    const int one = p.emit({Op::Pan,p.emit({Op::Coord,0,0,0,{.3f,.01f}}),0,0,{.01f,.01f}});
    const int slow = p.emit({Op::Coord,0,0,0,{.2f,.01f}});
    const int moved = p.emit({Op::Append,p.emit({Op::Add,p.constant(1),p.select(slow,1)}),p.select(slow,2)});
    const int two = p.emit({Op::Pan,moved,0,0,{-.001f,speed}});
    auto times = [&](int a, int b) { return p.emit({Op::Multiply,a,b}); };
    auto clamp = [&](int a) { return p.emit({Op::Clamp,a,p.constant(0),p.constant(1)}); };
    auto ends = [&](int bits) { const int x = p.select(uv,bits); return times(x,p.emit({Op::Invert,x})); };
    const int shape = card ? clamp(times(p.constant(3),times(ends(2),ends(1)))) : clamp(ends(2));
    const int noise = times(p.constant(5),times(p.select(p.emit({Op::Sample,one,0}),2),p.select(p.emit({Op::Sample,two,0}),2)));
    const int eye = clamp(times(p.select(p.emit({Op::View,0,1}),4),p.constant(.0005f)));
    const int facing = p.emit({Op::Invert,times(p.constant(2),p.emit({Op::Fresnel,0,1,0,{1}}))});
    const int body = times(shape,times(times(noise,eye),p.emit({Op::Invert,p.select(uv,2)})));
    const int all = times(times(facing,body),p.constant(strength));
    p.coverage = clamp(p.emit({Op::Fade,all,p.constant(.5f),0,{400}}));
    p.emission = p.emit({Op::Constant,0,0,0,{.3f,.4f,.65f,1},3});
    p.color = times(p.emission,p.coverage);
    return p;
}

// A closed box seen from inside.
beam::Rooms box(const beam::V3& lo, const beam::V3& hi) {
    beam::Rooms r(lo,hi);
    for (int k=0;k<3;++k) for (int side=0;side<2;++side) {
        const int i = (k+1)%3, j = (k+2)%3;
        beam::V3 c[4];
        for (int n=0;n<4;++n) {
            c[n][k] = side ? hi[k] : lo[k];
            c[n][i] = (n == 1 || n == 2) ? hi[i] : lo[i];
            c[n][j] = n >= 2 ? hi[j] : lo[j];
        }
        if (side) { r.add(c[0],c[1],c[2],false); r.add(c[0],c[2],c[3],false); }
        else { r.add(c[0],c[2],c[1],false); r.add(c[0],c[3],c[2],false); }
    }
    return r;
}
}  // namespace

TEST(me_beam_graph_is_recognised_by_its_numbers) {
    auto m = beam::match(cone(.3f,500));
    CHECK(m.has_value());
    if (m) {
        CHECK(m->light.kind == beam::Kind::Cone);
        CHECK_NEAR(m->light.wall,250,1e-2f);
        CHECK_NEAR(m->light.eye,200,1e-2f);
        CHECK_NEAR(m->color[0],.3f,1e-3f);
        CHECK_NEAR(m->color[1],.24f,1e-3f);
        CHECK_EQ(m->first.texture,0);
        CHECK_EQ(m->first.channel,1);
        CHECK(m->first.clamp_v && !m->second.clamp_v);
        CHECK_EQ(m->second.texture,1);
        CHECK(beam::pack(m->light).has_value());
    }
    m = beam::match(cone(1,1000,1,8));
    CHECK(m && m->light.wall == 500 && m->first.channel == 0 && m->second.channel == 3);

    for (bool card : {false,true}) {
        m = beam::match(shaft(5,card));
        CHECK(m.has_value());
        if (!m) continue;
        CHECK(m->light.kind == (card ? beam::Kind::Card : beam::Kind::Shaft));
        CHECK_NEAR(m->light.strength,5,1e-2f);
        CHECK_NEAR(m->light.eye,2000,1e-1f);
        CHECK_NEAR(m->light.wall,200,1e-2f);
        CHECK_NEAR(m->color[2],.65f,1e-5f);
    }
    // A weak shaft is never clamped, so a strength without a code of its own moves to the colour.
    m = beam::match(shaft(.5f,false));
    CHECK(m && m->light.strength == 1 && beam::pack(m->light));
    if (m) CHECK_NEAR(m->color[2],.325f,1e-3f);
    // Almost the same graph is not a beam: another speed, a squared fade, light that depends on the place.
    CHECK(!beam::match(shaft(5,false,.02f)));
    auto odd = cone(.3f,500);
    odd.coverage = odd.emit({Op::Multiply,odd.coverage,odd.coverage});
    CHECK(!beam::match(odd));
    auto tinted = cone(.3f,500);
    tinted.emission = tinted.emit({Op::Coord,0,0,0,{1,1}});
    CHECK(!beam::match(tinted));
}

TEST(me_beam_numbers_survive_the_scene_file) {
    for (const auto l : {beam::Light{beam::Kind::Cone,250,200,1}, beam::Light{beam::Kind::Card,200,2000,10}}) {
        const auto bits = beam::pack(l);
        CHECK(bits.has_value());
        vita::SceneMaterial m;
        m.flags = vita::kMaterialAdditive | vita::SceneMaterial::kBaseTint | *bits;
        CHECK(m.has_added_light() && !m.is_beam());
        m.flags |= vita::kMaterialVertexLight;
        CHECK(m.is_beam());
        const auto back = beam::unpack(m.flags);
        CHECK(back.kind == l.kind && back.wall == l.wall && back.eye == l.eye && back.strength == l.strength);
        CHECK_EQ(*bits & ~beam::fields,0u);
    }
    vita::SceneMaterial old;
    old.flags = vita::kMaterialAdditive | vita::kMaterialVertexLight;
    CHECK(!old.is_beam() && !old.has_added_light());
    // A value without an exact code is refused, never rounded.
    CHECK(!beam::pack({beam::Kind::Cone,260,200,1}));
    CHECK(!beam::pack({beam::Kind::Cone,250,200,1.5f}));
    CHECK(!beam::pack({beam::Kind::Cone,250,4000,1}));

    beam::Dice dice;
    for (int n=0;n<500;++n) {
        beam::Corner c;
        c.u = dice(); c.v = dice();
        for (auto* v : {&c.normal,&c.tangent}) {
            for (auto& x : *v) x = 2*dice()-1;
            const float l = std::sqrt(beam::dot(*v,*v));
            for (auto& x : *v) x /= l;
        }
        for (auto& x : c.room) x = 1500*dice()-300;
        const auto b = beam::unpack(beam::pack(c).data());
        CHECK_NEAR(b.u,c.u,.5f/255+1e-6f);
        CHECK_NEAR(b.v,c.v,.5f/255+1e-6f);
        CHECK(beam::dot(b.normal,c.normal) > .9995f && beam::dot(b.tangent,c.tangent) > .9995f);
        for (int k=0;k<6;++k) CHECK_NEAR(b.room[k],std::clamp(c.room[k],-beam::room_below,beam::room_most),2.001f);
    }
}

TEST(me_beam_room_stops_at_the_front_of_walls) {
    const auto r = box({0,0,0},{600,400,300});
    CHECK_EQ(r.walls(),12u);
    auto a = r.around({100,150,200});
    const float expected[6] = {100,500,150,250,200,100};
    for (int k=0;k<6;++k) CHECK_NEAR(a[k],expected[k],1e-2f);
    // The top of a cone sits above the ceiling, in the lamp. The back of the ceiling must not
    // cut the beam under it: the floor is what counts.
    a = r.around({100,150,320});
    CHECK_NEAR(a[4],320,1e-2f);
    CHECK_NEAR(a[5],beam::Rooms::reach,1e-2f);
    CHECK_NEAR(r.around({100,150,320},{100,150,200})[5],-20,1e-2f);
    // A thin sheet with two sides stops both ways.
    beam::Rooms sheet({0,0,0},{10,10,10});
    sheet.add({-500,-500,50},{500,-500,50},{0,500,50},true);
    CHECK_NEAR(sheet.around({0,0,0})[5],50,1e-3f);
    CHECK_NEAR(sheet.around({0,0,90})[4],40,1e-3f);
}

TEST(me_beam_light_ends_on_the_wall_it_goes_through) {
    // A cone next to a wall: half of an edge is in the room, half behind the wall, in a corridor.
    auto r = box({0,0,0},{600,400,300});
    r.add({620,-900,-900},{620,900,-900},{620,900,900},true);  // back of the corridor wall
    r.add({900,-900,-900},{900,900,-900},{900,900,900},true);
    const beam::V3 middle{540,200,150}, in{560,200,150}, out{640,200,150};
    const auto a = r.around(in,middle), b = r.around(out,middle);
    CHECK_NEAR(a[1],40,1e-2f);
    CHECK_NEAR(b[1],-40,1e-2f);
    CHECK(r.around(out)[1] > 200);  // the corridor, which has nothing to do with this light
    // The other walls of the room stay the same planes for both corners.
    CHECK_NEAR(b[0],640,.6f);
    for (int k=2;k<6;++k) CHECK_NEAR(a[k],b[k],1e-2f);
    // Half way between the corners is the wall, where the interpolated room is zero.
    CHECK_NEAR(.5f*(a[1]+b[1]),0,1e-2f);
    // Through the edge of two walls both distances are negative.
    const auto c = r.around({650,430,150},middle);
    CHECK_NEAR(c[1],-50,1e-2f);
    CHECK_NEAR(c[3],-30,1.f);
}

TEST(me_beam_room_is_the_one_under_the_lamp) {
    // A lamp above the ceiling lights the wall x = 600. Most of its cone is behind that wall.
    const auto r = box({0,0,0},{600,400,300});
    const beam::V3 lamp{560,200,310}, end{700,200,100}, middle{630,200,205};
    const auto at = r.entry(lamp,end);
    CHECK(at[0] > 560 && at[0] < 575 && at[2] < 299.5f && at[2] > 290);
    CHECK_NEAR(r.around({640,200,190},at)[1],-40,1e-2f);
    CHECK(r.around({640,200,190},middle)[1] > 200);  // the middle is in the void behind the wall
    // A lamp that already hangs in the room.
    const auto same = r.entry({300,200,200},end);
    CHECK_NEAR(same[0],300,1e-3f);
    CHECK_NEAR(same[2],200,1e-3f);
}

TEST(me_beam_measured_room_gives_the_depth_behind_the_beam) {
    // In a box the eye ray leaves through a wall that the six distances describe exactly, so
    // the pixel program finds the depth of that wall without reading the depth of the scene.
    const beam::V3 lo{0,0,0}, hi{600,400,300};
    const auto rooms = box(lo,hi);
    beam::Dice dice;
    auto inside = [&] { return beam::V3{20+560*dice(),20+360*dice(),20+260*dice()}; };
    for (int n=0;n<200;++n) {
        const auto eye = inside(), at = inside();
        const beam::V3 ray{at[0]-eye[0],at[1]-eye[1],at[2]-eye[2]};
        float leave = INFINITY;
        for (int k=0;k<3;++k) if (std::abs(ray[k]) > 1)
            leave = std::min(leave,((ray[k] > 0 ? hi[k] : lo[k])-eye[k])/ray[k]);
        beam::Corner c;
        c.room = rooms.around(at);
        const float depth = 500;  // any scale along the ray
        CHECK_NEAR(beam::gap(beam::room_ahead(c,ray),ray,depth),(leave-1)*depth,.01f*leave*depth+1);
    }
}

TEST(me_beam_has_a_soft_rim_and_adds_linear_light) {
    // At the rim of a cone the normal is square to the eye: the round spot is dark there.
    const beam::Light l;
    auto spot = [](int layer, float u, float v) {
        if (!layer) return 1.f;
        const float r = std::sqrt((u-.5f)*(u-.5f)+(v-.5f)*(v-.5f))/.36f;
        return std::max(0.f,1-r);
    };
    beam::Pixel p;
    p.v = .5f; p.depth = 600; p.gap = 1000;
    p.view = {0,0,1};
    CHECK_NEAR(beam::shade(l,p,spot),1,1e-4f);
    p.view = {1,0,.02f};
    CHECK(beam::shade(l,p,spot) < .05f);
    // It dies out against the wall behind it and close to the eye.
    p.view = {0,0,1};
    p.gap = 125;
    CHECK_NEAR(beam::shade(l,p,spot),.5f,1e-3f);
    p.gap = 1000; p.depth = beam::near_plane;
    CHECK_NEAR(beam::shade(l,p,spot),0,1e-6f);

    // No light, no change, for every value that the frame can hold.
    for (int code=0;code<256;++code) CHECK_EQ(int(beam::add(code/255.f,0)*255+.5f),code);
    for (float x : {.0f,.05f,.2f,.45f,.8f}) {
        CHECK_NEAR(beam::decode(beam::encode(x)),x,1e-5f);
        CHECK_NEAR(beam::decode(beam::add(beam::encode(x),.1f)),x+.1f,1e-5f);
    }
}

TEST(me_beam_texture_keeps_both_layers) {
    beam::Dice dice;
    TextureData soft;
    soft.format = TextureFormat::A8R8G8B8;
    TextureMip mip;
    mip.width = mip.height = 32;
    for (int y=0;y<32;++y) for (int x=0;x<32;++x) {
        const uint8_t across = uint8_t(255*x/31), down = uint8_t(255*y/31);
        mip.data.insert(mip.data.end(),{0,down,across,255});  // B G R A
    }
    soft.mips.push_back(mip);
    const ads::Plane plane(soft);
    const auto t = beam::pack_layers(plane,0,&plane,1);
    CHECK(t.format == TextureFormat::DXT5 && !t.srgb);
    CHECK_EQ(t.mips.size(),4u);
    const ads::Plane back(t);
    for (int y=0;y<32;++y) for (int x=0;x<32;++x) {
        CHECK_NEAR(back.at(x,y,1),x/31.f,.03f);
        CHECK_NEAR(back.at(x,y,3),y/31.f,.02f);
    }
}
