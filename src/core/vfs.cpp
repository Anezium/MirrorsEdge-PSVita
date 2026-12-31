#include "core/read_witness.h"
#include "vfs.h"
#include "mpk2_vfs.h"
#include "mpk2_format.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#endif
#include "body_blob.h"
#include "cache_hash.h"
#include "lz_block.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#ifdef __vita__
#include <psp2/io/fcntl.h>
#include <psp2/io/dirent.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace amr::vfs {
uint64_t Index::data_start() const {
    return (64ull + 24ull*header.entries + 32ull*header.payloads +
            8ull*header.blocks + header.strings + 4095) & ~4095ull;
}
uint32_t Index::checksum() const {
    auto crc = body_blob_crc32(&header,56);
    crc = body_blob_crc32(entries.data(),entries.size()*sizeof(MpkEntry),crc);
    crc = body_blob_crc32(payloads.data(),payloads.size()*sizeof(MpkPayload),crc);
    crc = body_blob_crc32(blocks.data(),blocks.size()*sizeof(MpkBlock),crc);
    return body_blob_crc32(paths.data(),paths.size(),crc);
}
namespace {
char fold(char c) {
    if (c == '\\') return '/';
    return c >= 'A' && c <= 'Z' ? char(c + ('a'-'A')) : c;
}
size_t normalize_into(std::string_view path, char* dst) {
    size_t n = path.size();
    for (size_t i = 0; i < n; ++i) dst[i] = fold(path[i]);
    while (n > 1 && dst[n-1] == '/') --n;
    return n;
}
} // namespace
std::string normalize(std::string path) {
    path.resize(normalize_into(path,path.data()));
    return path;
}
namespace {
#ifdef __vita__
bool read_stat(const std::string& path, FileStat& s) {
    return sceIoGetstat(path.c_str(),&s) >= 0;
}
template<class Add> bool scan_flags(const std::string& root, Add add) {
    const auto fd = sceIoDopen(root.c_str());
    if (fd < 0) return false;
    SceIoDirent entry{};
    int rc;
    while ((rc = sceIoDread(fd,&entry)) > 0) add(normalize(entry.d_name)); // case-insensitive card
    return sceIoDclose(fd) >= 0 && rc == 0;
}
#else
bool read_stat(const std::string& path, FileStat& s) {
#ifdef _WIN32
    return !_stat64(path.c_str(),&s);
#else
    return !stat(path.c_str(),&s);
#endif
}
template<class Add> bool scan_flags(const std::string& root, Add add) {
    auto* dir = opendir(root.c_str());
    if (!dir) return false;
    for (;;) {
        errno = 0;
        auto* entry = readdir(dir);
        if (!entry) break;
        add(entry->d_name);
    }
    const bool complete = errno == 0;
    closedir(dir);
    return complete;
}
#endif
} // namespace

void BootFlags::scan(const std::string& root) {
    root_ = root;
    flags_.clear();
    complete_ = scan_flags(root, [&](std::string name) {
        if (name.size() >= 5 && name.compare(name.size()-5,5,".flag") == 0)
            flags_.insert(std::move(name));
    });
}

bool BootFlags::has(const std::string& name) const {
    FileStat s{};
    return complete_ ? flags_.count(name) != 0 : read_stat(root_ + "/" + name,s);
}

static uint64_t hash_view(std::string_view path) {
    CacheHash h;
    h.update(path.data(),path.size());
    return h.digest();
}
uint64_t path_hash(const std::string& path) { return hash_view(path); }

