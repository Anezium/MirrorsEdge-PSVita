#include "cache_hash.h"
#include "core/vfs.h"
#include <cstdio>

namespace amr {
bool sha256_file(const std::string& path,uint64_t* size,Sha256Digest* hash) {
    std::FILE* f=amr::vfs::open_stdio(path.c_str()); if (!f) return false;
    Sha256 h; uint64_t total=0; uint8_t buf[65536]; size_t n;
    while ((n=std::fread(buf,1,sizeof buf,f))!=0) {h.update(buf,n);total+=n;}
    bool ok=!std::ferror(f);std::fclose(f);*size=total;*hash=h.digest();return ok;
}
bool cache_hash_file(const std::string& path, uint64_t* size, uint64_t* hash) {
    std::FILE* f=amr::vfs::open_stdio(path.c_str());
    if (!f) return false;
    CacheHash h; uint64_t total=0; uint8_t buf[65536];
    size_t n;
    while ((n=std::fread(buf,1,sizeof buf,f))!=0) { h.update(buf,n); total+=n; }
    bool ok=!std::ferror(f); std::fclose(f);
    *size=total; *hash=h.digest(); return ok;
}
}  // namespace amr
