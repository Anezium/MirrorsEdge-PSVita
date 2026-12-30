#include "test.h"
#include "temp_dir.h"
#include "core/morph.h"
#include "core/objects.h"
#include "core/package_load_context.h"
#include "../../tools/upk_stripper.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::strip;

static void compare_retail_exports(const char* from, const char* to);

static Bytes test_package(const std::vector<std::string>& types) {
    // One import and one export for each type. Four bytes of depends
    // per export, then NetIndex, None and 88 bytes of native data.
    // The stream scanner retains a 40-byte probe after NetIndex even for None.
    const int n = int(types.size());
    Bytes b(92);
    put(b,0,kPackageTag);
    put(b,4,536 | (43<<16));
    put(b,20,n+1);
    put(b,24,int(b.size()));
    for (int i = -1; i < n; ++i) {
        const std::string name = i < 0 ? "None" : types[i];
        auto at = b.size();
        b.resize(at+13+name.size());
        put(b,at,int(name.size()+1));
        std::memcpy(b.data()+at+4,name.data(),name.size());
    }
    put(b,36,n);
    put(b,40,int(b.size()));
    for (int i = 0; i < n; ++i) {
        b.resize(b.size()+28);
        put(b,b.size()-8,i+1);
    }
    put(b,28,n);
    put(b,32,int(b.size()));
    const auto start = b.size()+72*n;
    put(b,44,int(start));
    put(b,8,int(start+4*n));
    for (int i = 0; i < n; ++i) {
        auto at = b.size();
        b.resize(at+72);
        put(b,at,-i-1);
        put(b,at+12,i+1);
        put(b,at+32,100);
        put(b,at+36,int(start+4*n+i*100));
    }
    b.resize(start+104*n);
    return b;
}

static void write_package(const fs::path& path, const Bytes& b) {
    std::ofstream file(path,std::ios::binary);
    file.write(reinterpret_cast<const char*>(b.data()),b.size());
    file.close();
    CHECK(file);
}

TEST(upk_stripper_pc536_mixed_exports) {
    const std::vector<std::string> types = {"Texture2D","StaticMesh","Function","Level","Model","Polys",
        "AnimSequence","SkeletalMesh","FaceFXAsset","FaceFXAnimSet","SoundNodeWave"};
    const int n = int(types.size());
    const auto b = test_package(types);
    const auto start = get<int32_t>(b,44);
    amrtest::TempDir tmp("strip-XXXXXX");
    const auto path = fs::path(tmp.path)/"mixed.upk";
    write_package(path,b);
    std::string why;
    auto pkg = Package::load_file(path.string(),Package::Mode::kStream,&why);
    CHECK(pkg);
    if (!pkg) return;
    auto p = Package::load("Compact",compact(*pkg,false),&why);
    CHECK(p);
    if (!p) return;
    CHECK_EQ(p->exports().size(),size_t(n));
    CHECK_EQ(p->exports()[0].serial_offset,int(start));
    CHECK_EQ(p->exports()[0].serial_size,44);
    CHECK_EQ(p->exports()[1].serial_size,68);
    CHECK_EQ(p->exports().back().serial_size,44);
    for (int i = 2; i < n-1; ++i) CHECK_EQ(p->exports()[i].serial_size,100);
    CHECK_EQ(compact(*pkg,true).size(),p->file_size()+32);

    // Also check every export when qualifying a real post-cook stage.
    const char* from = std::getenv("ME_STRIP_SOURCE");
    const char* to = std::getenv("ME_STRIP_STAGE");
    if (from && !to && fs::is_regular_file(from)) return; // Single-file morph check below.
    CHECK(bool(from) == bool(to));
    if (from && to) compare_retail_exports(from,to);
}

static bool decode_morph(Package& pkg, size_t index, MorphShape& shape) {
    Object target;
    target.package = &pkg;
    target.export_index = int32_t(index);
    target.name = pkg.exports().at(index).name;
    return load_morph_shape(&target,&shape,nullptr);
}

static void check_morph(Package& source, Package& stripped, size_t index, int size, size_t count) {
    CHECK(index < source.exports().size() && index < stripped.exports().size());
    if (index >= source.exports().size() || index >= stripped.exports().size()) return;
    CHECK(source.class_name_of_export(index) == "MorphTarget");
    CHECK(stripped.class_name_of_export(index) == "MorphTarget");
    const auto& a = source.exports().at(index);
    const auto& b = stripped.exports().at(index);
    CHECK_EQ(a.serial_size,size);
    CHECK_EQ(b.serial_size,size);
    Bytes x(a.serial_size), y(b.serial_size);
    CHECK(source.read_range(a.serial_offset,x.data(),x.size()));
    CHECK(stripped.read_range(b.serial_offset,y.data(),y.size()));
    CHECK(x == y);

    MorphShape before, after;
    CHECK(decode_morph(source,index,before));
    CHECK(decode_morph(stripped,index,after));
    CHECK_EQ(before.deltas.size(),count);
    CHECK_EQ(after.deltas.size(),count);
    CHECK(before.name == after.name);
    CHECK_EQ(before.base_vertices,after.base_vertices);
    if (before.deltas.size() != after.deltas.size()) return;
    for (size_t i = 0; i < before.deltas.size(); ++i) {
        const auto& u = before.deltas[i];
        const auto& v = after.deltas[i];
        // Compare floating-point bits, including signed zero. MorphDelta has padding.
        static_assert(sizeof(Vec3) == 12);
        CHECK(!std::memcmp(&u.position,&v.position,sizeof(Vec3)));
        CHECK(!std::memcmp(u.normal,v.normal,sizeof u.normal));
        CHECK_EQ(u.vertex,v.vertex);
    }
}