Source::~Source() {
    if (fd < 0) return;
#ifdef __vita__
    sceIoClose(fd);
#else
    ::close(fd);
#endif
}
bool Source::version(FileVersion& v) const {
#ifndef _WIN32
    FileStat st{};
#endif
#ifdef __vita__
    return sceIoGetstatByFd(fd,&st) >= 0 && version_of(st,v);
#elif defined(_WIN32)
    return file_version_fd(fd,v);
#else
    return !fstat(fd,&st) && version_of(st,v);
#endif
}
bool Source::open_fd(const std::string& path) {
#ifdef __vita__
    fd = sceIoOpen(path.c_str(),SCE_O_RDONLY,0);
#elif defined(_WIN32)
    fd = _open(path.c_str(),_O_RDONLY | _O_BINARY | _O_NOINHERIT);
#else
    fd = ::open(path.c_str(),O_RDONLY);
#endif
    return fd >= 0;
}
bool Source::read(uint64_t at, void* dst, size_t n) const {
    auto* p = static_cast<uint8_t*>(dst);
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(position);
    if (_lseeki64(fd,int64_t(at),SEEK_SET) < 0) return false;
#endif
    while (n) {
        const auto chunk = n > INT32_MAX ? INT32_MAX : unsigned(n);
#ifdef __vita__
        const auto got = sceIoPread(fd,p,chunk,at);
#elif defined(_WIN32)
        const auto got = _read(fd,p,chunk);
#else
        const auto got = pread(fd,p,chunk,at);
        if (got < 0 && errno == EINTR) continue;
#endif
        if (got <= 0 || size_t(got) > n) return false;
        p += got;
        at += got;
        n -= got;
    }
    return true;
}

struct DecodePool;
struct Archive : Index, Source {
    // Each distinct directory also has one entry in its parent. Offsets refer
    // to the existing path table. Hash collisions still compare the prefix.
    struct Child { uint32_t hash, offset; uint16_t length; };
    std::vector<Child> children;
    std::shared_ptr<DecodePool> pool;
    std::string path, root;
    std::unique_ptr<Mpk2Reader> reader;
    bool settings = false;
    uint32_t generation = 0;
    std::vector<uint32_t> offsets;
    FileVersion member_version(const MpkPayload& p) const {
        FileVersion v{p.raw, UINT64_MAX, generation, p.offset, p.stored, header.crc, 0};
#ifdef ME_WITNESS_ACTIVE
        // Preserve the backing type even after the mount has been released.
        if (reader) v[6] = 2;
#endif
        return v;
    }
    bool open(const std::string& name) {
        path = name;
        FileVersion v{};
        if (!open_fd(path) || !version(v)) return false;
        header.file_size = v[0];
        return true;
    }
    bool read(uint64_t at, void* dst, size_t n) const {
        if (!Source::read(at,dst,n)) {
            ME_WITNESS(witness::incomplete_read());
            return false;
        }
        ME_WITNESS(witness::physical(path,at,n));
        return true;
    }
    bool load() {
        const auto size = header.file_size;
        auto& h = header;
        if (!read(0,&h,sizeof h)) return false;
        if (!std::memcmp(h.magic,"MPK2",4)) {
            if (path.size() > 1024 || root.size() > 1024) return false;
            reader.reset(new Mpk2Reader(*this));
            const auto* raw = reinterpret_cast<const uint8_t*>(&h);
            if (!reader->mount(raw,size,path,settings)) return false;
            h.crc = mpk2::u32(raw+mpk2::header::crc);
            return true;
        }
        if (std::memcmp(h.magic,"MPK1",4) ||
            h.version != 1 || h.flags > 1 || h.reserved || h.block != block_size ||
            h.index_offset != 64 || h.file_size != size || size > INT32_MAX ||
            h.payloads > h.entries || h.payload_offset != data_start() ||
            h.payload_offset > size || h.payload_offset > 16*1024*1024) return false;
        uint64_t at = 64;
        auto table = [&](auto& t, size_t count) {
            t.resize(count);
            const size_t n = count*sizeof(t[0]);
            at += n;
            return read(at-n,t.data(),n);
        };
        if (!table(entries,h.entries) || !table(payloads,h.payloads) ||
            !table(blocks,h.blocks) || !table(paths,h.strings) || checksum() != h.crc) return false;
        uint64_t last = 0;
        children.reserve(h.entries);
        std::set<std::string> directories;
        for (const auto& e : entries) {
            if (e.hash < last || e.payload >= h.payloads || e.reserved || !e.length ||
                uint64_t(e.path_off)+e.length >= paths.size() || paths[e.path_off+e.length]) return false;
            const auto name = normalize(paths.substr(e.path_off,e.length));
            if (name.size() != e.length || name.find('\0') != name.npos || name.front() == '/' ||
                ("/"+name+"/").find("/../") != name.npos || path_hash(name) != e.hash) return false;
            if (name.find("config/") != name.npos || name.find("localization/") != name.npos)
                settings = true;
            auto slash = name.rfind('/');
            if (uint32_t(path_hash(name.substr(0,slash == name.npos ? 0 : slash))) != e.dir_hash) return false;
            children.push_back({e.dir_hash,e.path_off,e.length});
            while (slash != name.npos) {
                const auto dir = name.substr(0,slash);
                if (!directories.insert(dir).second) break;
                const auto parent = dir.rfind('/');
                children.push_back({uint32_t(path_hash(dir.substr(0,parent == dir.npos ? 0 : parent))),
                                    e.path_off,uint16_t(slash)});
                slash = parent;
            }
            last = e.hash;
        }
        std::sort(children.begin(),children.end(),[](const Child& x, const Child& y) {
            return x.hash < y.hash;
        });
        uint32_t next = 0;
        for (const auto& p : payloads) {
            if (p.offset < h.payload_offset || p.offset > size || p.stored > size-p.offset ||
                p.raw > INT32_MAX || p.codec > 1 || p.flags != p.codec) return false;
            if (!p.codec) {
                if (p.stored != p.raw || p.count || p.first) return false;
                continue;
            }
            if (!p.count || p.count != (p.raw+block_size-1)/block_size ||
                p.first != next || p.count > h.blocks-next) return false;
            uint64_t sum = 0;
            for (unsigned i = 0; i < p.count; ++i) {
                const auto n = blocks[next++].stored;
                if (!n || n > std::min<uint64_t>(block_size,p.raw-i*block_size)) return false;
                offsets.push_back(uint32_t(p.offset+sum));
                sum += n;
            }
            if (sum != p.stored) return false;
        }
        return next == h.blocks;
    }
    bool relative(std::string_view name, std::string_view& rel) const {
        if (name.compare(0,root.size(),root)) return false;
        rel = name.substr(root.size());
        if (rel.empty() || root == "/") return true;
        if (rel.front() != '/') return false;
        rel.remove_prefix(1);
        return true;
    }
};

