// Host-only linked check. Run in a fresh process for each chapter. Compare
// uncached original exports with the staged AMB, ANP and late material reader.
#include "../../tools/upk_stripper.h"
#include "core/collision.h"
#include "core/linker.h"
#include "core/mesh.h"
#include "core/package_load_context.h"
#include <algorithm>
#include <filesystem>
#include <iostream>
using namespace amr;
using namespace amr::strip;
namespace fs = std::filesystem;
static bool same(Object* a, Object* b) {
    return (!a || !b) ? a == b : a->path() == b->path() && a->export_index == b->export_index;
}
int main(int argc, char** argv) try {
    require(argc == 4, "original/E0/plain stripped/E0/plain base/plain");
    AnimationPack shared, chapter;
    require(shared.open(argv[3], true) && chapter.open(argv[2], false), "ANP identities");
    const fs::path dir = argv[1], tmp = argv[2];
    PackageLoadContext raw(names(), false), cooked(names(), false);
    raw.blob_enabled = false;
    Linker src, dst;
    std::vector<std::string> files = {"Core",   "Engine",          "GameFramework",
                                      "TdGame", "TdSharedContent", "TdSpContent"};
    for (auto& f : fs::directory_iterator(dir))
        if (f.path().extension() == ".upk" &&
            std::find(files.begin(), files.end(), f.path().stem().string()) == files.end())
            files.push_back(f.path().stem().string());
    std::sort(files.begin() + 6, files.end());
    std::string err;
    for (auto& name : files) {
        auto path = tmp / (name + ".upk");
        auto a = Package::load_stream((dir / path.filename()).string(), &err, raw);
        auto b = Package::load_stream(path.string(), &err, cooked);
        require(a && !a->has_body_blob() && b && b->has_body_blob(), name + " " + err);
        src.add_package(std::move(a));
        dst.add_package(std::move(b));
    }
    require(src.link() && dst.link() && src.errors().empty() && dst.errors().empty(), "link");
    unsigned meshes = 0, nslots = 0, firsts = 0;
    // Warm bounds and the first reference, leaving slot lookup cold.
    for (size_t j = 0; j < files.size(); ++j) {
        auto* a = src.packages()[j].get();
        auto* b = dst.packages()[j].get();
        for (size_t i = 0; i < a->exports().size(); ++i) {
            if (a->class_name_of_export(i) != "StaticMesh") continue;
            auto* u = src.resolve(a, int(i) + 1);
            auto* v = dst.resolve(b, int(i) + 1);
            require(u && v && same(u, v), "mesh object");
            auto* x = static_mesh_first_material(src, u);
            auto* y = static_mesh_first_material(dst, v);
            require(same(x, y), "first");
            Vec3 c{}, d{}, e{}, f{};
            require(collision_static_mesh_bounds(u, c, d) && collision_static_mesh_bounds(v, e, f) &&
                        !memcmp(&c, &e, 12) && !memcmp(&d, &f, 12),
                    "bounds");
            require(!prepare_retained_collision_mesh(dst, v), "compact geometry");
            ++meshes;
            firsts += !!x;
        }
    }
    unsigned morphs = 0;
    for (auto& pkg : dst.packages()) {
        auto& pack =
            AnimationPack::common_index(pkg->name()) < AnimationPack::shared_count ? shared : chapter;
        for (size_t i = 0; i < pkg->exports().size(); ++i) {
            const auto& ex = pkg->exports()[i];
            if (ex.serial_size <= 0 || (ex.object_flags & RF_ClassDefaultObject)) continue;
            const auto cls = pkg->class_name_of_export(i);
            if (cls == "SkeletalMesh" || cls == "AnimSequence")
                require(pack.retain(*pkg, i, cls == "AnimSequence", chapter), "ANP retain " + pkg->name());
            if (cls == "MorphTarget") {
                require(pkg->retain_native_export(i, &err), "morph retain");
                ++morphs;
            }
        }
        pkg->release_bytes();
        require(pkg->released(), "release");
    }
    unsigned rereads = 0;
    for (size_t j = 0; j < files.size(); ++j) {
        auto* a = src.packages()[j].get();
        auto* b = dst.packages()[j].get();
        for (size_t i = 0; i < a->exports().size(); ++i) {
            if (b->retained_native_export_bytes(i)) {
                Bytes x, y;
                size_t skip = 0;
                require(a->read_native_export(i, x, &err) && b->read_native_export(i, y, &err, &skip) &&
                            skip < x.size() && y.size() == x.size() - skip &&
                            !memcmp(x.data() + skip, y.data(), y.size()),
                        "ANP bytes " + err);
                ++rereads;
            }
            if (a->class_name_of_export(i) != "StaticMesh") continue;
            auto* u = src.resolve(a, int(i) + 1);
            auto* v = dst.resolve(b, int(i) + 1);
            require(same(static_mesh_first_material(src, u), static_mesh_first_material(dst, v)),
                    "released first");
            Vec3 c{}, d{}, e{}, f{};
            require(collision_static_mesh_bounds(u, c, d) && collision_static_mesh_bounds(v, e, f) &&
                        !memcmp(&c, &e, 12) && !memcmp(&d, &f, 12),
                    "released bounds");
            Bytes prefix;
            bool whole;
            size_t end;
            require(a->cooked_body(i, &prefix, &whole, &end) && !whole && end, "prefix");
            auto rows = static_mesh_slots(*a, i, end);
            require(!rows.empty(), "count");
            for (int q = -1; q <= int(rows.size()); ++q)
                require(same(me_mesh_material(src, u, q), me_mesh_material(dst, v, q)), "cold slot");
            nslots += rows.size();
        }
    }
    require(rereads == shared.hits + chapter.hits + morphs && morphs && shared.hits && meshes && nslots &&
                take_native_export_errors().empty(),
            "errors");
    std::cout << "AMB=on packages=" << files.size() << " meshes=" << meshes << " first_nonnull=" << firsts
              << " cold_slots=" << nslots << " shared=" << shared.hits << " chapter=" << chapter.hits
              << " morphs=" << morphs << " rereads=" << rereads << " native_errors=0\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
}
