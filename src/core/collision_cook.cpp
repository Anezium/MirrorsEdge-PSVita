#include "collision_cook.h"
#include "collision.h"
#include "cache_hash.h"
#include "collision_revision.h"
#include "linker.h"
#include "props.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <sys/stat.h>

namespace amr {
namespace {
constexpr uint32_t kHeader=144;
void put32(std::vector<uint8_t>& v, uint32_t n) {
    for (int i=0;i<4;++i) v.push_back(uint8_t(n>>(8*i)));
}
uint32_t get32(const uint8_t* p) {
    return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;
}
void put64(std::vector<uint8_t>& v, uint64_t n) { put32(v,uint32_t(n)); put32(v,uint32_t(n>>32)); }
void text(std::vector<uint8_t>& v, const std::string& s) {
    put32(v,uint32_t(s.size())); v.insert(v.end(),s.begin(),s.end());
}
bool little_endian() { uint32_t n=1; return *reinterpret_cast<uint8_t*>(&n)==1; }
std::string errtext(const char* s) { return std::string("ACC1: ")+s; }
// Stats are semantic counters only, never native size_t or struct padding.
#define COOK_COUNTERS(X) X(levels) X(bsp_models) X(bsp_triangles) X(brush_models) \
 X(brush_triangles) X(mesh_instances) X(mesh_triangles) X(convex_hulls) \
 X(convex_triangles) X(boxes) X(box_triangles) X(spheres) X(sphere_triangles) \
 X(sphyls) X(missing_meshes) X(bad_exports)
}

namespace {
struct SourceIdentity { std::string name; uint64_t size; Sha256Digest hash; };
struct Identity {
    std::string revision, pack_id;
    std::vector<std::string> levels;
    std::vector<SourceIdentity> sources;
    uint64_t config_size = 0;
    Sha256Digest config_hash{};
};
bool parse_identity(const std::vector<uint8_t>& data, Identity* id, size_t* used) {
    size_t at=0; bool ok=true;
    auto u32=[&]() { if (data.size()-at<4) {ok=false;return 0u;}
        uint32_t n=get32(data.data()+at);at+=4;return n; };
    auto str=[&]() {uint32_t n=u32();if(n>data.size()-at) {ok=false;return std::string();}
        std::string v(reinterpret_cast<const char*>(data.data()+at),n);at+=n;return v;};
    auto digest=[&](uint64_t* size,Sha256Digest* hash) {
        if(data.size()-at<40) {ok=false;return;}
        *size=uint64_t(get32(data.data()+at))|(uint64_t(get32(data.data()+at+4))<<32);
        at+=8;std::memcpy(hash->data(),data.data()+at,32);at+=32;
    };
    auto hex=[](const std::string& t) { return t.size()==64 &&
        t.find_first_not_of("0123456789abcdef")==std::string::npos; };
    id->revision=str();id->pack_id=str();
    if(!ok || !hex(id->revision) || !hex(id->pack_id)) return false;
    uint32_t count=u32();if(count>data.size()/4) return false;
    for(uint32_t i=0;i<count && ok;++i) id->levels.push_back(str());
    count=u32();if(count>data.size()/44) return false;
    for(uint32_t i=0;i<count && ok;++i) {
        SourceIdentity source;source.name=str();digest(&source.size,&source.hash);
        if(source.name.empty() || source.name.find_first_of("/\\:")!=std::string::npos ||
           source.name.find("..")!=std::string::npos) return false;
        id->sources.push_back(source);
    }
    digest(&id->config_size,&id->config_hash);*used=at;return ok;
}
void source_digest(std::vector<uint8_t>& out,uint64_t size,const Sha256Digest& hash) {
    put64(out,size);out.insert(out.end(),hash.begin(),hash.end());
}
}

bool collision_cache_key(Linker& lk, const std::vector<std::string>& levels,
                         const std::string& coalesced, std::vector<uint8_t>* out,
                         std::string* error, const std::string& cache_file,
                         const std::string& pack_id_file, bool verify,
                         CollisionIdentityCost* cost) {
    CollisionIdentityCost local; if(!cost) cost=&local; *cost={};out->clear();
    auto fail=[&](const std::string& why) {if(error) *error=why;out->clear();return false;};
    uint64_t config_size=0; Sha256 empty; Sha256Digest config_hash=empty.digest();
    // Config is small and may change independently of package deployment.
    if(!coalesced.empty()) {
        if(!sha256_file(coalesced,&config_size,&config_hash)) return fail("cannot hash config");
        cost->bytes_read+=config_size;
    }
    if(!cache_file.empty()) {
        std::unique_ptr<std::FILE,decltype(&std::fclose)> f(std::fopen(cache_file.c_str(),"rb"),std::fclose);
        uint8_t h[kHeader];
        if(!f || std::fread(h,1,kHeader,f.get())!=kHeader) return fail("cache identity header absent/truncated");
        cost->bytes_read+=kHeader;
        const uint32_t n=get32(h+136);
        if(std::memcmp(h,"ACC1",4) || get32(h+4)!=2 || get32(h+8)!=kHeader ||
           n>get32(h+16) || n>1024*1024 || !n) return fail("cache identity header/version");
        std::vector<uint8_t> prefix(n);
        if(std::fread(prefix.data(),1,n,f.get())!=n) return fail("cache identity truncated");
        cost->bytes_read+=n;
        Identity identity;size_t used=0;
        if(!parse_identity(prefix,&identity,&used) || used!=n) return fail("malformed source identity");
        if(identity.revision!=AMR_COLLISION_REVISION) return fail("core revision mismatch");
        if(identity.levels!=levels || identity.sources.size()!=lk.packages().size())
            return fail("ordered level/package set mismatch");
        if(identity.config_size!=config_size || identity.config_hash!=config_hash) return fail("config identity mismatch");
        std::unique_ptr<std::FILE,decltype(&std::fclose)> stamp(std::fopen(pack_id_file.c_str(),"rb"),std::fclose);
        char pack[66];size_t got=stamp ? std::fread(pack,1,sizeof pack,stamp.get()):0;
        cost->bytes_read+=got;
        if(got!=65 || pack[64]!='\n' || std::string(pack,64)!=identity.pack_id)
            return fail("pack-id absent/mismatch");
        for(size_t i=0;i<identity.sources.size();++i) {
            const SourceIdentity& source=identity.sources[i];const auto& p=lk.packages()[i];
            if(source.name!=p->name()) return fail("ordered package identity mismatch");
            struct stat st{};++cost->package_stats;
            if(p->source_path().empty() || ::stat(p->source_path().c_str(),&st) ||
               !S_ISREG(st.st_mode) || st.st_size<0 || uint64_t(st.st_size)!=source.size)
                return fail("source package size/exists mismatch: "+source.name);
            if(verify) {
                uint64_t size=0;Sha256Digest hash{};
                if(!sha256_file(p->source_path(),&size,&hash)) return fail("cannot verify source "+source.name);
                cost->bytes_read+=size;cost->package_bytes_read+=size;
                if(size!=source.size || hash!=source.hash) return fail("source SHA256 mismatch: "+source.name);
            }
        }
        *out=std::move(prefix);
    } else {
        // Drafts are deliberately unbound. Stage verifies these SHA256s against
        // copied files, supplies the pack id, and rehashes the ACC1 envelope.
        text(*out,AMR_COLLISION_REVISION);text(*out,std::string(64,'0'));
        put32(*out,uint32_t(levels.size()));for(const auto& s:levels) text(*out,s);
        put32(*out,uint32_t(lk.packages().size()));
        for(const auto& p:lk.packages()) {
            uint64_t size=0;Sha256Digest hash{};
            if(!p->source_path().empty()) {
                if(!sha256_file(p->source_path(),&size,&hash)) return fail("cannot hash package "+p->name());
                cost->bytes_read+=size;cost->package_bytes_read+=size;
            } else {
                size=p->bytes().size();Sha256 sha;sha.update(p->bytes().data(),size);hash=sha.digest();
            }
            if(size!=p->file_size()) return fail("source size changed: "+p->name());
            text(*out,p->name());source_digest(*out,size,hash);
        }
        source_digest(*out,config_size,config_hash);
    }
    collision_cache_inputs(lk,levels,out);
    while(out->size()%4) out->push_back(0);
    if(error) error->clear();return true;
}

bool CollisionGeometry::save_cooked(const std::string& path, Linker& lk,
                                   const std::vector<uint8_t>& key, std::string* error) const {
    static_assert(sizeof(Vec3)==12 && sizeof(Triangle)==16 && sizeof(BvhNode)==32,"ACC1 ABI");
    auto fail=[&](const char* s) { if(error) *error=errtext(s); return false; };
    if (!little_endian() || key.empty() || key.size()%4) return fail("invalid platform/key");
    std::vector<uint8_t> groups, notes;
    auto ref=[&](Object* o) {
        if (!o) { put32(groups,UINT32_MAX); put32(groups,0); return true; }
        for (size_t i=0;i<lk.packages().size();++i) if (lk.packages()[i].get()==o->package &&
            o->export_index>=0 && lk.resolve(o->package,o->export_index+1)==o) {
            put32(groups,uint32_t(i)); put32(groups,uint32_t(o->export_index)); return true;
        }
        return false;
    };
    for (const Group& g:groups_) {
        if (!ref(g.actor) || !ref(g.component)) return fail("unrelocatable group");
        put32(groups,uint32_t(g.source)|(uint32_t(g.blocks)<<8));
    }
    for (const auto& s:notes_) text(notes,s);
    const uint64_t total=kHeader+uint64_t(key.size())+vertices_.size()*12ull+
        triangles_.size()*20ull+nodes_.size()*32ull+groups.size()+notes.size();
    if (total>uint64_t(INT32_MAX)) return fail("file exceeds 32-bit budget");
    std::vector<uint8_t> header{'A','C','C','1'};
    for (uint32_t n:{2u,kHeader,uint32_t(total),uint32_t(key.size()),uint32_t(vertices_.size()),
                    uint32_t(triangles_.size()),uint32_t(groups_.size()),uint32_t(nodes_.size()),
                    uint32_t(notes.size())}) put32(header,n);
    const auto* bounds=reinterpret_cast<const uint8_t*>(&bmin_);
    header.insert(header.end(),bounds,bounds+12);
    bounds=reinterpret_cast<const uint8_t*>(&bmax_); header.insert(header.end(),bounds,bounds+12);
#define WRITE_COUNTER(n) put32(header,uint32_t(stats_.n));
    COOK_COUNTERS(WRITE_COUNTER)
#undef WRITE_COUNTER
    header.resize(kHeader,0);
    Identity identity;size_t identity_size=0;
    if(parse_identity(key,&identity,&identity_size))
        for(int i=0;i<4;++i) header[136+i]=uint8_t(identity_size>>(i*8));
    std::unique_ptr<std::FILE,decltype(&std::fclose)> f(std::fopen(path.c_str(),"wb"),std::fclose);
    if (!f) return fail("cannot create file (parent directory must exist)");
    bool ok=std::fwrite(header.data(),1,header.size(),f.get())==header.size();
    CacheHash hash; hash.update(header.data(),128); hash.update(header.data()+136,8);
    auto write=[&](const void* p,size_t n) { hash.update(p,n); ok=ok && std::fwrite(p,1,n,f.get())==n; };
    write(key.data(),key.size()); write(vertices_.data(),vertices_.size()*12);
    write(triangles_.data(),triangles_.size()*16); write(order_.data(),order_.size()*4);
    write(nodes_.data(),nodes_.size()*32); write(groups.data(),groups.size()); write(notes.data(),notes.size());
    const uint64_t digest=hash.digest();
    ok=ok && std::fseek(f.get(),128,SEEK_SET)==0 && std::fwrite(&digest,1,8,f.get())==8;
    ok=ok && std::fflush(f.get())==0;
    if (!ok) return fail("write failed");
    if (error) error->clear();
    return true;
}

bool CollisionGeometry::load_cooked(const std::string& path, Linker& lk,
                                   const std::vector<uint8_t>& key, std::string* error) {
    auto fail=[&](const char* s) {
        clear();
        // Do not retain a rejected file's allocations before the fallback build.
        std::vector<Vec3>().swap(vertices_); std::vector<Triangle>().swap(triangles_);
        std::vector<uint32_t>().swap(order_); std::vector<BvhNode>().swap(nodes_);
        std::vector<Group>().swap(groups_); bmin_=bmax_=Vec3{0,0,0};
        if(error) *error=errtext(s);
        return false;
    };
    // Read straight into final vectors: no whole-file copy, scratch is bounded.
    std::unique_ptr<std::FILE,decltype(&std::fclose)> f(std::fopen(path.c_str(),"rb"),std::fclose);
    if (!f) return fail("file absent");
    uint8_t h[kHeader];
    if (!little_endian() || std::fread(h,1,kHeader,f.get())!=kHeader ||
        std::memcmp(h,"ACC1",4) || get32(h+4)!=2 || get32(h+8)!=kHeader)
        return fail("header/version mismatch");
    const uint32_t total=get32(h+12), nk=get32(h+16), nv=get32(h+20), nt=get32(h+24),
        ng=get32(h+28), nn=get32(h+32), ns=get32(h+36);
    if (nk!=key.size() || !nk || nk%4 || total>uint32_t(INT32_MAX) ||
        uint64_t(kHeader)+nk+uint64_t(nv)*12+uint64_t(nt)*20+uint64_t(nn)*32+
            uint64_t(ng)*20+ns!=total || ns>1024*1024 || (nt && (!nv || !ng || !nn)) || (!nt && (nv || ng || nn)))
        return fail("invalid lengths/key size");
    if (std::fseek(f.get(),0,SEEK_END) || std::ftell(f.get())!=long(total) ||
        std::fseek(f.get(),kHeader,SEEK_SET)) return fail("file length mismatch");
    std::vector<uint8_t> stored_key(nk);
    CacheHash hash; hash.update(h,128); hash.update(h+136,8);
    auto read=[&](void* p,size_t n) {
        if (std::fread(p,1,n,f.get())!=n) return false;
        hash.update(p,n); return true;
    };
    if (!read(stored_key.data(),nk) || stored_key!=key) return fail("source/config/converter key mismatch");
    clear();
    try {
        vertices_.resize(nv); triangles_.resize(nt); order_.resize(nt); nodes_.resize(nn); groups_.reserve(ng);
        if (!read(vertices_.data(),size_t(nv)*12) || !read(triangles_.data(),size_t(nt)*16) ||
            !read(order_.data(),size_t(nt)*4) || !read(nodes_.data(),size_t(nn)*32)) return fail("truncated arrays");
        bool valid=true;
        auto ref=[&](const uint8_t* p)->Object* {
            uint32_t pkg=get32(p), ex=get32(p+4);
            if (pkg==UINT32_MAX && ex==0) return nullptr;
            if (pkg>=lk.packages().size() || ex>=lk.packages()[pkg]->exports().size()) {valid=false; return nullptr;}
            Object* o=lk.resolve(lk.packages()[pkg].get(),int32_t(ex)+1);
            if (!o) valid=false;
            return o;
        };
        for (uint32_t i=0;i<ng;++i) {
            uint8_t row[20]; if (!read(row,20)) return fail("truncated groups");
            Group g; g.actor=ref(row); g.component=ref(row+8);
            uint32_t flags=get32(row+16);
            if (!valid || flags>>16 || (flags&255)>uint8_t(CollisionSource::Synthetic) ||
                ((flags>>8)&255)>3) return fail("invalid group reference/flags");
            g.source=uint8_t(flags); g.blocks=uint8_t(flags>>8);
            g.actor_collision=g.actor && g.actor->cls ? g.actor->cls->find_prop(names().make("bCollideActors")):nullptr;
            g.component_collision=g.component && g.component->cls ? g.component->cls->find_prop(names().make("CollideActors")):nullptr;
            groups_.push_back(g);
        }
        std::vector<uint8_t> notes(ns); if (!read(notes.data(),ns)) return fail("truncated notes");
        for (size_t at=0;at<ns;) {
            if (ns-at<4) return fail("bad notes");
            uint32_t n=get32(notes.data()+at); at+=4;
            if (n>ns-at) return fail("bad note length");
            notes_.emplace_back(reinterpret_cast<const char*>(notes.data()+at),n); at+=n;
        }
    } catch (const std::exception&) { return fail("allocation failed"); }
    uint64_t expected=uint64_t(get32(h+128))|(uint64_t(get32(h+132))<<32);
    if (hash.digest()!=expected) return fail("payload hash mismatch");
    // Validate every reference once before queries can dereference it.
    for (const Triangle& t:triangles_)
        if (t.v[0]>=nv || t.v[1]>=nv || t.v[2]>=nv || t.group>=ng) return fail("triangle index");
    for (uint32_t t:order_) if (t>=nt) return fail("order index");
    size_t leaves=0;
    // A depth-first binary tree must consume each subtree contiguously. This
    // also bounds traversal depth and proves leaf ranges cover the whole order.
    struct Frame { uint32_t index, end, begin, count, depth; };
    std::vector<Frame> stack;
    if (nn) stack.push_back({0,nn,0,nt,0});
    while (!stack.empty()) {
        Frame f0=stack.back(); stack.pop_back();
        if (f0.index>=f0.end || f0.depth>63) return fail("BVH depth/range");
        const BvhNode& n=nodes_[f0.index];
        if (n.count) {
            if (n.count>6 || f0.index+1!=f0.end || n.start!=f0.begin || n.count!=f0.count)
                return fail("BVH leaf range");
            ++leaves;
        } else {
            if (n.start<=f0.index+1 || n.start>=f0.end || f0.count<=6) return fail("BVH child");
            uint32_t left=f0.count/2;
            stack.push_back({n.start,f0.end,f0.begin+left,f0.count-left,f0.depth+1});
            stack.push_back({f0.index+1,n.start,f0.begin,left,f0.depth+1});
        }
    }
    std::memcpy(&bmin_,h+40,12); std::memcpy(&bmax_,h+52,12);
    size_t counter=64;
#define READ_COUNTER(n) stats_.n=get32(h+counter); counter+=4;
    COOK_COUNTERS(READ_COUNTER)
#undef READ_COUNTER
    stats_.triangles=nt; stats_.vertices=nv; stats_.groups=ng; stats_.bvh_nodes=nn; stats_.bvh_leaves=leaves;
    stats_.vertex_bytes=vertices_.capacity()*sizeof(Vec3); stats_.triangle_bytes=triangles_.capacity()*sizeof(Triangle);
    stats_.order_bytes=order_.capacity()*4; stats_.bvh_bytes=nodes_.capacity()*sizeof(BvhNode);
    stats_.group_bytes=groups_.capacity()*sizeof(Group);
    stats_.bytes=stats_.vertex_bytes+stats_.triangle_bytes+stats_.order_bytes+stats_.bvh_bytes+stats_.group_bytes;
    if (error) error->clear();
    return true;
}

bool CollisionGeometry::byte_identical(const CollisionGeometry& o, std::string* error) const {
    auto fail=[&](const char* s) { if(error) *error=s; return false; };
    auto same=[](const auto& a,const auto& b) {
        return a.size()==b.size() && (a.empty() || !std::memcmp(a.data(),b.data(),a.size()*sizeof(a[0])));
    };
    if (!same(vertices_,o.vertices_)) return fail("vertex bytes");
    if (!same(triangles_,o.triangles_)) return fail("triangle bytes");
    if (!same(order_,o.order_)) return fail("order lookup bytes");
    if (!same(nodes_,o.nodes_)) return fail("BVH bytes");
    if (std::memcmp(&bmin_,&o.bmin_,12) || std::memcmp(&bmax_,&o.bmax_,12)) return fail("bounds bytes");
    if (groups_.size()!=o.groups_.size()) return fail("group count");
    for (size_t i=0;i<groups_.size();++i) {
        const Group& a=groups_[i]; const Group& b=o.groups_[i];
        if (a.actor!=b.actor || a.component!=b.component || a.actor_collision!=b.actor_collision ||
            a.component_collision!=b.component_collision || a.source!=b.source || a.blocks!=b.blocks)
            return fail("relocated group fields");
    }
#define COMPARE_COUNTER(n) if (stats_.n!=o.stats_.n) return fail("counter " #n);
    COOK_COUNTERS(COMPARE_COUNTER)
#undef COMPARE_COUNTER
    if (notes_!=o.notes_) return fail("notes");
    if (error) error->clear();
    return true;
}
}  // namespace amr