static_assert(sizeof(Archive) <= 1024, "MPK2 per-mount header allowance");

namespace {
std::mutex mounts_lock;
std::atomic<size_t> mount_count{0};
std::weak_ptr<DecodePool> decode_pool;
std::vector<std::shared_ptr<Archive>> mounts;
std::atomic<uint32_t> settings_revision{0};
#ifdef AMR_TEST_SWITCHES
std::atomic<unsigned> probes{0};
#endif
// Only immutable data directories can be absent until the next mount. Keep
// exact spellings on case-sensitive hosts. Never hold mounts_lock during I/O.
std::map<std::string,bool,std::less<>> directories;
uint32_t mount_revision = 0;
bool absent_parent(const std::string& path) {
    if (!mount_count.load(std::memory_order_acquire)) return false;
    const auto slash = path.rfind('/');
    if (slash == path.npos || slash > 1024 || path.find("/../") != path.npos) return false;
    std::string dir;
    uint32_t revision;
    {
        std::lock_guard<std::mutex> lock(mounts_lock);
        auto it = directories.find(std::string_view(path.data(),slash));
        if (it != directories.end()) return it->second;
        if (directories.size() >= 128) return false;
        dir.assign(path,0,slash);
        const auto name = normalize(dir);
        std::string_view rel;
        bool eligible = false;
        for (const auto& a : mounts) {
            if (!a->relative(name,rel)) continue;
            const auto start = rel.rfind('/') + 1;
            const auto leaf = rel.substr(start);
            const auto parent = rel.substr(0,start);
            const bool language = leaf.size() == 3 && leaf.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == leaf.npos;
            if (rel == "plain" || rel == "menus" || rel == "menus/city" || rel == "game" ||
                rel == "game/engine/config" || rel == "game/tdgame/config" ||
                (language && (parent == "menus/" || parent == "game/engine/localization/" ||
                              parent == "game/tdgame/localization/"))) {
                eligible = true;
                break;
            }
        }
        if (!eligible) return false;
        revision = mount_revision;
    }
#ifdef AMR_TEST_SWITCHES
    ++probes;
#endif
    struct stat s{};
    const bool missing = stat(dir.c_str(),&s) != 0;
    if (missing && errno != ENOENT) return false;
    std::lock_guard<std::mutex> lock(mounts_lock);
    if (revision != mount_revision) return false;
    if (directories.size() < 128) directories.emplace(dir,missing);
    return missing;
}
bool loose(const std::string& path, FileVersion& v) {
    if (absent_parent(path)) return false;
#ifdef AMR_TEST_SWITCHES
    ++probes;
#endif
    FileStat s{};
    return read_stat(path,s) && version_of(s,v);
}
std::shared_ptr<Archive> lookup(const std::string& path, MpkPayload& p, bool& failed) {
    failed = false;
    if (!mount_count.load(std::memory_order_acquire)) return {};
    // Both views live only for this call. Fold before locking, and keep
    // arbitrary-length host paths valid without a shared scratch buffer.
    char local[256];
    std::string storage;
    std::string_view name, rel;
    if (path.size() <= sizeof local) {
        name = {local,normalize_into(path,local)};
    } else {
        storage = normalize(path);
        name = storage;
    }
    std::unique_lock<std::mutex> lock(mounts_lock);
    for (size_t i = mounts.size(); i;) {
        auto& a = *mounts[--i];
        if (!a.relative(name,rel)) continue;
        if (a.reader) {
            auto pin = mounts[i];
            const auto revision = mount_revision;
            lock.unlock();
            const auto hit = pin->reader->find(rel,p);
            lock.lock();
            if (revision != mount_revision) {
                i = mounts.size();
                continue;
            }
            if (hit == Mpk2Reader::Lookup::Found) return pin;
            if (hit == Mpk2Reader::Lookup::Error) {
                failed = true;
                errno = EIO;
                return {};
            }
            continue;
        }
        const auto hash = hash_view(rel);
        auto it = std::lower_bound(a.entries.begin(),a.entries.end(),hash,
            [](const MpkEntry& e,uint64_t key) { return e.hash < key; });
        for (; it != a.entries.end() && it->hash == hash; ++it) {
            // load() already rejected names shortened by normalization.
            if (it->length == rel.size() &&
                std::equal(rel.begin(),rel.end(),a.paths.data()+it->path_off,
                           [](char c, char stored) { return c == fold(stored); })) {
                p = a.payloads[it->payload];
                return mounts[i];
            }
        }
    }
    return {};
}

// Bound scratch across *all* open packages. Two simultaneous reads may
// proceed independently. Each slot retains its last two decoded blocks.
struct Scratch {
    std::mutex lock;
    uint32_t generation = 0, cached[2] = {UINT32_MAX,UINT32_MAX};
    unsigned victim = 0;
    uint8_t input[block_size], output[2][block_size];
    const uint8_t* decode(const Archive& a, uint32_t index, size_t raw) {
        if (generation != a.generation) {
            generation = a.generation;
            cached[0] = cached[1] = UINT32_MAX;
        }
        for (unsigned i = 0; i < 2; ++i) if (cached[i] == index) {
            victim = i^1;
            return output[i];
        }
        const auto block = a.blocks[index];
        auto* dst = output[victim];
        cached[victim] = UINT32_MAX;
        auto* src = block.stored == raw ? dst : input;
        if (!a.read(a.offsets[index],src,block.stored) ||
            body_blob_crc32(src,block.stored) != block.crc ||
            (src != dst && !lz4_block_decode(src,block.stored,dst,raw))) return nullptr;
        cached[victim] = index;
        victim ^= 1;
        return dst;
    }
};
} // namespace

