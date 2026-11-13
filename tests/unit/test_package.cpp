#include <cstring>

#include "core/linker.h"
#include "core/script.h"
#include "pkg_builder.h"
#include "test.h"
#include "fixtures.h"

using namespace amr;
using namespace amrtest;

TEST(package_rejects_bad_tag) {
    std::vector<uint8_t> junk(64, 0);
    std::string err;
    CHECK(!Package::load("Junk", junk, &err));
    CHECK(err == "bad package tag");
}

TEST(package_rejects_other_versions) {
    PkgBuilder b;
    auto bytes = b.build();
    bytes[6] = 0x02;  // low 16 bits of the version word: 0x02B3 = 691
    bytes[7] = 0xB3;
    std::string err;
    CHECK(!Package::load("V", bytes, &err));
    CHECK(err.find("691") != std::string::npos);
}

TEST(package_reads_tables) {
    auto bytes = build_addone_package();
    std::string err;
    auto p = Package::load("TestPkg", bytes, &err);
    CHECK(p != nullptr);
    if (!p) { std::printf("    %s\n", err.c_str()); return; }
    CHECK_EQ(p->summary().version, 690);
    CHECK_EQ(p->summary().engine_version, 6759);
    CHECK_EQ(p->exports().size(), size_t(4));
    CHECK_EQ(p->imports().size(), size_t(4));
    CHECK(p->path_of(2) == "Thing.AddOne");
    CHECK(p->class_name_of_export(1) == "Function");
}

TEST(linker_parses_fields_and_bytecode) {
    Linker lk;
    lk.add_package(Package::load("TestPkg", build_addone_package(), nullptr));
    lk.link();
    const LinkStats& st = lk.stats();
    for (const auto& e : lk.errors()) std::printf("    linker: %s\n", e.c_str());
    CHECK_EQ(st.fields_parsed, 4);
    CHECK_EQ(st.fields_failed, 0);
    CHECK_EQ(st.scripts, 1);
    CHECK_EQ(st.scripts_ok, 1);
    auto* fn = static_cast<Function*>(lk.find("TestPkg.Thing.AddOne"));
    CHECK(fn && fn->kind == ObjKind::Function);
    if (!fn) return;
    CHECK_EQ(fn->script_size_mem, 16);
    CHECK_EQ(int(fn->script.size()), 16);
    CHECK_EQ(fn->num_parms, 2);
    CHECK(fn->return_prop && names().str(fn->return_prop->name) == "ReturnValue");
    CHECK_EQ(fn->parms_size, 8);
    // The local variable reference became a runtime object id in an 8-byte slot.
    Object* a = lk.find("TestPkg.Thing.AddOne.A");
    CHECK(a != nullptr);
    if (a) CHECK_EQ(mem_u32(&fn->script[3]), a->id);
    auto* cls = lk.find_class("TestPkg.Thing");
    CHECK(cls && lk.find_function(cls, names().make("AddOne")) == fn);
    CHECK(lk.natives_by_index().empty());
}

TEST(transcoder_rejects_unknown_token) {
    auto bytes = build_addone_package(/*bad_token=*/true);
    Linker lk;
    lk.add_package(Package::load("TestPkg", bytes, nullptr));
    lk.link();
    CHECK_EQ(lk.stats().scripts_failed, 1);
    bool found = false;
    for (const auto& e : lk.errors()) found |= e.find("unknown token 0x4C") != std::string::npos;
    CHECK(found);
}
