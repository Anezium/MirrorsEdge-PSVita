// Post-cook, out-of-place only. Input is a complete chapter or a single expanded UPK.
#include "upk_stripper.h"
#include "me_animation_pack.h"
#include <set>
#include "core/body_blob.h"
#include "core/body_blob_cook.h"
#include "core/level_collision.h"
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::strip;

namespace {
struct Source {
    uint64_t original, size;
    Sha256Digest digest;
    fs::path file;
    std::set<std::string> names;
};
using Sources = std::map<Sha256Digest, Source>;

void write_text(const fs::path& path, const std::string& line) {
    std::ofstream out(path, std::ios::binary);
    out << line << '\n';
    out.close();
    require(bool(out), "cannot write " + path.string());
}

void save(const fs::path& file, const Bytes& bytes) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    out.close();
    require(bool(out), "cannot write " + file.string());
}

uint64_t checksum(const Bytes& b, size_t end) {
    CacheHash hash;
    hash.update(b.data(), 128);
    hash.update(b.data()+136, end-136);
    return hash.digest();
}

// Version 7 covers the front only. The shared mesh data and its individual
// checksums are copied verbatim. Never bless a key for a different source.
void rekey(const fs::path& file, const fs::path& out, const Sources& sources) {
    constexpr size_t header = alc3::kHeader;
    Bytes b(fs::file_size(file));
    require(bool(std::ifstream(file, std::ios::binary).read(reinterpret_cast<char*>(b.data()), b.size())) &&
            b.size() >= header && !std::memcmp(b.data(), "ALC3", 4) &&
            get<uint32_t>(b,4) == alc3::kSolidsVersion && get<uint32_t>(b,8) == b.size(),
            "expected ALC3 v7 " + file.string());
    size_t end = header + get<uint32_t>(b,12);
    size_t front = get<uint32_t>(b,end);
    require(front >= end + sizeof(alc3::Front) && front <= b.size() &&
            checksum(b,front) == get<uint64_t>(b,128), "bad ALC front checksum");
    size_t pos = header;
    auto name = [&] {
        const size_t n = get<uint32_t>(b,pos);
        pos += 4;
        require(pos <= end && n && n <= end-pos, "invalid collision name");
        pos += n;
        return std::string(reinterpret_cast<const char*>(b.data()+pos-n),n);
    };
    const auto algorithm = name();
    require((algorithm == alc3::kSolidsAlgorithm || algorithm == alc3::kSolidsTerrainAlgorithm) &&
            name() == "pc-placed-components-2", "stale collision algorithm");
    const auto level = name();
    require(file.stem() == level || file.stem() == level+".volumes", "wrong collision level");
    pos += 40; // config
    const auto count = get<uint32_t>(b,pos);
    pos += 4;
    require(count && pos <= end, "empty collision key");
    bool has_level = false;
    for (unsigned i = 0; i < count; ++i) {
        const auto package = name();
        has_level |= package == level;
        require(pos+40 <= end, "bad source list");
        auto it = sources.find(get<Sha256Digest>(b,pos+8));
        require(it != sources.end() && it->second.original == get<uint64_t>(b,pos) &&
                it->second.names.count(package), "missing original UPK " + package + " for " + file.string());
        put(b,pos,it->second.size);
        put(b,pos+8,it->second.digest);
        pos += 40;
    }
    require(has_level, "level missing from collision key");
    // Older cooks appended this length-prefixed marker before 8-byte padding.
    const std::string marker = "kdop-u16-1";
    const size_t suffix = end >= pos+8 && !std::memcmp(b.data()+end-8,"MEVOL001",8) ? 8 : 0;
    end -= suffix;
    for (size_t pad = 0; pad < 8 && end >= pos+14+pad; ++pad) {
        const auto at = end-pad-14;
        if (get<uint32_t>(b,at) == marker.size() && !std::memcmp(b.data()+at+4,marker.data(),10)) {
            const size_t next = (at+7)&~size_t(7);
            std::fill(b.begin()+at,b.begin()+next,0);
            b.erase(b.begin()+next,b.begin()+end);
            front -= end-next;
            put(b,8,uint32_t(b.size()));
            put(b,12,uint32_t(next+suffix-header));
            put(b,next+suffix,uint32_t(front));
            break;
        }
        if (b[end-pad-1]) break;
    }
    put(b,128,checksum(b,front));
    save(out,b);
}