// Only compressed archives hold a strong reference. An open reader keeps
// its archive alive across an unmount, including its decode storage.
struct DecodePool { Scratch slots[2]; };

#ifdef AMR_TEST_SWITCHES
bool has_decode_pool() {
    std::lock_guard<std::mutex> lock(mounts_lock);
    return !decode_pool.expired();
}
#endif

uint32_t config_generation() { return settings_revision.load(); }
#ifdef AMR_TEST_SWITCHES
unsigned loose_probes() { return probes.load(); }
#endif

bool mount_pack(const std::string& path, const std::string& root, std::string* error) {
    FileVersion v;
    if (loose(root+"/loose_files.flag",v)) {
        unmount_pack(path);
        return true;
    }
    auto a = std::make_shared<Archive>();
    a->root = normalize(root);
    if (!a->open(path) || !a->load()) {
        if (error) *error = "cannot read pack index: " + path;
        return false;
    }
    std::lock_guard<std::mutex> lock(mounts_lock);
    if (!a->blocks.empty()) {
        a->pool = decode_pool.lock();
        if (!a->pool) {
            // Use a separate allocation so the weak reference retains no scratch.
            a->pool.reset(new DecodePool);
            decode_pool = a->pool;
        }
    }
    static uint32_t generation = 0;
    a->generation = ++generation;
    directories.clear();
    ++mount_revision;
    for (auto& m : mounts) if (m->path == path) {
        if (m->settings || a->settings) ++settings_revision;
        m = a;
        return true;
    }
    if (a->settings) ++settings_revision;
    mounts.push_back(std::move(a));
    mount_count.store(mounts.size(),std::memory_order_release);
    return true;
}
void unmount_pack(const std::string& path) {
    std::lock_guard<std::mutex> lock(mounts_lock);
    directories.clear();
    ++mount_revision;
    for (const auto& m : mounts) if (m->path == path && m->settings) ++settings_revision;
    mounts.erase(std::remove_if(mounts.begin(),mounts.end(),
        [&](const auto& a){ return a->path == path; }),mounts.end());
    mount_count.store(mounts.size(),std::memory_order_release);
}
bool packed_version(const std::string& path, FileVersion& v) {
    MpkPayload p;
    bool failed;
    auto a = lookup(path,p,failed);
    if (!a) return false;
    v = a->member_version(p);
    return true;
}
bool stat_size(const std::string& path, uint64_t* size) {
    FileVersion v{};
    if (!loose(path,v) && !packed_version(path,v)) return false;
    if (size) *size = v[0];
    return true;
}
bool exists(const std::string& path) { return stat_size(path,nullptr); }

