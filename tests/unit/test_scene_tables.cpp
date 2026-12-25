// A scene comes on screen as a whole zone or as streamed levels. Each draw must show the same thing both
// ways: material, look, image, light image and mover.
#include "core/me_campaign.h"
#include "vita/level_resident.h"
#include "vita/me_scene_material.h"
#include "vita/scene_batch.h"
#include "vita/scene_materials.h"
#include "vita/scene_order.h"
#include "../../tools/packed_image.h"
#include "../../tools/scene_chunk_cook.h"
#include "test.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <numeric>
#include <random>
#include <set>
#include <tuple>

namespace {
using namespace amr::vita;

// The name of a material without the slot in the name of a look, which moves with the level.
std::string material_name(const SceneMaterial& m) {
    MeMaterialLook look;
    std::string path;
    size_t slot = 0;
    return look.parse(m.name, &path, &slot) ? look.name(path, 0) : m.name;
}

// What a draw shows, in names that do not depend on the way it came on screen.
struct Shown {
    std::string material, image, light, mover;
    uint32_t flags = 0;
    float strength = 0;
    auto tie() const { return std::tie(material, image, light, mover, flags, strength); }
    bool operator==(const Shown& o) const { return tie() == o.tie(); }
};
Shown shown(const SceneTables& tables, const SceneDraw& draw, const std::vector<std::string>& image_in_slot) {
    const auto picture = tables.picture(draw);
    const auto image = [&](int slot) { return slot < 0 ? std::string("none") : image_in_slot.at(size_t(slot)); };
    Shown out;
    if (picture.material) {
        out.material = material_name(*picture.material);
        out.flags = picture.material->flags;
        out.strength = picture.material->runner_strength;
    }
    out.image = image(picture.base);
    out.light = image(picture.light);
    if (draw.binding_index >= 0) {
        const auto& b = tables.bindings().at(size_t(draw.binding_index));
        out.mover = b.level + "/" + b.actor + "/" + b.component;
        CHECK_EQ(tables.movers().size(), tables.bindings().size());
    }
    return out;
}

SceneMaterial& add(SceneData& scene, const std::string& name, int image, uint32_t flags = 0) {
    auto& m = scene.materials.emplace_back();
    m.name = name;
    m.texture_index = image;
    m.flags = flags;
    return m;
}

TEST(scene_tables_show_the_same_for_a_zone_and_for_its_levels) {
    SceneData zone;
    zone.vertices.resize(3);
    zone.indices = {0, 1, 2};
    zone.textures = {"wall", "button", "lit button", "glass", "atlas 1", "atlas 2", "missing"};
    MeMaterialLook lit, painted;
    lit.scalars = {{"lightup", 1, 0}};
    painted.runner = true;
    add(zone, "Wall", 0);
    add(zone, "Button", 1);
    add(zone, "Glass", 3, kMaterialTranslucent | kMaterialConstantOpacity | (128u << 8));
    add(zone, lit.name("Button", 1), 2);
    add(zone, "Lamp", -1, kMaterialVertexLight);
    add(zone, painted.name("Wall", 0), 0, kMaterialRunnerVision).runner_actor = "Pipe";
    add(zone, "Gone", 6);
    for (int i = 0; i < 3; ++i) {
        auto& l = zone.lightmaps.emplace_back();
        l.texture_index = 4 + i % 2;
        auto& b = zone.bindings.emplace_back();
        b.level = "Level " + std::to_string(i % 2);
        b.actor = "Door " + std::to_string(i);
    }
    // Every material with every light and mover, and draws that have none of them.
    for (int m = -1; m < int(zone.materials.size()); ++m)
        for (int l = -1; l < 3; ++l)
            for (int b = -1; b < 3; ++b) {
                if (m == 3 || m == 5) continue;  // no draw names a look
                SceneDraw d;
                d.vertex_count = d.index_count = 3;
                d.material_index = m;
                d.lightmap_index = l;
                d.binding_index = b;
                zone.draws.push_back(d);
            }
    // The images in another order in memory, one of them absent.
    const std::vector<std::string> names = {"atlas 2", "glass", "wall", "unused", "lit button", "atlas 1", "button", "missing"};
    std::vector<int> slots(names.size());
    std::iota(slots.begin(), slots.end(), 0);
    slots.back() = -1;
    SceneTables whole;
    whole.publish(zone, names, slots);

    // One table object for all the scenes that follow each other, as in the renderer.
    SceneTables streamed;
    for (const std::vector<int>& order : {std::vector<int>{0, 1, 2}, {2, 0, 1}, {1}, {1, 2}, {0, 1, 2}}) {
        chunk::Extract level[3];
        for (size_t i = 0; i < zone.draws.size(); ++i) level[i % 3].append(zone, zone.draws[i]);
        for (auto& one : level)  // the cook gives the light images of a level their place later
            for (auto& l : one.chunk.scene.lightmaps) {
                one.chunk.scene.textures.push_back(zone.textures.at(size_t(l.texture_index)));
                l.texture_index = int(one.chunk.scene.textures.size()) - 1;
            }
        SceneData scene;
        std::vector<SceneDraw> draws;
        std::vector<size_t> source;
        for (int id : order) {
            const auto& one = level[id].chunk.scene;
            const auto at = levels::join_level(scene, one, [&](int local) {
                if (local < 0) return -1;
                const auto& name = one.textures.at(size_t(local));
                const auto it = std::find(scene.textures.begin(), scene.textures.end(), name);
                if (it == scene.textures.end()) scene.textures.push_back(name);
                return int(std::find(scene.textures.begin(), scene.textures.end(), name) - scene.textures.begin());
            });
            for (size_t i = 0; i < one.draws.size(); ++i) {
                auto d = one.draws[i];
                at.move(d);
                draws.push_back(d);
                source.push_back(size_t(id) + 3 * i);
            }
        }
        std::vector<int> places(scene.textures.size());
        for (size_t i = 0; i < places.size(); ++i) places[i] = scene.textures[i] == "missing" ? -1 : int(i);
        streamed.publish(scene, scene.textures, places);
        SceneMaterialAudit audit;
        const auto compare = [&] {
            for (size_t i = 0; i < draws.size(); ++i) {
                const auto want = shown(whole, zone.draws[source[i]], names);
                const auto got = shown(streamed, draws[i], scene.textures);
                CHECK(got == want);
                if (!(got == want))
                    std::printf("    draw %zu: %s | %s | %s | %s, zone %s | %s | %s | %s\n", source[i],
                                got.material.c_str(), got.image.c_str(), got.light.c_str(), got.mover.c_str(),
                                want.material.c_str(), want.image.c_str(), want.light.c_str(), want.mover.c_str());
                if (draws[i].material_index < 0) continue;
                const auto picture = streamed.picture(draws[i]);
                audit.draw(picture.material, picture.base, draws[i].material_index);
            }
        };
        compare();
        // What the renderer counts: here only the draws of the material whose image is missing.
        const auto gone = size_t(std::count_if(draws.begin(), draws.end(), [&](const SceneDraw& d) {
            return d.material_index >= 0 && scene.materials[size_t(d.material_index)].name == "Gone";
        }));
        CHECK_EQ(audit.no_material, 0u);
        CHECK_EQ(audit.no_texture, gone);
        // The game swaps the looks in, then paints. Both tables take the same orders, by name.
        const auto swap = [](SceneTables& tables, const SceneData& data) {
            for (size_t i = 0; i < data.materials.size(); ++i) {
                MeMaterialLook look;
                std::string path;
                size_t slot = 0;
                if (!look.parse(data.materials[i].name, &path, &slot)) continue;
                CHECK(data.materials.at(slot).name == path);
                tables.show(slot, i);
                tables.set_runner_strength(i, .5f);
            }
        };
        swap(whole, zone);
        swap(streamed, scene);
        SceneDraw button;
        button.material_index = 1;
        CHECK(shown(whole, button, names).image == "lit button");
        compare();
        whole.publish(zone, names, slots);
        streamed.publish(scene, scene.textures, places);
        compare();  // a new scene starts with the authored looks
        // The same levels again, by the number of each image. The missing one is not in memory.
        SceneTables numbered;
        auto taken = scene;
        const auto lost = std::find(scene.textures.begin(), scene.textures.end(), "missing") - scene.textures.begin();
        for (auto& m : taken.materials) if (m.texture_index == int(lost)) m.texture_index = int(scene.textures.size());
        const auto* text = taken.materials.data();
        numbered.publish_levels(std::move(taken), scene.textures.size());
        CHECK(&numbered.materials()[0] == text);  // no copy of the texts
        CHECK(numbered.movers().size() == streamed.movers().size() && numbered.bindings().size() == streamed.bindings().size());
        for (const auto& d : draws) CHECK(shown(numbered, d, scene.textures) == shown(streamed, d, scene.textures));
#ifdef AMR_TEST_SWITCHES
        // The fault that this file is for: a zone whose looks nobody filled. No draw has a material.
        streamed.lose_looks();
        SceneMaterialAudit bad;
        for (const auto& d : draws) {
            const auto picture = streamed.picture(d);
            bad.draw(picture.material, picture.base, d.material_index);
        }
        CHECK_EQ(bad.no_material, uint64_t(draws.size()));
#endif
    }
}

struct Memory : levels::Allocator {
    bool take(levels::Block& b) override {
        b.base = new uint8_t[b.reserved()];
        return true;
    }
    void give(levels::Block& b) override { delete[] b.base; }
};

TEST(scene_tables_of_a_pack_are_the_same_without_the_texts) {
    const char* pack = std::getenv("ME_LEVEL_PACK");
    if (!pack) {
        amrtest::skip("set ME_LEVEL_PACK to bind the levels of each zone both ways");
        return;
    }
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    Memory memory;
    levels::Resident display(memory);
    SceneLodOptions options;
    options.enabled = options.index16 = options.index_cdram = true;
    std::string why;
    if (!display.open(pack, 80 * levels::MiB, true, options, nullptr, why)) throw std::runtime_error(why);
    struct Restore { bool prior = levels::bind_slow; ~Restore() { levels::bind_slow = prior; } } restore;
    SceneTables old, now;  // the same two all along, as in the renderer
    size_t looks = 0, compared = 0;
    for (const auto& zone : spec.zones) {
        const levels::Resident::Names names(zone.begin(), zone.end());
        if (!display.update(names, {}, [] {}, why)) throw std::runtime_error(why);
        SceneData scene, light;
        std::vector<unsigned> images, same_images;
        levels::bind_slow = true;
        display.assemble(scene, images);
        const auto* first = display.visible().back();
        const levels::LevelTables at = *first;
        std::vector<int> slots(images.size());
        std::iota(slots.begin(), slots.end(), 0);
        old.publish(scene, scene.textures, slots);
        levels::bind_slow = false;
        display.assemble(light, same_images);
        CHECK(images == same_images);
        CHECK(at.material == first->material && at.binding == first->binding && at.light == first->light);
        CHECK_EQ(MeMaterialStates(light).slots(), MeMaterialStates(scene).slots());
        now.publish_levels(std::move(light), same_images.size());
        CHECK(old.materials().size() == now.materials().size() && old.movers().size() == now.movers().size());
        for (size_t i = 0; i < std::min(old.materials().size(), now.materials().size()); ++i) {
            const auto &a = old.materials()[i], &b = now.materials()[i];
            CHECK(a.name == b.name && a.runner_actor == b.runner_actor && a.flags == b.flags &&
                  !std::memcmp(a.loi_color, b.loi_color, sizeof a.loi_color) && old.base(i) == now.base(i));
            MeMaterialLook look;
            std::string path;
            size_t slot = 0;
            looks += look.parse(b.name, &path, &slot);
        }
        for (const auto* chunk : display.visible())
            for (auto d : chunk->scene.draws) {
                chunk->move(d);
                const auto a = old.picture(d), b = now.picture(d);
                CHECK(a.base == b.base && a.light == b.light && !a.material == !b.material);
                if (d.binding_index >= 0) {
                    const auto &m = old.bindings().at(size_t(d.binding_index)), &n = now.bindings().at(size_t(d.binding_index));
                    CHECK(m.actor == n.actor && m.component == n.component && m.level == n.level &&
                          !std::memcmp(m.baked_actor, n.baked_actor, sizeof m.baked_actor));
                }
                ++compared;
            }
    }
    std::printf("    %zu draws, %zu looks\n", compared, looks);
    CHECK(compared > 0);
}

// display_apart: the levels read with one block of texts and one list of clusters, and as before. The same
// scene, and for a walk through each zone the same draws and the same bytes of indices.
TEST(scene_levels_read_in_blocks_are_the_same) {
    const char* pack = std::getenv("ME_LEVEL_PACK");
    if (!pack) {
        amrtest::skip("set ME_LEVEL_PACK to compare its levels read both ways");
        return;
    }
    struct Restore { bool prior = display_apart; ~Restore() { display_apart = prior; } } restore;
    struct Side {
        Memory memory;
        levels::Resident display{memory};
        SceneData scene;
        std::vector<unsigned> images;
        std::vector<SceneDraw> draws;
        std::vector<float> centers;
    } old, now;
    SceneLodOptions options;
    options.enabled = options.index16 = options.index_cdram = options.merge = true;
    options.cull_pixels = 14;
    std::string why;
    size_t texts = 0, draws = 0, bytes = 0;
    for (const auto& zone : amr::campaign::chapter_for_id("SP01b")->zones) {
        for (Side* s : {&old, &now}) {
            display_apart = s == &old;
            if (s->display.directory().levels.empty() && !s->display.open(pack, 80 * levels::MiB, true, options, nullptr, why))
                throw std::runtime_error(why);
            if (!s->display.update({zone.begin(), zone.end()}, {}, [] {}, why)) throw std::runtime_error(why);
            s->display.assemble(s->scene, s->images);
        }
        CHECK(old.images == now.images);
        const auto &a = old.scene, &b = now.scene;
        CHECK(a.materials.size() == b.materials.size() && a.bindings.size() == b.bindings.size() &&
              a.lightmaps.size() == b.lightmaps.size());
        for (size_t i = 0; i < std::min(a.materials.size(), b.materials.size()); ++i) {
            const auto &m = a.materials[i], &n = b.materials[i];
            CHECK(m.name == n.name && m.runner_actor == n.runner_actor && m.flags == n.flags &&
                  m.texture_index == n.texture_index && !std::memcmp(m.loi_color, n.loi_color, sizeof m.loi_color));
            texts += m.name.size() + m.runner_actor.size();
        }
        for (size_t i = 0; i < std::min(a.bindings.size(), b.bindings.size()); ++i) {
            const auto &m = a.bindings[i], &n = b.bindings[i];
            CHECK(m.actor == n.actor && m.component == n.component && m.level == n.level &&
                  !std::memcmp(m.baked_actor, n.baked_actor, sizeof m.baked_actor));
            texts += m.actor.size() + m.component.size() + m.level.size();
        }
        CHECK(old.display.visible().size() == now.display.visible().size());
        Camera camera;
        camera.fov_y = 1.2f;
        for (int step = 0; step < 24; ++step) {
            display_apart = false;
            if (step) {
                const auto& groups = old.centers;  // Stand near one thing that the zone draws, then near another.
                const size_t at = groups.empty() ? 0 : (size_t(step) * 7919 % (groups.size() / 3)) * 3;
                if (!groups.empty()) { camera.x = groups[at]; camera.y = groups[at + 1]; camera.z = groups[at + 2] + 100; }
                camera.yaw = float(step);
            }
            for (Side* s : {&old, &now}) {
                display_apart = s == &old;
                if (step) s->display.select(camera, 960, 16.f / 9, 0);
                s->display.upload(s->draws, s->centers);
            }
            CHECK(old.centers == now.centers);
            CHECK(old.draws.size() == now.draws.size() &&
                  !std::memcmp(old.draws.data(), now.draws.data(), std::min(old.draws.size(), now.draws.size()) * sizeof(SceneDraw)));
            draws += now.draws.size();
        }
        for (size_t c = 0; c < std::min(old.display.visible().size(), now.display.visible().size()); ++c) {
            const auto *x = old.display.visible()[c], *y = now.display.visible()[c];
            CHECK(x->texts.ends.empty() && y->texts.ends.size() == y->scene.materials.size()*2 + y->scene.bindings.size()*3);
            for (const auto& m : y->scene.materials) CHECK(m.name.empty() && m.runner_actor.empty());
            CHECK(x->stream.applied() == y->stream.applied() && x->stream.pending() == y->stream.pending());
            const size_t n = x->indices.bytes;
            CHECK(n == y->indices.bytes && !std::memcmp(old.display.pools().address(levels::Index, x->indices),
                                                        now.display.pools().address(levels::Index, y->indices), n));
            bytes += n;
        }
    }
    std::printf("    %zu bytes of text, %zu draws, %zu bytes of indices\n", texts, draws, bytes);
    CHECK(texts > 0 && draws > 0 && bytes > 0);
}

TEST(scene_tables_of_the_flight_levels_show_what_the_zones_show) {
    const char* pack = std::getenv("ME_LEVEL_PACK");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!pack || !stage) {
        amrtest::skip("set ME_LEVEL_PACK and ME_FLIGHT_STAGE to compare levels with zones");
        return;
    }
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    Memory memory;
    levels::Resident display(memory);
    SceneLodOptions options;
    options.enabled = options.index16 = options.index_cdram = true;
    std::string why;
    if (!display.open(pack, 80 << 20, false, options, nullptr, why)) throw std::runtime_error(why);
    SceneTables whole, streamed;
    std::map<std::pair<std::string, std::string>, bool> known;
    // The pack has numbers where a zone has file names: compare the pixels.
    const auto same_image = [&](const std::string& name, const std::string& id) {
        if (name == "none" || id == "none") return name == id;
        const auto [it, fresh] = known.emplace(std::make_pair(name, id), false);
        if (fresh) {
            const auto source = packing::prepare(std::filesystem::path(stage) / "textures" / name);
            const auto& packed = display.directory().images.at(size_t(std::stoul(id)));
            it->second = packed.desc.format == source.texture.format && packed.desc.width == source.texture.width &&
                         packed.desc.height == source.texture.height && packed.span.bytes == source.bytes.size() &&
                         !std::memcmp(source.bytes.data(), display.image_data(unsigned(std::stoul(id))), source.bytes.size());
        }
        return it->second;
    };
    for (size_t z = 0; z < spec.zones.size(); ++z) {
        const auto file = std::filesystem::path(stage) / ("E" + std::to_string(z)) / "scene" /
                          (std::string(spec.persistent) + ".vsc");
        SceneData raw, zone, scene;
        if (!load_scene_file(file.string(), &raw, &why) ||
            !batch_irradiance_scene(std::move(raw), &zone, &why, true)) throw std::runtime_error(why);
        std::vector<int> slots(zone.textures.size());
        std::iota(slots.begin(), slots.end(), 0);
        whole.publish(zone, zone.textures, slots);
        const levels::Resident::Names names(spec.zones[z].begin(), spec.zones[z].end());
        std::vector<unsigned> images;
        if (!display.update(names, {}, [] {}, why)) throw std::runtime_error(why);
        display.assemble(scene, images);
        std::vector<std::string> places;
        for (const unsigned id : images) places.push_back(std::to_string(id));
        CHECK(scene.textures.empty());
        streamed.publish_levels(std::move(scene), images.size());

        // Batches differ, so compare the set of things that the draws show.
        using Row = std::tuple<std::string, uint32_t, std::string, bool>;
        std::map<Row, std::set<std::string>> want, got;
        SceneMaterialAudit audit;
        const auto note = [&](auto& rows, const SceneTables& tables, const SceneDraw& d, const auto& textures) {
            const auto s = shown(tables, d, textures);
            rows[{s.material, s.flags, s.mover, s.light != "none"}].insert(s.image);
            const auto picture = tables.picture(d);
            audit.draw(picture.material, picture.base, d.material_index);
        };
        for (const auto& d : zone.draws) note(want, whole, d, zone.textures);
        for (const auto* c : display.visible())
            for (auto d : c->scene.draws) {
                c->move(d);
                note(got, streamed, d, places);
            }
        size_t absent = 0, extra = 0, other_image = 0;
        for (const auto& [row, image] : want) {
            const auto it = got.find(row);
            if (it == got.end()) {
                if (!absent++) std::printf("    absent: %s\n", std::get<0>(row).c_str());
                continue;
            }
            const auto& packed = it->second;
            const bool same = image.size() == packed.size() && std::all_of(image.begin(), image.end(), [&](const auto& name) {
                return std::any_of(packed.begin(), packed.end(), [&](const auto& id) { return same_image(name, id); });
            });
            if (!same && !other_image++) std::printf("    another image: %s\n", std::get<0>(row).c_str());
        }
        for (const auto& row : got) extra += !want.count(row.first);
        std::printf("    E%zu: %zu things on screen, %zu absent, %zu extra, %zu with another image\n",
                    z, want.size(), absent, extra, other_image);
        CHECK_EQ(absent, 0u);
        CHECK_EQ(extra, 0u);
        CHECK_EQ(other_image, 0u);
        CHECK(want.size() > 100);
        CHECK(!audit.lacks());
    }
    std::printf("    %zu pairs of images compared\n", known.size());
    display.clear([] {});
}

