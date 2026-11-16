#include "core/collision_cook.h"
#include "core/activation_bundle.h"
#include "test.h"
#include "pkg_builder.h"
#include "core/level_collision.h"
#include "core/linker.h"
#include "core/cache_hash.h"
#include "core/scenario.h"
#include <cstdio>
#include <cstring>
#include <unistd.h>
using namespace amr;
namespace {
struct File {
 std::string path;
 File(){char p[]="/tmp/amr-do-unit-XXXXXX";int fd=mkstemp(p);if(fd>=0)close(fd);path=p;}
 ~File(){std::remove(path.c_str());}
 std::vector<uint8_t> read(){auto* f=std::fopen(path.c_str(),"rb");std::fseek(f,0,SEEK_END);std::vector<uint8_t>b(size_t(std::ftell(f)));std::rewind(f);std::fread(b.data(),1,b.size(),f);std::fclose(f);return b;}
 void write(const std::vector<uint8_t>& b){auto* f=std::fopen(path.c_str(),"wb");std::fwrite(b.data(),1,b.size(),f);std::fclose(f);}
};
std::vector<uint8_t> key{1,2,3,4,5,6,7,8};
void geometry(CollisionGeometry& g){for(int i=0;i<30;++i)g.add_box({float(i*10),0,0},{2,3,4});g.finalize();}
void rehash(std::vector<uint8_t>& b){CacheHash h;h.update(b.data(),128);h.update(b.data()+136,b.size()-136);uint64_t n=h.digest();std::memcpy(b.data()+128,&n,8);}
}
TEST(level_collision_one_block_roundtrip) {
 Linker lk;CollisionGeometry a,b;geometry(a);File f;std::string err;
 CHECK(a.save_level_cooked(f.path,lk,key,{},&err));CHECK(b.load_level_cooked(f.path,lk,key,{},&err));
 CHECK(b.resident_block()!=nullptr);CHECK(a.same_triangles(b,&err));
 for(int x=-5;x<310;++x){auto h=a.line_trace({float(x),0,20},{float(x),0,-20});auto j=b.line_trace({float(x),0,20},{float(x),0,-20});CHECK_EQ(h.hit,j.hit);CHECK_EQ(h.triangle,j.triangle);CHECK(!std::memcmp(&h.time,&j.time,4));CHECK(!std::memcmp(&h.normal,&j.normal,12));CollisionHit p,q;CHECK_EQ(a.point_check({float(x),0,0},{2,2,2},&p),b.point_check({float(x),0,0},{2,2,2},&q));CHECK_EQ(p.triangle,q.triangle);}
}
TEST(level_collision_rejects_corruption_and_stale_identity) {
 Linker lk;CollisionGeometry a,b;geometry(a);File f;std::string err;
 CHECK(a.save_level_cooked(f.path,lk,key,{},&err));auto original=f.read();
 auto stale=key;stale[0]^=1;CHECK(!b.load_level_cooked(f.path,lk,stale,{},&err));CHECK(!b.resident_block());
 for(size_t offset:{size_t(4),size_t(8),size_t(160),original.size()-1}){auto bytes=original;bytes[offset]^=0x80;f.write(bytes);CHECK(!b.load_level_cooked(f.path,lk,key,{},&err));CHECK(!b.resident_block());CHECK_EQ(b.triangle_count(),0u);}
 // A repaired hash cannot hide an out-of-range vertex reference.
 auto bytes=original;uint32_t nv;std::memcpy(&nv,bytes.data()+16,4);size_t tri=160+key.size()+size_t(nv)*12;uint32_t bad=UINT32_MAX;std::memcpy(bytes.data()+tri,&bad,4);rehash(bytes);f.write(bytes);
 CHECK(!b.load_level_cooked(f.path,lk,key,{},&err));CHECK(err=="ALC1: triangle/order index");
}
TEST(level_collision_empty_cache) {
 Linker lk;CollisionGeometry a,b;a.finalize();File f;std::string err;
 CHECK(a.save_level_cooked(f.path,lk,key,{},&err));CHECK(b.load_level_cooked(f.path,lk,key,{},&err));CHECK(a.same_triangles(b,&err));
 CHECK(!b.line_trace({0,0,1},{0,0,-1}).hit);CHECK(!b.point_check({},{1,1,1}));CHECK(!b.contains({},10));
}
TEST(level_collision_config_and_scripted_stream) {
 RunConfig cfg;std::string err;
 CHECK(parse_run_config("level_collision 1\nstream_request 60:Chapter1_W1_VoT_06b\n",&cfg,&err));CHECK(cfg.level_collision);CHECK(cfg.stream_request=="60:Chapter1_W1_VoT_06b");
 for(const char* bad:{"level_collision 2\n","stream_request -1:X\n","stream_request 1x:X\n","stream_request 1:\n","stream_request X\n"})CHECK(!parse_run_config(bad,&cfg,&err));
}
TEST(level_collision_adopt_drop_keeps_resident_bytes) {
 Linker lk;File f;std::string err;CollisionGeometry original;geometry(original);
 CHECK(original.save_level_cooked(f.path,lk,key,{},&err));
 LevelCollisionWorld world;
 auto first=std::make_unique<CollisionGeometry>();CHECK(first->load_level_cooked(f.path,lk,key,{},&err));
 const void* block=first->resident_block();CHECK(world.adopt("first",std::move(first)));
 for(int i=0;i<20;++i) {
  auto next=std::make_unique<CollisionGeometry>();CHECK(next->load_level_cooked(f.path,lk,key,{},&err));
  CHECK(world.adopt("second",std::move(next)));CHECK_EQ(world.size(),2u);
  CHECK(world.level("first")->resident_block()==block);CHECK(original.same_triangles(*world.level("first"),&err));
  world.drop("second");CHECK_EQ(world.size(),1u);CHECK(world.level("first")->resident_block()==block);
  CHECK(original.same_triangles(*world.level("first"),&err));
 }
 SweepHit hit;CHECK(world.sweep_cylinder({0,0,20},{0,0,-20},1,1,&hit));CHECK(hit.hit);
 world.drop("first");CHECK_EQ(world.stats().bytes,0u);CHECK(!world.trace({0,0,20},{0,0,-20}).hit);
}
TEST(level_collision_tie_order_is_explicit_and_opt_in) {
 // Coincident opposite-winding surfaces expose why default gameplay cannot
 // silently change to per-level traversal while the parity gate remains open.
 LevelCollisionWorld world;auto a=std::make_unique<CollisionGeometry>();auto b=std::make_unique<CollisionGeometry>();
 a->add_triangle({-5,-5,0},{5,-5,0},{0,5,0});a->finalize();
 b->add_triangle({0,5,0},{5,-5,0},{-5,-5,0});b->finalize();
 CHECK(world.adopt("a",std::move(a)));CHECK(world.adopt("b",std::move(b)));
 CHECK(world.trace({0,0,5},{0,0,-5}).normal.z>0);
 world.drop("a");CHECK(world.trace({0,0,5},{0,0,-5}).normal.z<0);
 RunConfig defaults;ScenarioOptions options;CHECK(!defaults.level_collision);CHECK(!options.level_collision);
}
TEST(level_collision_identity_ignores_unrelated_residency_and_slot_ids) {
 amrtest::PkgBuilder one,two;
 auto raw_object=[](amrtest::PkgBuilder& b){int core=b.import("Core","Package",0,"Core");return b.import("Core","Class",core,"Object");};
 int cls_one=raw_object(one),cls_two=raw_object(two);
 one.add_export(cls_one,0,0,"MeshA");one.add_export(cls_one,0,0,"MeshB");two.add_export(cls_two,0,0,"Other");
 File first,second,config;first.write(one.build());second.write(two.build());config.write({1,2,3});
 Linker a,b;std::string err;
 a.add_package(Package::load_file(first.path,&err));a.add_package(Package::load_file(second.path,&err));CHECK(a.link());
 b.add_package(Package::load_file(second.path,&err));b.add_package(Package::load_file(first.path,&err));CHECK(b.link());
 auto* ap=a.packages()[0].get();auto* bp=b.packages()[1].get();
 Class component;component.name=names().make("StaticMeshComponent");
 for(int i=1;i<=2;++i){a.resolve(ap,i)->cls=&component;b.resolve(bp,i)->cls=&component;}
 LevelCollisionIdentity x,y;CHECK(level_collision_identity(a,ap->name(),config.path,&x,&err));
 CHECK(level_collision_identity(b,bp->name(),config.path,&y,&err));CHECK(x.key==y.key);CHECK(x.digest==y.digest);
 // Recycled slots must not leak into the placed-input reference snapshot.
 b.resolve(bp,1)->id+=1234;b.resolve(bp,2)->id+=4321;
 CHECK(level_collision_identity(b,bp->name(),config.path,&y,&err));CHECK(x.key==y.key);
 Linker alone;alone.add_package(Package::load_file(first.path,&err));CHECK(alone.link());
 auto* only=alone.packages()[0].get();for(int i=1;i<=2;++i)alone.resolve(only,i)->cls=&component;
 CHECK(level_collision_identity(alone,only->name(),config.path,&y,&err));CHECK(x.key==y.key);
 config.write({1,2,4});CHECK(level_collision_identity(b,bp->name(),config.path,&y,&err));CHECK(x.key!=y.key);
 // Same-size changed source content cannot use the old key.
 config.write({1,2,3});
 auto bytes=first.read();bytes.back()^=1;first.write(bytes);
 CHECK(level_collision_identity(a,ap->name(),config.path,&y,&err));CHECK(x.digest!=y.digest);
}
TEST(level_collision_group_relocation_uses_source_names) {
 amrtest::PkgBuilder builder;builder.add_export(0,0,0,"Owner");builder.add_export(0,0,0,"Component");
 Linker a,b;std::string err;
 a.add_package(Package::load("Level",builder.build(),&err));CHECK(a.link());
 amrtest::PkgBuilder extra;extra.add_export(0,0,0,"Other");
 b.add_package(Package::load("Extra",extra.build(),&err));b.add_package(Package::load("Level",builder.build(),&err));CHECK(b.link());
 CollisionGeometry original,loaded;auto* p=a.packages()[0].get();auto* q=b.packages()[1].get();
 original.add_box({0,0,0},{1,1,1},a.resolve(p,1),a.resolve(p,2));original.finalize();
 File f;CHECK(original.save_level_cooked(f.path,a,key,{"Level"},&err));CHECK(loaded.load_level_cooked(f.path,b,key,{"Level"},&err));
 auto hit=loaded.line_trace({0,0,5},{0,0,-5});CHECK(hit.hit);CHECK(hit.actor==b.resolve(q,1));CHECK(hit.component==b.resolve(q,2));CHECK(hit.actor!=a.resolve(p,1));
}

TEST(level_collision_source_policy_separates_cache_identity) {
 Linker lk; std::vector<uint8_t> legacy, cooked, again;
 set_cooked_collision_flags(false); collision_cache_inputs(lk,{},&legacy,true);
 set_cooked_collision_flags(true); collision_cache_inputs(lk,{},&cooked,true);
 set_cooked_collision_flags(false); collision_cache_inputs(lk,{},&again,true);
 CHECK(legacy==again); CHECK(legacy!=cooked);
}

TEST(level_collision_sync_bundle_missing_identity_fails_closed) {
 Linker lk; LevelCollisionWorld world; std::string error;
 bundle_config({true,"/absent-ec-bundles",std::string(64,'a')});
 CHECK(!world.add(lk,"MissingLevel",&error));
 bundle_config({});
 CHECK(error.find("collision bundle REQUIRED:")==0);
 CHECK_EQ(world.fallbacks(),0);
}