bool list_dir(const std::string& dir, std::vector<std::string>* names) {
    if (!names) return false;
    std::map<std::string,std::string> found;
    auto add = [&](const std::string& name) { found.emplace(normalize(name),name); };
    auto* handle = opendir(dir.c_str());
    const bool present = handle != nullptr;
    if (handle) {
        while (auto* entry = readdir(handle)) {
            const std::string name = entry->d_name;
            if (name != "." && name != "..") add(name);
        }
        closedir(handle);
    }
    std::vector<std::shared_ptr<Archive>> snapshot;
    if (mount_count.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(mounts_lock);
        snapshot.assign(mounts.rbegin(),mounts.rend());
    }
    const auto folder = normalize(dir);
    std::string_view rel;
    for (const auto& a : snapshot) if (a->relative(folder,rel)) {
        if (a->reader) {
            if (!a->reader->list(rel,found)) {
                errno = EIO;
                return false;
            }
            continue;
        }
        const auto hash = uint32_t(hash_view(rel));
        const auto start = rel.empty() ? 0 : rel.size()+1;
        auto it = std::lower_bound(a->children.begin(),a->children.end(),hash,
            [](const Archive::Child& e,uint32_t key) { return e.hash < key; });
        for (; it != a->children.end() && it->hash == hash; ++it) {
            const auto path = a->paths.substr(it->offset,it->length);
            const auto slash = path.rfind('/');
            if (slash+1 != start || (start && normalize(path.substr(0,slash)) != rel)) continue;
            add(path.substr(start));
        }
    }
    names->clear();
    names->reserve(found.size());
    for (auto& item : found) names->push_back(std::move(item.second));
    std::sort(names->begin(),names->end());
    return present || !found.empty();
}