Sha256Digest strip_file(const fs::path& file, const fs::path& out, bool keep) {
    std::string why;
    auto pkg = Package::load_file(file.string(), Package::Mode::kStream, &why);
    require(bool(pkg), file.string() + " " + why);
    const auto bytes = compact(*pkg,keep);
    Sha256 hash;
    hash.update(bytes.data(),bytes.size());
    save(out,bytes);
    return hash.digest();
}
// Every zone gets the same chapter-wide index. Check it using the game
// reader before copying it. A full-file fallback is a cook error here.
void samples(const fs::path& index, const Sources& sources) {
    write_text(index, std::string("@")+body_blob_revision());
    for (const auto& [_,s] : sources)
        require(LevelCollisionSourceHashes::append_sample(index,s.file,s.digest), "cannot sign sample");
    LevelCollisionSourceHashes reader;
    require(reader.open_samples(index), "invalid delivery samples");
    LevelCollisionIdentity::Cost cost;
    for (const auto& [_,s] : sources) {
        uint64_t size;
        Sha256Digest digest;
        const auto hits = cost.sample_hits;
        require(reader.hash(s.file,&size,&digest,cost,false) && cost.sample_hits == hits+1 &&
                !cost.package_files && size == s.size && digest == s.digest, "sample mismatch " + s.file.string());
    }
    std::cout << "sample_hits=" << cost.sample_hits << " sample_bytes=" << cost.sample_bytes
              << " hash_bytes=" << cost.package_bytes << '\n';
}

// Private handoff to the packer. Keep source identities out of runtime keys.
void inventory(const fs::path& root, const Sources& sources,
               const std::map<fs::path,Sha256Digest>& packages) {
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file()) continue;
        const auto& file = entry.path();
        const auto ext = file.extension();
        if (ext != ".upk" && ext != ".alc" && ext != ".amb" && ext != ".anp" &&
            file.filename() != "me-boot.id" && file.filename() != "alc3.sources") continue;
        const auto path = file.lexically_relative(root).generic_string();
        require(path.find_first_of("\t\r\n") == std::string::npos, "invalid inventory path");
        uint64_t n;
        Sha256Digest digest;
        require(sha256_file(file,&n,&digest), "cannot audit " + path);
        std::string original = "0\t-";
        if (ext == ".upk") {
            const auto& key = packages.at(file);
            const auto& src = sources.at(key);
            require(n == src.size && digest == src.digest, "changed UPK " + path);
            original = std::to_string(src.original)+"\t"+sha256_hex(key);
        }
        std::cout << "MEUPK1\t" << path << '\t' << original << '\t' << n << '\t' << sha256_hex(digest) << '\n';
    }
    require(bool(std::cout.flush()), "inventory write failed");
}
} // namespace

