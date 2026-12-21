#include "test.h"
#include "../../tools/me_image_check.h"

namespace {
using namespace amr;
using namespace amr::me::image_check;

// A wall filling the view at 100 units, and a card in front of it at 50.
vita::SceneData room() {
    vita::SceneData s;
    for (float x : {100.f, 50.f}) {
        for (auto [y, z] : {std::pair{-900.f, -900.f}, {900.f, -900.f}, {900.f, 900.f}, {-900.f, 900.f}}) {
            vita::SceneVertex v;
            v.x = x; v.y = y; v.z = z;
            s.vertices.push_back(v);
        }
        for (uint16_t i : {0, 1, 2, 0, 2, 3}) s.indices.push_back(i);
        vita::SceneDraw d;
        d.first_index = uint32_t(s.indices.size() - 6);
        d.index_count = 6;
        d.first_vertex = uint32_t(s.vertices.size() - 4);
        d.vertex_count = 4;
        d.material_index = int(s.draws.size());
        s.draws.push_back(d);
        vita::SceneMaterial m;
        m.name = x == 100 ? "Wall" : "Card";
        m.flags = vita::kMaterialTwoSided | vita::SceneMaterial::kBaseTint;
        std::fill_n(m.loi_color, 3, x == 100 ? .25f : 0.f);
        if (x == 50) m.flags |= vita::kMaterialModulate;
        s.materials.push_back(m);
    }
    return s;
}
const Texels& no_texture(int) { static const Texels t; return t; }
}  // namespace

TEST(me_image_check_names_what_hides_the_wall) {
    Camera cam;
    cam.gamma = 2;
    auto scene = room();
    const std::vector<float> pc(32 * 18 * 3, .5f);  // sqrt(0.25)

    // A card whose gain could not be cooked multiplies the wall by black.
    scene.materials[1].loi_color[0] = -1;
    scene.materials[1].loi_color[1] = 49;
    auto frame = shade(scene, no_texture, cam, 32, 18);
    CHECK(frame.complete(0));
    CHECK_EQ(frame.layers[0].size(), size_t(2));
    CHECK_NEAR(frame.rgb[0], 0, 1.e-4f);
    auto found = compare(scene, frame, cam, pc, 1);
    CHECK_EQ(found.size(), size_t(1));
    CHECK(found[0].material == "Card");
    CHECK(found[0].through == "Card > Wall");
    CHECK_NEAR(found[0].error, .5f, 1.e-3f);

    // With its real gain it leaves the wall alone at that depth.
    scene.materials[1].loi_color[0] = .01f;
    scene.materials[1].loi_color[1] = 60;
    frame = shade(scene, no_texture, cam, 32, 18);
    CHECK_NEAR(frame.rgb[0], .25f, 1.e-4f);
    CHECK_NEAR(compare(scene, frame, cam, pc, 1)[0].error, 0, 1.e-3f);
}

TEST(me_image_check_applies_exposure_and_ignores_open_sky) {
    Camera cam;
    cam.gamma = 2;
    cam.exposure = 4;
    auto scene = room();
    scene.draws.pop_back();
    const std::vector<float> pc(32 * 18 * 3, 1.f);
    CHECK_NEAR(compare(scene, shade(scene, no_texture, cam, 32, 18), cam, pc, 1)[0].error, 0, 1.e-3f);
    CHECK(compare(scene, shade(scene, no_texture, cam, 32, 18), cam, pc, 100000).empty());
    cam.yaw = 3.14159f;  // nothing on that side
    CHECK(compare(scene, shade(scene, no_texture, cam, 32, 18), cam, pc, 1).empty());
}