std::unique_ptr<File> File::open_packed(const std::string& path, bool& failed) {
    failed = false;
    FileVersion v;
    if (!mount_count.load(std::memory_order_acquire) || loose(path,v)) return {};
    MpkPayload payload;
    auto archive = lookup(path,payload,failed);
    if (!archive) return {};
    auto f = std::unique_ptr<File>(new File);
    f->archive_ = std::move(archive);
    f->payload_ = payload;
    ME_WITNESS(f->witness_path_ = path);
    return f;
}
std::unique_ptr<File> File::open(const std::string& path, std::string* error) {
    bool failed;
    if (auto packed = open_packed(path,failed)) return packed;
    if (failed) {
        if (error) *error = "MPK2 directory read failed for " + path;
        return {};
    }
    auto f = std::unique_ptr<File>(new File);
    f->archive_ = std::make_shared<Archive>();
    if (!f->archive_->open(path)) {
        if (error) *error = "cannot open " + path;
        return {};
    }
    f->payload_.raw = f->archive_->header.file_size;
    return f;
}
bool File::version(FileVersion& v) const {
    if (!archive_->generation) return archive_->version(v);
    v = archive_->member_version(payload_);
    return true;
}
bool File::physical_slice(uint64_t at, uint64_t len, std::string* path, uint64_t* base) const {
    if (!path || !base || !len || at > size() || len > size()-at || payload_.codec) return false;
    uint64_t physical = payload_.offset+at;
    if (archive_->reader && !archive_->reader->slice(payload_,at,len,physical)) return false;
    *path = archive_->path;
    *base = physical;
    return true;
}
bool File::backing_slice(std::string* path, uint64_t* base) const {
    if (archive_->reader) return physical_slice(0,size(),path,base);
    if (payload_.codec) return false;
    *path = archive_->path;
    *base = payload_.offset;
    return true;
}
bool File::seek(uint64_t offset) {
    if (offset > size()) return false;
    cursor_ = offset;
    return true;
}
size_t File::read(void* dst, size_t n) {
    n = size_t(std::min<uint64_t>(n,size()-cursor_));
    if (!read_at(cursor_,dst,n)) return 0;
    cursor_ += n;
    return n;
}
bool File::read_at(uint64_t at, void* dst, size_t n) const {
    if (at > size() || n > size()-at || (!dst && n)) return false;
    ME_WITNESS(witness::event("vfs", archive_->generation ? witness_path_ : archive_->path,
                              archive_->reader ? "mpk2" : archive_->generation ? "mpk1" : "loose", at, n, "vfs"));
    if (!n) return true;
    if (archive_->reader) {
#ifdef ME_WITNESS_ACTIVE
        witness::PackedRead request(witness_path_, dst, at);
#endif
        if (archive_->reader->read(payload_,at,static_cast<uint8_t*>(dst),n)) return true;
        ME_WITNESS(witness::incomplete_read());
        errno = EIO;
        return false;
    }
#ifdef ME_WITNESS_ACTIVE
    if (archive_->generation && !payload_.codec) {
        witness::Extent extent(witness_path_, at, n);
        return archive_->read(payload_.offset+at,dst,n);
    }
#endif
    if (!payload_.codec) return archive_->read(payload_.offset+at,dst,n);
    auto& scratch = archive_->pool->slots;
    std::unique_lock<std::mutex> lock(scratch[0].lock,std::try_to_lock);
    auto& cache = scratch[lock ? 0 : 1];
    if (!lock) lock = std::unique_lock<std::mutex>(cache.lock);
    while (n) {
        const auto block = uint32_t(at/block_size);
        const size_t skip = at%block_size;
        const auto raw = size_t(std::min<uint64_t>(block_size,size()-at+skip));
#ifdef ME_WITNESS_ACTIVE
        witness::Extent extent(witness_path_, at - skip, raw);
#endif
        const auto* data = cache.decode(*archive_,payload_.first+block,raw);
        if (!data) return false;
        const size_t take = std::min(n,raw-skip);
        std::memcpy(dst,data+skip,take);
        dst = static_cast<uint8_t*>(dst)+take;
        at += take;
        n -= take;
    }
    return true;
}