static int strip_upk(int argc, const char* const* argv) {
    fs::path input, output, alc;
    bool keys = false, keep = false, refresh = false, report = false;
    for (int i = 1; i < argc; ++i) {
        const std::string opt = argv[i];
        if (opt == "--in" && i+1 < argc) input = argv[++i];
        else if (opt == "--out" && i+1 < argc) output = argv[++i];
        else if (opt == "--keep-static-mesh") keep = true;
        else if (opt == "--inventory") report = true;
        else if (opt == "--refresh-only") refresh = true;
        else if (opt == "--rekey-alc") {
            keys = true;
            if (i+1 < argc && argv[i+1][0] != '-') alc = argv[++i];
        } else throw std::runtime_error("invalid option " + opt);
    }
    require(!input.empty() && !output.empty() && !fs::exists(fs::symlink_status(output)),
            "usage: me_strip_upk --in FILE|DIR --out NEW_PATH [--rekey-alc [DIR]] [--keep-static-mesh] [--refresh-only] [--inventory]");
    require(!report || keys, "--inventory requires --rekey-alc");
    package_body_blob_enabled(false);
    if (fs::is_regular_file(input)) {
        require(!keys && !refresh, "use a directory for staged cooks");
        strip_file(input,output,keep);
        return 0;
    }
    input = fs::canonical(input);
    auto relative = fs::weakly_canonical(fs::absolute(output)).lexically_relative(input);
    require(!relative.empty() && *relative.begin() == "..", "output must be outside input");
    std::vector<fs::path> paths;
    for (const auto& entry : fs::recursive_directory_iterator(input))
        if (entry.is_regular_file()) paths.push_back(entry.path().lexically_relative(input));
    std::sort(paths.begin(),paths.end());
    if (!alc.empty()) {
        alc = fs::canonical(alc).lexically_relative(input);
        require(!alc.empty() && *alc.begin() != "..", "ALC directory must be under input");
    }
    // Refuse to re-sign obsolete or mixed source indices. The trial build
    // can admit its explicitly pinned old cook, as at runtime.
    for (const auto& path : paths) {
        if (path.filename() == "alc3.sources")
            require(keys && LevelCollisionSourceHashes{}.open_samples(input/path),
                    "invalid or stale alc3.sources " + path.string());
        if (path.extension() == ".alc")
            require(keys && fs::is_regular_file(input/path.parent_path().parent_path()/"alc3.sources"),
                    "missing source index for " + path.string());
    }
    Sources sources;
    std::map<fs::path,Sha256Digest> packages;
    Sha256 identity;
    for (auto& path : paths) {
        const auto dst = output/path;
        fs::create_directories(dst.parent_path());
        if (path.extension() != ".upk") continue;
        Sha256Digest digest;
        uint64_t n;
        require(sha256_file(input/path,&n,&digest), "cannot hash " + path.string());
        auto [it,added] = sources.try_emplace(digest);
        auto& src = it->second;
        src.names.insert(path.stem().string());
        if (added) {
            src.original = n;
            src.file = dst;
            if (refresh) fs::copy_file(input/path,dst);
            const auto expected = refresh ? digest : strip_file(input/path,dst,keep);
            require(sha256_file(dst,&src.size,&src.digest) && src.digest == expected, "output hash mismatch");
        } else fs::copy_file(src.file,dst);
        packages[dst] = digest;
        identity.update(src.digest.data(),src.digest.size());
    }
    require(!packages.empty(), "no UPKs in stage");
    const auto id = sha256_hex(identity.digest());
    // A WSN1 path starts with the package name. Identical UPK bytes
    // under different names can share stripped bytes but need their own keys.
    std::map<std::pair<Sha256Digest, fs::path>, fs::path> cooked;
    for (const auto& [path,digest] : packages) {
        auto body = fs::path(path).replace_extension(".amb");
        auto [it,first] = cooked.emplace(std::make_pair(digest, path.filename()), body);
        if (!first) fs::copy_file(it->second,body);
        else {
            BodyCookInfo info;
            std::string why;
            if (!body_cook_package(path,id,"",body,true,&info,&why)) throw std::runtime_error(why);
        }
        write_text(path.parent_path()/"me-boot.id",id);
    }
    fs::path index;
    const bool chapter = keys && fs::is_regular_file(output/"E0/plain/me-boot.id");
    for (auto& path : paths) {
        const auto dst = output/path;
        const auto ext = path.extension();
        if (ext == ".upk" || path.filename() == "me-boot.id") continue;
        if (ext == ".amb") {
            if (!fs::exists(dst)) {
                auto src = fs::path(path).replace_extension(".upk").filename();
                auto match = cooked.end();
                for (auto& [pkg,digest] : packages) if (pkg.filename() == src) {
                    require(match == cooked.end() || match->first.first == digest,"ambiguous " + src.string());
                    match = cooked.find({digest, src});
                }
                require(match != cooked.end(), "missing " + src.string());
                fs::copy_file(match->second,dst);
                write_text(dst.parent_path()/"me-boot.id",id);
            }
        } else if (ext == ".alc") {
            require(keys && (alc.empty() || alc == "." || path.parent_path() == alc), "use --rekey-alc for complete stage");
            rekey(input/path,dst,sources);
        } else if (path.filename() == "alc3.sources") {
            if (index.empty()) {
                samples(dst,sources);
                index = dst;
            } else fs::copy_file(index,dst);
        } else if (chapter && path == "E0/plain/animations.anp") {
            continue; // Rebuild below, even if the source had no ANP.
        } else fs::copy_file(input/path,dst);
    }
    if (chapter) {
        cook_animations(output,AnimationSet::Chapter);
        require(AnimationPack{}.open((output/"E0/plain").string(),false), "invalid delivery ANP");
    }
    if (report) inventory(output,sources,packages);
    std::cout << packages.size() << " packages, " << sources.size() << " unique, id " << id << '\n';
    return 0;
}
#ifndef ME_STRIP_UPK_TEST
int main(int argc, char** argv) try {
    return strip_upk(argc, argv);
} catch (const std::exception& e) {
    std::cerr << "me_strip_upk: " << e.what() << '\n';
    return 1;
}
#endif
