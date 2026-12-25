// The mirrors of a level: the text that carries one to the console, the rules of the PC for its picture, and what the picture
// is multiplied by. docs/engine/rule-mirrors-of-a-level.md.
#include "../../tools/me_mirror_material.h"
#include "test.h"
#include "vita/me_scene_material.h"

using namespace amr;
using namespace amr::me;
using graph::Op;

namespace {
Mirror facade() {
    Mirror m;
    m.normal[0] = -1;
    m.place[0] = -27764, m.place[1] = 3056, m.place[2] = 6896;
    m.most = 20000, m.reach = 1e8f, m.rate = 1000, m.lit = m.room = true;
    m.lo[0] = -100.25f, m.hi[2] = 7584;
    return m;
}
TextureData texel(uint8_t r, uint8_t g, uint8_t b) {
    TextureData t;
    t.format = TextureFormat::A8R8G8B8;
    t.width = t.height = 1;
    t.mips.emplace_back();
    t.mips[0].width = t.mips[0].height = 1, t.mips[0].data = {b, g, r, 255};
    return t;
}
// picture * tint + picture-free rest, with one sample in the tint and one in the rest.
graph::Program pane(bool glow = false) {
    graph::Program p;
    p.textures = {nullptr, nullptr};
    const int mirror = p.emit({Op::Cube,0,0,0,{0,0,0,1},4});
    p.mirror_reads.insert(mirror);
    const int uv = p.emit({Op::Coord,1,0,0,{1,1}});
    const int tint = p.emit({Op::Multiply,p.constant(2),p.select(p.emit({Op::Sample,uv,0}),7)});
    const int rest = p.emit({Op::Multiply,p.constant(1.2f),p.select(p.emit({Op::Sample,uv,1}),7)});
    p.color = p.emit({Op::Add,p.emit({Op::Multiply,p.select(mirror,7),tint}),rest});
    if (glow) p.emission = p.color;
    return p;
}
}  // namespace

TEST(me_mirror_survives_the_name_of_its_material) {
    vita::MeMaterialLook look, back;
    look.mirror = facade().text();
    std::string path;
    size_t slot = 0;
    CHECK(back.parse(look.name("B_C_06.M_C_06_02_Reflection", 329), &path, &slot));
    CHECK(path == "B_C_06.M_C_06_02_Reflection");
    CHECK_EQ(slot, size_t(329));
    CHECK(back.scalars.empty() && back.film.empty());
    const auto m = Mirror::read(back.mirror);
    CHECK(m.has_value());
    if (!m) return;
    CHECK(m->text() == look.mirror);
    CHECK(m->lit && m->room && m->rate == 1000 && m->reach == 1e8f && m->lo[0] == -100.25f && m->hi[2] == 7584);
    auto open = facade();
    open.room = false;
    CHECK(Mirror::read(open.text()).has_value());
    CHECK(!Mirror::read(""));
    CHECK(!Mirror::read("1;2;3"));
    CHECK(!Mirror::read(look.mirror + ";1"));
    CHECK(!Mirror::read(open.text() + ";"));
}

TEST(me_mirror_shows_from_the_side_and_the_distance_of_the_pc) {
    const auto m = facade();
    const float front[3] = {-28477, 3125, 6925}, just_behind[3] = {-27664.5f, 3056, 6896}, behind[3] = {-27663, 3056, 6896},
                near[3] = {-47763, 3056, 6896}, far[3] = {-47765, 3056, 6896};
    CHECK(m.shows(front) && m.shows(just_behind) && !m.shows(behind));
    CHECK(m.shows(near) && !m.shows(far));
    auto any = m;
    any.most = 0;
    CHECK(any.shows(far));
}

TEST(me_mirror_factor_leaves_the_rest_out) {
    const auto part = mirrors::part(pane());
    CHECK(part.has_value());
    if (!part) return;
    CHECK(part->lit);
    // The surface with a picture of (.5,.25,1) is the rest plus the picture times the factor.
    auto shown = pane();
    shown.code[size_t(*shown.mirror_reads.begin())].value = {.5f,.25f,1,1};
    const std::vector<ads::Plane> images{ads::Plane(texel(80, 100, 130)), ads::Plane(texel(30, 50, 160))};
    graph::Streams uv{};
    std::vector<graph::Vec> with, rest, factor;
    CHECK(shown.evaluate(uv, images, with));
    CHECK(pane().evaluate(uv, images, rest));
    CHECK(part->factor.evaluate(uv, images, factor));
    const float light[3] = {.5f,.25f,1};
    for (int k = 0; k < 3; ++k) {
        const float sum = rest[size_t(pane().color)][k] + light[k] * factor[size_t(part->factor.color)][k];
        CHECK(std::fabs(sum - with[size_t(shown.color)][k]) < 1e-6f);
    }
    // Only the picture of the tint is read.
    const auto reads = graph::reads(part->factor);
    int samples = 0;
    for (size_t i = 0; i < part->factor.code.size(); ++i) samples += reads.node[i] && part->factor.code[i].op == Op::Sample;
    CHECK_EQ(samples, 1);
}

TEST(me_mirror_factor_of_a_surface_that_only_emits_has_no_light) {
    const auto part = mirrors::part(pane(true));
    CHECK(part && !part->lit);
}

TEST(me_mirror_refuses_what_is_no_factor) {
    std::string why;
    auto square = pane();
    square.color = square.emit({Op::Multiply,square.color,square.color});
    CHECK(!mirrors::part(square, &why));
    CHECK(why == "mirror-is-no-factor");
    auto one = pane();
    one.color = one.select(one.color, 1);  // the red of the picture in all three channels
    CHECK(!mirrors::part(one));
    auto gone = pane();
    gone.color = gone.constant(1);
    CHECK(!mirrors::part(gone, &why));
    CHECK(why == "mirror-without-effect");
}