#ifdef _WIN32
namespace {
// UCRT has no cookie streams. Only the stdio adapter materializes a file.
FILE* stdio_copy(File& f) {
    std::unique_ptr<uint8_t[]> buffer(new uint8_t[block_size]);
    char dir[MAX_PATH+1];
    const auto len = GetTempPathA(sizeof dir,dir);
    if (!len || len >= sizeof dir) return nullptr;
    static std::atomic<unsigned> serial{0};
    auto name = std::string(dir)+"amr-"+std::to_string(GetCurrentProcessId())+"-"+
                std::to_string(++serial)+".tmp";
    HANDLE h = CreateFileA(name.c_str(),GENERIC_READ | GENERIC_WRITE,0,nullptr,CREATE_NEW,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h),_O_BINARY | _O_RDWR);
    if (fd < 0) { CloseHandle(h); return nullptr; }
    FILE* out = _fdopen(fd,"w+b");
    if (!out) { _close(fd); return nullptr; }
    while (f.tell() < f.size()) {
        auto n = f.read(buffer.get(),block_size);
        if (!n || std::fwrite(buffer.get(),1,n,out) != n) { std::fclose(out); return nullptr; }
    }
    if (_fseeki64(out,0,SEEK_SET)) { std::fclose(out); return nullptr; }
    return out;
}
} // namespace
#else
namespace {
int close_file(void* cookie) { delete static_cast<File*>(cookie); return 0; }
int64_t seek_file(void* cookie, int64_t delta, int mode) {
    auto& f = *static_cast<File*>(cookie);
    const int64_t base = mode == SEEK_SET ? 0 : mode == SEEK_END ? f.size() : f.tell();
    if (delta < -base || delta > int64_t(f.size())-base || !f.seek(base+delta)) return -1;
    return base+delta;
}
#if defined(__APPLE__) || defined(__vita__)
int read_file(void* cookie, char* dst, int n) {
#else
ssize_t read_file(void* cookie, char* dst, size_t n) {
#endif
    auto& f = *static_cast<File*>(cookie);
    const auto got = f.read(dst,n);
    if (!got && n && f.tell() != f.size()) { errno = EIO; return -1; }
    return got;
}
} // namespace
#endif

#ifdef ME_WITNESS_ACTIVE
FILE* open_stdio(const std::string& path, bool track) {
#else
FILE* open_stdio(const std::string& path) {
#endif
    bool failed;
    auto f = File::open_packed(path,failed);
    if (failed) return nullptr;
    if (!f) {
        auto* stream = std::fopen(path.c_str(),"rb");
        ME_WITNESS(if (track) witness::opened(stream, path, false));
        return stream;
    }
#ifdef ME_WITNESS_ACTIVE
    const bool f_is_mpk2 = bool(f->archive_->reader);
#endif
#ifdef _WIN32
    auto* stream = stdio_copy(*f);
#else
#if defined(__APPLE__) || defined(__vita__)
    auto seek = [](void* c, fpos_t off, int whence) -> fpos_t { return seek_file(c,off,whence); };
    auto* stream = funopen(f.get(),read_file,nullptr,seek,close_file);
#else
    auto seek = [](void* c, off64_t* off, int whence) {
        *off = seek_file(c,*off,whence);
        return *off < 0 ? -1 : 0;
    };
    auto* stream = fopencookie(f.get(),"rb",{read_file,nullptr,seek,close_file});
#endif
    if (stream) f.release();
#endif
    ME_WITNESS(if (track) witness::opened(stream, path, true, f_is_mpk2));
    return stream;
}
std::istringstream input(const std::string& path, std::ios::openmode) {
    std::istringstream stream;
    auto f = File::open(path);
    if (f && f->size() <= 16*1024*1024) {
        std::string text(size_t(f->size()),'\0');
        if (f->read_at(0,text.data(),text.size())) {
            stream.str(text);
            return stream;
        }
    }
    stream.setstate(std::ios::failbit);
    return stream;
}
} // namespace amr::vfs