bool same_order(const SceneOrder& a, const SceneOrder& b) {
    const auto entry = [](const SceneOrder::Entry& x, const SceneOrder::Entry& y) { return x.key == y.key && x.index == y.index; };
    const auto list = [&](const auto& x, const auto& y) { return std::equal(x.begin(), x.end(), y.begin(), y.end(), entry); };
    return list(a.opaque, b.opaque) && list(a.masked, b.masked) && a.blended == b.blended;
}

// keep_order.flag: 4,000 frames in which the game changes what a draw shows, against the order made from nothing.
TEST(scene_order_kept_is_the_order_made_again) {
    std::mt19937 rng(7);
    const auto below = [&](unsigned n) { return int(rng() % n); };
    SceneData scene;
    std::vector<std::string> names;
    std::vector<int> slots;
    for (int i = 0; i < 12; ++i) {
        scene.textures.push_back("image " + std::to_string(i));
        names.push_back(scene.textures.back());
        slots.push_back(i == 11 ? -1 : i);
    }
    const uint32_t kinds[] = {0, 0, kMaterialMasked, kMaterialTwoSided, kMaterialVertexLight, kMaterialRunnerVision | (30u << 24),
                              kMaterialTranslucent, kMaterialAdditive, kMaterialModulate, kMaterialTranslucent | kMaterialConstantOpacity};
    for (int i = 0; i < 40; ++i) add(scene, "m", below(13) - 1, kinds[i % 10] | (uint32_t(below(3)) << 16));
    for (int i = 0; i < 6; ++i) scene.lightmaps.emplace_back().texture_index = below(12);
    scene.bindings.resize(8);
    SceneTables tables;
    tables.publish(scene, names, slots);
    std::vector<SceneDraw> draws(300);
    std::vector<float> centers(900);
    for (auto& d : draws) {
        d.material_index = below(42) - 1;  // one is missing at each end
        d.lightmap_index = below(8) - 1;
        d.binding_index = below(3) ? -1 : below(8);
        d.flags = below(6) ? 0 : below(2) ? kSceneDecal : kSceneDecal | kSceneDecalOnGlass;
    }
    for (auto& c : centers) c = float(below(50));  // equal distances happen
    SceneOrder order;
    SceneMaterialAudit audit, whole_audit;
    SceneOrder::Look look;
    look.masked_apart = look.decals = true;
    Camera eye;
    bool same = false;
    int red = 0;
    for (int frame = 0; frame < 4000; ++frame) {
        const uint64_t revision = tables.revision();
        const auto old_look = look;
        same = frame > 0;
        const int what = below(16);
        if (what == 0) tables.show(size_t(below(40)), size_t(below(40)));
        if (what == 1) tables.set_runner_strength(size_t(below(40)), below(3) * .5f);
        if (what == 2) tables.add_flags(size_t(below(40)), kMaterialTwoSided);
        if (what == 3) tables.set_base(size_t(below(40)), below(12) - 1);
        if (what == 4) look.runner_vision = !look.runner_vision;
        if (what == 5) look.white = !look.white;
        if (what < 9 && what > 5) {
            auto movers = tables.movers();
            auto& m = movers[size_t(below(8))];
            if (what == 6) m.visible = !m.visible;
            for (int k = 0; k < 16; ++k) m.delta[k] = float(below(3));
            tables.set_movers(movers);
        }
        if (what == 9) draws[size_t(below(300))].material_index = below(41), same = false;
        if (what == 10) draws[size_t(below(300))].index_count = unsigned(below(900));  // a level of detail
        if (what == 11) eye.x = float(below(100)), eye.z = float(below(100));
        const auto visible = [&](const SceneDraw& d) { return d.binding_index < 0 || tables.movers()[size_t(d.binding_index)].visible; };
        const auto srgb = [](int slot) { return slot % 3 == 0; };
        const auto lack = [](const std::string&) {};
        SceneOrder whole;
        whole.build(draws, centers, tables, look, eye, whole_audit, visible, srgb, lack);
        const SceneOrder before = order;
        if (!same || !order.keep(draws, centers, tables, look, eye, audit))
            order.build(draws, centers, tables, look, eye, audit, visible, srgb, lack, true);
        CHECK(same_order(order, whole));
        CHECK(audit.draws == whole_audit.draws && audit.no_material == whole_audit.no_material && audit.no_texture == whole_audit.no_texture);
        const bool changed = revision != tables.revision() || old_look != look || !same;
        if (!changed) CHECK(order.kept == before.kept + 1);
        red += changed && frame && !same_order(before, whole);
    }
    std::printf("    kept %llu of 4000 frames, %d would have been wrong\n", static_cast<unsigned long long>(order.kept), red);
    CHECK(order.kept > 2000 && red > 200);
}
} // namespace
