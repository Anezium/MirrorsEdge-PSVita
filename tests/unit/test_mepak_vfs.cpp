#include "test.h"
#include "core/vfs.h"
#include "vita/me_chapter_build.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <unistd.h>

namespace {
namespace fs = std::filesystem;
using namespace amr::vfs;

struct Fixture {
    fs::path dir = fs::temp_directory_path()/("test-mpk-"+std::to_string(getpid()));
    fs::path pack = dir/"test.mepak", root = dir/"view";
    std::string source;
    Fixture() {
        fs::create_directories(dir/"src/sub");
        fs::create_directories(root/"sub");
        std::mt19937 rng(881);
        source.resize(3*block_size+111);
        for (size_t i = 0; i < source.size(); ++i)
            source[i] = char(i < block_size ? rng() : i%37);
        for (auto name : {"sub/One.upk","other.upk"}) std::ofstream(dir/"src"/name,std::ios::binary) << source;
        std::ofstream(dir/"src/audio.vap",std::ios::binary) << "bank" << source;
        std::ofstream(dir/"src/film.mp4") << "loose";
        const std::string cmd = std::string("\"")+ME_PACK_TOOL+"\" --root \""+(dir/"src").string()+
                                "\" --out \""+pack.string()+"\" --verify";
        CHECK_EQ(std::system(cmd.c_str()),0);
        CHECK(mount_pack(pack,root));
    }
    ~Fixture() { unmount_pack(pack); fs::remove_all(dir); }
};
void check_retail_chapter(const char* path);

TEST(mepak_vfs_random_sequential_and_concurrent) {
    Fixture t;
    std::ifstream disk(t.pack,std::ios::binary);
    MpkHeader h;
    disk.read(reinterpret_cast<char*>(&h),sizeof h);
    CHECK_EQ(h.entries,3u);
    CHECK_EQ(h.payloads,2u);
    CHECK_EQ(h.blocks,4u);
    std::vector<std::string> names;
    CHECK(list_dir(t.root/"sub",&names) && names == std::vector<std::string>{"One.upk"});
    CHECK(!exists((t.root/"film.mp4").string()));
    auto f = File::open(t.root/"SUB/one.upk");
    auto raw = File::open(t.root/"audio.vap");
    CHECK(f && raw);
    if (!f || !raw) return;
    uint64_t base = 0;
    std::string physical;
    CHECK(!f->backing_slice(&physical,&base));
    CHECK(raw->backing_slice(&physical,&base) && physical == t.pack && base%4096 == 0);
    std::string text(t.source.size()+4,' ');
    CHECK_EQ(raw->read(text.data(),text.size()),text.size());
    CHECK(text == "bank"+t.source);
    CHECK_EQ(f->read(text.data(),text.size()),t.source.size());
    CHECK(text.substr(0,t.source.size()) == t.source);
    CHECK(!f->read(text.data(),1) && !f->seek(f->size()+1));
    CHECK(f->seek(block_size-1) && f->read(text.data(),3)==3 && text.substr(0,3)==t.source.substr(block_size-1,3));
    CHECK(!f->read_at(UINT64_MAX,text.data(),1) && !f->read_at(f->size(),text.data(),1));
    std::atomic<bool> valid{true};
    std::thread workers[4];
    unsigned seed = 0;
    for (auto& worker : workers) worker = std::thread([&,seed=++seed] {
        std::mt19937 rng(seed);
        std::string bytes(block_size+17,' ');
        for (int i = 0; i < 80; ++i) {
            const size_t start = rng()%t.source.size();
            const auto count = std::min(bytes.size(),t.source.size()-start);
            if (!f->read_at(start,bytes.data(),count) || t.source.compare(start,count,bytes,0,count)) valid = false;
        }
    });
    for (auto& worker : workers) worker.join();
    CHECK(valid.load());
    std::ofstream(t.root/"other.upk") << "override";
    CHECK(input(t.root/"other.upk").str()=="override");
    std::ofstream(t.root/"loose_files.flag");
    CHECK(mount_pack(t.pack,t.root));
    CHECK(!exists((t.root/"sub/One.upk").string()));
    CHECK(f->read_at(0,text.data(),1)); // open readers survive unmount
    if (auto* path = std::getenv("ME_MEPAK_FLIGHT")) check_retail_chapter(path);
}
TEST(mepak_vfs_rejects_bad_crc) {
    Fixture t;
    unmount_pack(t.pack);
    std::fstream disk(t.pack,std::ios::binary|std::ios::in|std::ios::out);
    MpkHeader h;
    disk.read(reinterpret_cast<char*>(&h),sizeof h);
    disk.seekg(sizeof h+h.entries*sizeof(MpkEntry));
    MpkPayload p{};
    for (unsigned i = 0; i < h.payloads && !p.codec; ++i)
        disk.read(reinterpret_cast<char*>(&p),sizeof p);
    CHECK(p.codec == 1);
    auto corrupt = [&](size_t at) {
        disk.seekg(at);
        auto ch = disk.get();
        disk.seekp(at);
        disk.put(char(ch^1));
        disk.flush();
    };
    corrupt(p.offset+block_size+5);
    CHECK(mount_pack(t.pack,t.root));
    auto f = File::open(t.root/"other.upk");
    char c;
    CHECK(f && !f->read_at(block_size,&c,1));
    unmount_pack(t.pack);
    corrupt(sizeof h+2);
    CHECK(!mount_pack(t.pack,t.root));
}

void check_retail_chapter(const char* path) {
    const auto* chapter = amr::campaign::chapter_for_id("SP01b");
    CHECK(chapter);
    if (!chapter) return;
    const auto folder = fs::path(path).replace_extension().string();
    CHECK(!fs::exists(folder));
    CHECK(mount_pack(path,folder));
    // Exercise the same install, ALC revision and VLP3 sidecar checks as
    // the Vita chapter menu, then hash every VSC through the archive.
    CHECK(amr::chapter_build_problem(*chapter,folder).empty());
    amr::vita::levels::Directory levels;
    std::string why;
    CHECK(levels.open(folder+"/levels.vlp",why) &&
          levels.matches(folder,chapter->persistent,chapter->zones.size(),why,true));
    unmount_pack(path);
}
} // namespace