TEST(upk_stripper_morph_native_deltas) {
    auto bytes = test_package({"MorphTarget"});
    const size_t body = bytes.size()-100;
    put(bytes,body+12,1u); // One level after NetIndex and None.
    put(bytes,body+16,4u);
    for (unsigned i = 0; i < 4; ++i) {
        const size_t at = body+20+18*i;
        put(bytes,at,-float(i));
        put(bytes,at+4,float(i)+0.25f);
        put(bytes,at+8,1.5f);
        put(bytes,at+12,0xff807f01u+i);
        put(bytes,at+16,uint16_t(2*i));
    }
    put(bytes,body+92,7u);
    put(bytes,body+96,0xdeadbeefu); // Also retain bytes past the level-zero decoder.
    amrtest::TempDir tmp("strip-morph-XXXXXX");
    const auto path = fs::path(tmp.path)/"shape.upk";
    write_package(path,bytes);
    std::string why;
    auto source = Package::load_file(path.string(),Package::Mode::kStream,&why);
    CHECK(source);
    if (!source) return;
    for (bool mesh : {false,true}) {
        auto stripped = Package::load("Compact",compact(*source,mesh),&why);
        CHECK(stripped);
        if (stripped) check_morph(*source,*stripped,0,100,4);
    }
}

TEST(upk_stripper_morph_tdgame) {
    const char* from = std::getenv("ME_STRIP_SOURCE");
    if (!from) return amrtest::skip("set ME_STRIP_SOURCE to TdGame.upk or a chapter");
    fs::path path(from);
    if (fs::is_directory(path)) path /= "E0/plain/TdGame.upk";
    amrtest::TempDir tmp("strip-tdgame-XXXXXX");
    const auto out = fs::path(tmp.path)/"TdGame.upk";
    NameTable local_names(false);
    PackageLoadContext context(local_names,false);
    context.blob_enabled = false;
    std::string why;
    auto source = Package::load_stream(path.string(),&why,context);
    CHECK(source);
    if (!source) return;
    write_package(out,compact(*source,false));
    auto stripped = Package::load_stream(out.string(),&why,context);
    CHECK(stripped);
    if (!stripped) return;
    constexpr int sizes[] = {4650,4164,4578,4218};
    constexpr size_t counts[] = {257,230,253,233};
    for (size_t i = 0; i < std::size(sizes); ++i)
        check_morph(*source,*stripped,38797+i,sizes[i],counts[i]);
}

static void compare_retail_exports(const char* from, const char* to) {
    // UE3 preserves the first spelling of a name. Retail names must not
    // change the casing seen by unrelated fixtures later in the process.
    NameTable local_names(false);
    PackageLoadContext context(local_names,false);
    size_t files = 0;
    for (const auto& file : fs::recursive_directory_iterator(from)) {
        if (file.path().extension() != ".upk") continue;
        ++files;
        std::string why;
        auto load = [&](fs::path p) { return Package::load_stream(p,&why,context); };
        auto a = load(file.path()), b = load(fs::path(to)/file.path().lexically_relative(from));
        CHECK(a && b && b->has_body_blob());
        if (!a || !b) return;
        CHECK_EQ(a->summary().name_count,b->summary().name_count);
        CHECK_EQ(a->imports().size(),b->imports().size());
        CHECK_EQ(a->exports().size(),b->exports().size());
        Bytes x(a->summary().export_offset), y(x.size());
        CHECK(a->read_range(0,x.data(),x.size()) && b->read_range(0,y.data(),y.size()) && x == y);
        for (size_t i = 0; i < a->exports().size(); ++i) {
            const auto& u = a->exports()[i];
            const auto& v = b->exports().at(i);
            CHECK(u.name == v.name && u.class_index == v.class_index && u.outer == v.outer &&
                  u.archetype == v.archetype && u.super_index == v.super_index && u.object_flags == v.object_flags);
            bool m, n;
            CHECK(a->cooked_body(i,&x,&m) && b->cooked_body(i,&y,&n) && x == y && m == n);
            const auto type = a->class_name_of_export(i);
            const bool full = m || type == "Level" || type == "Model" || type == "Polys" ||
                type == "FaceFXAsset" || type == "FaceFXAnimSet" || type == "SkeletalMesh" ||
                type == "AnimSequence" || type == "MorphTarget";
            const size_t size = full ? size_t(u.serial_size) :
                std::min(size_t(u.serial_size),x.size()+(type == "StaticMesh" ? 24 : 0));
            CHECK_EQ(size,size_t(v.serial_size));
            x.resize(size); y.resize(size);
            CHECK(!size || (a->read_range(u.serial_offset,x.data(),size) &&
                            b->read_range(v.serial_offset,y.data(),size) && x == y));
        }
    }
    CHECK(files);
}
