#include "../../tools/me_cast_clip.h"
#include "test.h"
#include "temp_dir.h"
#include "vita/me_sp01_vita.h"
#include "vita/camera.h"
#include "vita/scene_file.h"
#include <algorithm>
#include <fstream>
using namespace amr;

TEST(me_cast_clip_with_a_number_at_its_end_is_found) {
    AnimSet set;
    for (const char* name : {"Windy", "Windy_9", "windy_90", "Still"}) {
        set.sequences.emplace_back();
        set.sequences.back().name = name;
    }
    const Name windy = names().make("Windy");
    const auto numbered = [&](int32_t number) { Name n = windy; n.number = number; return me_cast_clip(set, n); };
    CHECK(numbered(0) == &set.sequences[0]);
    CHECK(numbered(10) == &set.sequences[1]);
    CHECK(numbered(91) == &set.sequences[2]);  // "Windy_90"
    CHECK(numbered(90) == nullptr);
    CHECK(me_cast_clip(set, names().make("Still")) == &set.sequences[3]);
}

TEST(me_cast_uses_the_whole_chapter_and_cross_package_factories) {
    namespace fs = std::filesystem;
    const auto* stage = std::getenv("ME_FLIGHT_STAGE");
    const auto* data = std::getenv("ME_SP01_DATA");
    if (!stage || !data) {
        amrtest::skip("needs ME_FLIGHT_STAGE and ME_SP01_DATA");
        return;
    }
    vita::Sp01VitaSession game;
    vita::Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.root = data;
    opt.stage = stage;
    std::string why;
    if (!game.boot(opt, why) || !game.start(why)) throw std::runtime_error(why);
    const auto& spec = *campaign::chapter_for_id(opt.chapter);
    amrtest::TempDir dir("me-cast-chapter-XXXXXX");
    for (const auto& file : fs::directory_iterator(fs::absolute(stage) / "characters"))
        if (file.path().filename() != "cast.list")
            fs::create_symlink(file.path(), fs::path(dir.path) / file.path().filename());
    auto load = [&](const std::string& owner, const char* type) {
        std::ofstream(dir.path + "/cast.list") << owner << "\t1\tmissing.vsk\tTest.Mesh\t"
                                               << type << "\t\t1\t0 0 0\t0 0 0\n";
        vita::Sp01VitaCharacters cast;
        why.clear();
        return cast.load(game.story().scene.world, dir.path, why, &spec.zones.front());
    };
    CHECK(load("OtherWorld", "placed"));
    CHECK(!load("OtherWorld", "factory"));
    CHECK(why.find("missing.vsk") != std::string::npos);
    CHECK(!load(spec.persistent, "placed"));
    CHECK(why.find("missing.vsk") != std::string::npos);
    const auto& first = spec.zones.front();
    const auto later = std::find_if(spec.sublevels.begin(), spec.sublevels.end(), [&](const auto& level) {
        return std::find(first.begin(), first.end(), level) == first.end();
    });
    CHECK(later != spec.sublevels.end());
    if (later != spec.sublevels.end()) {
        CHECK(!load(*later, "matinee"));
        CHECK(why.find("missing.vsk") != std::string::npos);
    }
}

// The slice between Chase and Mall starts with three hidden cars, two sharing one rig.
// Put all three in view for one capture so that the test also checks their row capacities.
TEST(me_cast_hidden_convoy_cars_have_separate_rows) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* stage = std::getenv("ME_STORY_STAGE");
    const auto* table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table || !std::filesystem::exists(std::string(stage) + "/sp08/characters/cast.list")) {
        amrtest::skip("needs ME_SP01_DATA, ME_STORY_TABLE and ME_STORY_STAGE with the SP08 cast");
        return;
    }
    std::ifstream rows(table);
    campaign::add_chapters(rows);
    vita::Sp01VitaSession game;
    vita::Sp01VitaOptions opt;
    opt.chapter = "SP08";
    opt.language = "INT";
    opt.root = data;
    opt.stage = std::string(stage) + "/sp08";
    std::string why;
    if (!game.boot(opt, why) || !game.start(why) || !game.resume_checkpoint("Atrium_soft_cp", why))
        throw std::runtime_error(why);
    if (game.pending_zone_swap()) {
        const int zone = game.target_zone_index();
        std::vector<SceneBinding> bindings;
        if (!vita::load_scene_bindings(game.zone_scene_path(zone), &bindings, &why) ||
            !game.commit_zone_swap(zone, SceneBindingPlan(bindings), why)) throw std::runtime_error(why);
    }
    auto& cast = game.characters();
    cast.full_meshes(true);
    if (!game.load_characters(why)) throw std::runtime_error(why);
    // A resumed chapter has no first-person pose until the first ticks.
    PadSample pad{};
    pad.dt = 1.f / 30;
    for (int i = 0; i < 30; ++i) CHECK(game.tick_pad(pad));
    auto& w = game.story().scene.world;
    PlayerCameraPOV view;
    if (!game.player_view(view, why)) throw std::runtime_error(why);
    vita::Camera eye;
    vita::camera_set_view(eye, view.location, view.rotation, view.fov, 960.f / 544.f);
    const auto dir = vita::camera_axes(eye).forward;
    std::vector<Object*> cars;
    for (auto* a : w.actors()) {
        if (!a || !a->package || a->package->name() != "Convoy_Chase-Mall_Slc") continue;
        const int id = a->export_index + 1;
        if (id != 5766 && id != 5768 && id != 5769) continue;
        auto* component = w.get_object(a, "SkeletalMeshComponent");
        CHECK(component);
        if (!component) continue;
        cars.push_back(component);
        w.set_vec(a, "Location", {view.location.x + dir.x * 700, view.location.y + dir.y * 700, view.location.z + dir.z * 700});
        // The root track of a car can travel across the whole set.
        w.set_float(a, "DrawScale", .001f);
        w.set_bool(a, "bHidden", false);
        w.set_bool(component, "HiddenGame", false);
    }
    CHECK_EQ(cars.size(), 3u);
    CHECK(game.capture_characters(why));
    const auto sizes = cast.draw_capacities();
    for (auto* car : cars) {
        size_t count = 0;
        for (size_t i = cast.kFirstProp; i < sizes.size(); ++i) {
            if (cast.prop_component(i) != car) continue;
            ++count;
            const int mesh = cast.draw_mesh(i);
            CHECK(mesh >= 0);
            CHECK(sizes[i] > cast.kPropVertices);
            if (mesh >= 0) CHECK_EQ(sizes[i], cast.npcs[size_t(mesh)].vertices.size());
        }
        CHECK_EQ(count, 1u);
    }
}
