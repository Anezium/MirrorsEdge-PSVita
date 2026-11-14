#include "cache_hash.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
namespace amr {
namespace {
constexpr uint32_t p1=2654435761u, p2=2246822519u, p3=3266489917u,
                   p4=668265263u, p5=374761393u;
uint32_t rot(uint32_t x, unsigned n) { return (x << n) | (x >> (32-n)); }
uint32_t word(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
}
uint32_t seed(int lane) { return lane ? 0x9e3779b1u : 0; }
}
CacheHash::CacheHash() {
    for (int l=0;l<2;++l) {
        state_[l][0]=seed(l)+p1+p2; state_[l][1]=seed(l)+p2;
        state_[l][2]=seed(l); state_[l][3]=seed(l)-p1;
    }
}
void CacheHash::block(const uint8_t* p) {
    for (int l=0;l<2;++l) for (int i=0;i<4;++i)
        state_[l][i]=rot(state_[l][i]+word(p+i*4)*p2,13)*p1;
}
void CacheHash::update(const void* data, size_t n) {
    if (!n) return;
    const auto* p=static_cast<const uint8_t*>(data);
    size_+=n;
    if (tail_size_) {
        size_t take=std::min(n,16-tail_size_);
        std::memcpy(tail_+tail_size_,p,take); tail_size_+=take; p+=take; n-=take;
        if (tail_size_==16) { block(tail_); tail_size_=0; }
    }
    while (n>=16) { block(p); p+=16; n-=16; }
    if (n) { std::memcpy(tail_,p,n); tail_size_=n; }
}
uint64_t CacheHash::digest() const {
    uint64_t result=0;
    for (int l=0;l<2;++l) {
        uint32_t h=size_>=16 ? rot(state_[l][0],1)+rot(state_[l][1],7)+
            rot(state_[l][2],12)+rot(state_[l][3],18) : seed(l)+p5;
        h+=uint32_t(size_);
        size_t i=0;
        for (;i+4<=tail_size_;i+=4) h=rot(h+word(tail_+i)*p3,17)*p4;
        for (;i<tail_size_;++i) h=rot(h+tail_[i]*p5,11)*p1;
        h^=h>>15; h*=p2; h^=h>>13; h*=p3; h^=h>>16;
        result|=uint64_t(h)<<(l*32);
    }
    return result;
}
bool cache_hash_file(const std::string& path, uint64_t* size, uint64_t* hash) {
    std::FILE* f=std::fopen(path.c_str(),"rb");
    if (!f) return false;
    CacheHash h; uint64_t total=0; uint8_t buf[65536];
    size_t n;
    while ((n=std::fread(buf,1,sizeof buf,f))!=0) { h.update(buf,n); total+=n; }
    bool ok=!std::ferror(f); std::fclose(f);
    *size=total; *hash=h.digest(); return ok;
}
}  // namespace amr
