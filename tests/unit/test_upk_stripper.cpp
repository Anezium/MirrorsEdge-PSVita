#include "test.h"
#include "temp_dir.h"
#include "core/collision.h"
#include "core/linker.h"
#include "core/mesh.h"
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
    CHECK_EQ(p->exports()[1].serial_size,36);
    CHECK_EQ(p->exports().back().serial_size,44);
    for (int i = 2; i < n-1; ++i) CHECK_EQ(p->exports()[i].serial_size,100);
    CHECK_EQ(compact(*pkg,true).size(),p->file_size()+64);

    // Also check every export when qualifying a real post-cook stage.
    const char* from = std::getenv("ME_STRIP_SOURCE");
    const char* to = std::getenv("ME_STRIP_STAGE");
    if (from && !to && fs::is_regular_file(from)) return; // Single-file morph check below.
    CHECK(bool(from) == bool(to));
    if (from && to) compare_retail_exports(from,to);
}

TEST(upk_stripper_compact_guards) {
    // The loader already checks the maps. Inject inconsistencies after loading
    // so each failure must come from the stripper itself.
    std::string why;
    auto pkg = Package::load("Guards",test_package({"Level"}),&why);
    CHECK(pkg);
    if (!pkg) return;
    auto rejects = [&](const char* reason) {
        try {
            (void)compact(*pkg,false);
            CHECK(false);
        } catch (const std::runtime_error& error) {
            CHECK(std::string(error.what()) == reason);
        }
    };
    auto& summary = const_cast<PackageSummary&>(pkg->summary());
    auto& header = const_cast<Bytes&>(pkg->bytes());
    for (size_t field : {32u,36u}) {
        const size_t at = summary.export_offset + field;
        header[at] ^= 1;
        rejects("invalid export layout");
        header[at] ^= 1;
    }
    ++summary.depends_offset;
    rejects("export map length");
    --summary.depends_offset;
    ++summary.licensee;
    rejects("expected expanded v536/43");
    --summary.licensee;
    summary.compression_flags = 1;
    rejects("expected expanded v536/43");
    summary.compression_flags = 0;
    CHECK(!compact(*pkg,false).empty());
}

// Three material exports and a mesh. The empty tag list ends at byte 12,
// before the stream scanner's 44-byte probe. The first row has fragments.
static Bytes mesh_package(int32_t first, const char* type = "StaticMesh") {
    auto b = test_package({"Engine","Class","Material",type});
    const size_t imports = get<uint32_t>(b,40), exports = get<uint32_t>(b,32);
    for (size_t i = 0; i < 3; ++i) {
        put(b,imports+28*(i+1)+8,2); // Class
        put(b,imports+28*(i+1)+16,-1); // Engine
        put(b,exports+72*i,-3);
    }
    const auto body = b.size()-100;
    b.resize(body+12+32+16+24+4+3*40+8);
    put(b,exports+3*72+32,int32_t(b.size()-body));
    put(b,body+12,-0.f);
    put(b,body+32,7.5f);
    put(b,body+44,32);
    put(b,body+52,8);
    put(b,body+60,16);
    put(b,body+64,1);
    put(b,body+80,int32_t(body+84));
    put(b,body+84,3);
    put(b,body+88,first);
    put(b,body+120,9);
    put(b,body+124,1);
    put(b,body+136,2);
    put(b,body+168,9);
    put(b,body+176,3);
    put(b,body+208,5);
    return b;
}

TEST(upk_stripper_skeletal_slots) {
    auto bytes = mesh_package(1, "SkeletalMesh");
    const auto body = get<uint32_t>(bytes, get<uint32_t>(bytes,32)+3*72+36);
    put(bytes, body+44, 3);
    put(bytes, body+48, 2);
    put(bytes, body+52, 1);
    put(bytes, body+56, 3);
    std::string why;
    auto pkg = Package::load("Skeletal",std::move(bytes),&why);
    CHECK(pkg);
    if (!pkg) return;
    auto* p = pkg.get();
    Linker lk;
    lk.add_package(std::move(pkg));
    CHECK(lk.link());
    auto* mesh = lk.resolve(p,4);
    CHECK(mesh && lk.resolve(p,2));
    CHECK(me_mesh_material(lk,mesh,0) == lk.resolve(p,2));
    CHECK(me_mesh_material(lk,mesh,1) == lk.resolve(p,1));
    CHECK(me_mesh_material(lk,mesh,2) == lk.resolve(p,3));
    CHECK(!me_mesh_material(lk,mesh,3));
}

