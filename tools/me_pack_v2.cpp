#include "mpk2.h"
#include <iostream>

using namespace amr::mpk2;
namespace {
int usage() {
    std::cerr << "me_pack_v2 --pack ROOT NEW_ARCHIVE [--list FILE] [--partition common|chapter|lang] [--lz4] [--transpose] [--zstd-cold] [--no-vsc-split]\n"
                 "           --verify ARCHIVE [ROOT [--list FILE]]\n"
                 "           --extract ARCHIVE NEW_DIRECTORY\n"
                 "           --stats ARCHIVE\n";
    return 2;
}
void print(const Stats& s) {
    std::cout << "verified=" << s.files << " logical=" << s.logical << " packed=" << s.packed << " index=" << s.index
              << " aliases=" << s.aliases << " alias_bytes=" << s.aliasBytes << " refs=" << s.refs
              << " extents=" << s.extents << " lz4=" << s.lz4 << " contiguous_wave_rows=" << s.waves;
    const char* names[] = {"raw", "lz4", "meta", "amb", "mesh", "wave", "s2", "s4", "s24", "zstd"};
    for (auto k : {Amb, Mesh, Wave, S2, S4, S24, Zstd})
        std::cout << " " << names[k] << "_units=" << s.units[k] << " " << names[k] << "_duplicates=" << s.reused[k]
                  << " " << names[k] << "_saved=" << s.saved[k];
    std::cout << '\n';
}
} // namespace
int main(int argc, char** argv) try {
#ifdef ME_PACK_BUILD_REVISION
    if (argc == 2 && std::string(argv[1]) == "--revision") {
        std::cout << ME_PACK_BUILD_REVISION << '\n';
        return 0;
    }
#endif
    if (argc < 3) return usage();
    std::string mode = argv[1];
    Options options;
    if (mode == "--pack" && argc >= 4) {
        options.root = argv[2];
        for (int i = 4; i < argc; ++i) {
            std::string flag = argv[i];
            if (flag == "--lz4")
                options.compress = true;
            else if (flag == "--no-vsc-split" && options.splitVsc)
                options.splitVsc = false;
            else if (flag == "--transpose")
                options.transpose = options.compress = true;
            else if (flag == "--zstd-cold")
                options.zstdCold = true;
            else if (flag == "--list" && i + 1 < argc && argv[i + 1][0])
                options.list = argv[++i];
            else if (flag == "--partition" && i + 1 < argc) {
                std::string value = argv[++i];
                if (value == "common")
                    options.partition = Common;
                else if (value == "chapter")
                    options.partition = Chapter;
                else if (value == "lang")
                    options.partition = Language;
                else
                    return usage();
            } else
                return usage();
        }
        pack(argv[3], options);
    } else if (mode == "--verify" &&
               (argc == 3 || argc == 4 || (argc == 6 && std::string(argv[4]) == "--list" && argv[5][0]))) {
        if (argc >= 4 && std::string(argv[3]) == "--no-vsc-split") return usage();
        if (argc >= 4) options.root = argv[3];
        if (argc == 6) options.list = argv[5];
        print(verify(argv[2], options));
    } else if (mode == "--stats" && argc == 3)
        print(verify(argv[2]));
    else if (mode == "--extract" && argc == 4)
        print(verify(argv[2], {}, argv[3]));
    else
        return usage();
    return 0;
} catch (const std::exception& e) {
    std::cerr << "MPK2: " << e.what() << '\n';
    return 1;
}