TEST(upk_stripper_mesh_reader_guards) {
    auto bytes = mesh_package(1);
    const size_t entry = get<uint32_t>(bytes,32)+3*72;
    const size_t body = get<uint32_t>(bytes,entry+36);
    std::string why;
    for (size_t field : {60u,80u}) {
        auto bad = bytes;
        bad[body+field] ^= 1; // InternalVersion or absolute raw triangles offset
        auto pkg = Package::load("BadHeader",std::move(bad),&why);
        CHECK(pkg);
        if (pkg) CHECK(static_mesh_slots(*pkg,3,12).empty());
    }

    auto pkg = Package::load("ShortRead",bytes,&why);
    CHECK(pkg);
    if (!pkg) return;
    CHECK_EQ(static_mesh_slots(*pkg,3,12).size(),3u);
    pkg->release_bytes();
    CHECK(pkg->released());
    try {
        (void)static_mesh_slots(*pkg,3,12);
        CHECK(false);
    } catch (const std::runtime_error& error) {
        CHECK(std::string(error.what()) == "short mesh material read");
    }

    // A compact record whose pairs also spell a valid one-row native table.
    // The material and collision readers must both prefer AMSM.
    bytes.resize(body+160);
    put(bytes,entry+32,160);
    std::fill(bytes.begin()+body+36,bytes.end(),0);
    std::memcpy(bytes.data()+body+36,"AMSM",4);
    put(bytes,body+40,uint16_t(1));
    put(bytes,body+42,uint16_t(14));
    put(bytes,body+44,32);
    put(bytes,body+48,1);
    put(bytes,body+52,32);
    put(bytes,body+84,8);
    put(bytes,body+92,16);
    put(bytes,body+96,1);
    put(bytes,body+112,uint32_t(body+116));
    put(bytes,body+116,1);
    auto both = Package::load("Dual",std::move(bytes),&why);
    CHECK(both);
    if (both) CHECK_EQ(static_mesh_slots(*both,3,12).size(),14u);
}

static void check_mesh(Bytes bytes, int first, bool valid) {
    std::string why;
    auto pkg = Package::load("Fixture",std::move(bytes),&why);
    CHECK(pkg);
    if (!pkg) return;
    auto* p = pkg.get();
    Linker lk;
    lk.add_package(std::move(pkg));
    CHECK(lk.link());
    CHECK(lk.errors().empty());
    auto* mesh = lk.resolve(p,4);
    auto* a = lk.resolve(p,first);
    auto* c = lk.resolve(p,3);
    CHECK(mesh && c && (!first || a));
    Vec3 center{}, extent{};
    CHECK(collision_static_mesh_bounds(mesh,center,extent));
    CHECK(std::signbit(center.x) && extent.z == 7.5f);
    CHECK(static_mesh_first_material(lk,mesh) == (valid ? a : nullptr));
    for (int slot : {0,1,9}) CHECK(me_mesh_material(lk,mesh,slot) == (valid ? a : nullptr));
    for (int slot : {2,5}) CHECK(me_mesh_material(lk,mesh,slot) == (valid ? c : nullptr));
    for (int slot : {-1,3,INT32_MAX}) CHECK(!me_mesh_material(lk,mesh,slot));
    CHECK(!prepare_retained_collision_mesh(lk,mesh));
    CHECK(static_mesh_first_material(lk,mesh) == (valid ? a : nullptr));
}

TEST(upk_stripper_static_mesh_materials) {
    amrtest::TempDir tmp("strip-mesh-XXXXXX");
    const auto path = fs::path(tmp.path)/"Fixture.upk";
    for (int first : {1,0,-3}) {
        const auto src = mesh_package(first);
        check_mesh(src,first,true);
        write_package(path,src);
        std::string why;
        auto pkg = Package::load_file(path.string(),Package::Mode::kStream,&why);
        CHECK(pkg);
        if (!pkg) return;
        auto bytes = compact(*pkg,false);
        const size_t entry = get<uint32_t>(bytes,32)+3*72;
        const size_t body = get<uint32_t>(bytes,entry+36);
        const size_t at = body+36;
        CHECK_EQ(bytes.size(),at+36);
        if (bytes.size() != at+36) return;
        const auto original = get<uint32_t>(src,entry+36);
        CHECK(!std::memcmp(src.data()+original,bytes.data()+body,36));
        const auto full = compact(*pkg,true);
        const auto kept = get<uint32_t>(full,entry+36);
        CHECK(kept <= full.size() && full.size()-kept == src.size()-original &&
              !std::memcmp(src.data()+original,full.data()+kept,src.size()-original));
        CHECK(!std::memcmp(bytes.data()+at,"AMSM",4));
        CHECK_EQ(get<uint16_t>(bytes,at+4),1);
        CHECK_EQ(get<uint16_t>(bytes,at+6),3);
        CHECK_EQ(get<int32_t>(bytes,at+8),first);
        const int32_t pairs[] = {9,first,9,2,5,3};
        CHECK(!std::memcmp(bytes.data()+at+12,pairs,sizeof pairs));
        check_mesh(bytes,first,true);
        if (first != 1) continue;
        auto reject = [&](Bytes bad) {
            put(bad,entry+32,int32_t(bad.size()-body));
            check_mesh(std::move(bad),first,false);
        };
        for (size_t offset : {0u,4u,8u}) {
            auto bad = bytes;
            bad[at+offset] ^= 1;
            reject(std::move(bad));
        }
        auto bad = bytes;
        bad.pop_back();
        reject(bad);
        bad.resize(bytes.size()+1);
        reject(bad);
        bad.resize(at+12+4096*8);
        put(bad,at+6,uint16_t(4096));
        put(bad,at+12+5*8,5);
        put(bad,at+12+9*8,9);
        put(bad,entry+32,int32_t(bad.size()-body));
        check_mesh(bad,first,true);
        bad.resize(at+12+4097*8);
        put(bad,at+6,uint16_t(4097));
        reject(bad);
        bad.resize(at+12);
        put(bad,at+6,uint16_t(0));
        reject(bad);
        bad.resize(at);
        reject(bad);

        // A missing table and a truncated fragment list both keep just the bounds.
        pkg.reset();
        for (const bool empty : {true,false}) {
            auto broken = src;
            if (empty) put(broken,original+84,0);
            else put(broken,original+124,UINT32_MAX);
            write_package(path,broken);
            auto input = Package::load_file(path.string(),Package::Mode::kStream,&why);
            CHECK(input);
            if (!input) return;
            auto cut = compact(*input,false);
            CHECK_EQ(cut.size(),at);
            check_mesh(std::move(cut),first,false);
        }
    }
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
    constexpr int size = 5120;
    constexpr unsigned deltas = 282;
    bytes.resize(body+size,0x5a);
    put(bytes,get<int32_t>(bytes,32)+32,size);
    put(bytes,body+12,1u); // One level after NetIndex and None.
    put(bytes,body+16,deltas);
    for (unsigned i = 0; i < deltas; ++i) {
        const size_t at = body+20+18*i;
        put(bytes,at,-float(i));
        put(bytes,at+4,float(i)+0.25f);
        put(bytes,at+8,1.5f);
        put(bytes,at+12,0xff807f01u+i);
        put(bytes,at+16,uint16_t(2*i));
    }
    put(bytes,body+20+18*deltas,2*deltas-1);
    put(bytes,body+size-4,0xdeadbeefu); // Also retain bytes past the level-zero decoder.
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
        if (stripped) check_morph(*source,*stripped,0,size,deltas);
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
            size_t end = 0, after = 0;
            CHECK(a->cooked_body(i,&x,&m,&end) && b->cooked_body(i,&y,&n,&after) && m == n && end == after);
            const auto type = a->class_name_of_export(i);
            if (!m && type == "StaticMesh" && end && size_t(u.serial_size) >= end+24) {
                const auto rows = static_mesh_slots(*a,i,end);
                const auto kept = static_mesh_slots(*b,i,end);
                CHECK_EQ(rows.size(),kept.size());
                for (size_t j = 0; j < rows.size() && j < kept.size(); ++j) {
                    CHECK_EQ(rows[j].number,kept[j].number);
                    CHECK_EQ(rows[j].reference,kept[j].reference);
                }
                CHECK_EQ(size_t(v.serial_size),end+24+(rows.empty() ? 0 : 12+8*rows.size()));
                x.resize(end+24); y.resize(end+24);
                CHECK(a->read_range(u.serial_offset,x.data(),x.size()) &&
                      b->read_range(v.serial_offset,y.data(),y.size()) && x == y);
                continue;
            }
            CHECK(x == y);
            const bool full = m || type == "Level" || type == "Model" || type == "Polys" ||
                type == "FaceFXAsset" || type == "FaceFXAnimSet" || type == "SkeletalMesh" ||
                type == "AnimSequence" || type == "MorphTarget" || type == "StaticMesh";
            const size_t size = full ? size_t(u.serial_size) : x.size();
            CHECK_EQ(size,size_t(v.serial_size));
            x.resize(size); y.resize(size);
            CHECK(!size || (a->read_range(u.serial_offset,x.data(),size) &&
                            b->read_range(v.serial_offset,y.data(),size) && x == y));
        }
    }
    CHECK(files);
}
