#include "test.h"
#include "temp_dir.h"
#include "core/audio_data.h"
#include "core/config.h"
#include "core/package.h"
#include "core/me_language.h"
#include "core/texture.h"
#include "core/ui/picture_pack.h"
#include "core/vfs.h"
#include "../../tools/mpk2.h"
#include <fstream>
#include <cerrno>
#include "vita/me_characters.h"
#include "core/read_witness.h"

TEST(mpk2_clients_menu_pictures) {
    namespace fs = std::filesystem;
    amrtest::TempDir tmp("menu-pictures-XXXXXX");
    const auto root = fs::path(tmp.path);
    const auto src = root / "src";
    fs::create_directory(src);
    const auto path = (src / "menus.meup").generic_string();
    const auto archive = (root / "common.mpk2").generic_string();
    amr::ui::PictureSource base;
    base.path = "Menu.Logo";
    base.picture.width = base.picture.height = 4;
    base.picture.format = uint8_t(amr::TextureFormat::G8);
    base.picture.bytes = 16;
    base.data = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 255};
    auto french = base;
    french.path = "FRA:" + base.path;
    for (auto& byte : french.data) byte ^= 0xff;
    std::string error;
    amr::ui::PicturePack pack;
    auto check_image = [&](const amr::ui::PictureSource& expected) {
        const int index = pack.find(base.path);
        CHECK(index >= 0);
        if (index < 0) return;
        CHECK(expected.path == pack.name(index));
        std::vector<uint8_t> bytes(pack[index].bytes);
        CHECK(pack.read(index, bytes.data()));
        CHECK(bytes == expected.data);
    };
    enum class Input { Valid, Truncated, TrailingByte };
    for (auto input : {Input::Valid, Input::Truncated, Input::TrailingByte}) {
        CHECK(amr::ui::write_picture_pack(path, {base, french}, &error));
        if (input == Input::Valid) {
            CHECK(pack.open(path, &error));
            check_image(base);
            pack.close();
        } else {
            const auto size = fs::file_size(path);
            fs::resize_file(path, input == Input::Truncated ? size - 1 : size + 1);
        }
        amr::mpk2::pack(archive, {src, {}, amr::mpk2::Common});
        CHECK(fs::remove(path));
        CHECK(amr::vfs::mount_pack(archive, src.generic_string()));
        if (input == Input::Valid) {
            CHECK(pack.open(path, &error));
            CHECK_EQ(pack.size(), 2u);
            check_image(base);
            pack.set_language("FRA");
            check_image(french);
            pack.close();
        } else {
            error.clear();
            CHECK(!pack.open(path, &error));
            CHECK(!error.empty());
            CHECK(!pack.is_open());
            CHECK_EQ(pack.size(), 0u);
        }
        amr::vfs::unmount_pack(archive);
        CHECK(fs::remove(archive));
    }
}

TEST(mpk2_clients_weapon_listing) {
    namespace fs = std::filesystem;
    amrtest::TempDir tmp("weapon-error-XXXXXX");
    const auto root = fs::path(tmp.path);
    const auto dir = (root / "weapons").generic_string();
    errno = EIO;
    CHECK(amr::vita::me_cooked_weapons(dir).empty());
    fs::create_directory(dir);
    CHECK(amr::vita::me_cooked_weapons(dir).empty());
    fs::create_directory(root / "src");
    std::ofstream(root / "src/weapon-Test-1.vsk") << "data";
    const auto archive = (root / "bad.mpk2").string();
    amr::mpk2::pack(archive, {root / "src", {}});
    CHECK(amr::vfs::mount_pack(archive, dir));
    fs::resize_file(archive, amr::mpk2::headerSize);
    try {
        amr::vita::me_cooked_weapons(dir);
        CHECK(false);
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find(dir) != std::string::npos);
    }
    amr::vfs::unmount_pack(archive);
}

#ifdef ME_WITNESS_ACTIVE
#include "pkg_builder.h"
#include "witness_child.h"

TEST(mpk2_clients_package_witness) {
    namespace fs = std::filesystem;
    amrtest::TempDir tmp("package-trace-XXXXXX");
    if (std::getenv("ME_TEST_WITNESS_CHILD")) {
        const auto root = fs::path(tmp.path);
        fs::create_directory(root / "src");
        amrtest::PkgBuilder builder;
        builder.body(builder.add_export(0, 0, 0, "Test")).u32(1234);
        const auto bytes = builder.build();
        std::ofstream(root / "src/Trace.upk", std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        const auto archive = (root / "packed.bin").string();
        amr::mpk2::pack(archive, {root / "src", {}, amr::mpk2::Common, true});
        CHECK(amr::vfs::mount_pack(archive, (root / "view").generic_string()));
        for (auto path : {"src/Trace.upk", "view/Trace.upk"}) {
            auto pkg = amr::Package::load_file((root / path).generic_string(), amr::Package::Mode::kStream, nullptr);
            std::vector<uint8_t> body;
            CHECK(pkg && pkg->read_native_export(0, body) && body.size() == 4);
        }
        amr::vfs::unmount_pack(archive);
        return;
    }
    const auto log = tmp.path + "/trace.tsv";
    CHECK_EQ(amrtest::witness_child("mpk2_clients_package_witness", log, "package"), 0);
    for (auto folder : {"src", "view"}) {
        const std::string path = std::string("/") + folder + "/Trace.upk\t";
        const auto backing = std::string(folder) == "view" ? "\tmpk2\t" : "\tloose\t";
        for (auto layer : {"\tpackage\t", "\texport\t", "\trange\t"}) {
            std::ifstream input(log);
            bool seen = false;
            for (std::string line; std::getline(input, line);) {
                if (line.find(layer) == line.npos || line.find(path) == line.npos) continue;
                seen = true;
                CHECK(line.find(backing) != line.npos);
            }
            CHECK(seen);
        }
    }
}
#endif

TEST(mpk2_clients_card_error) {
    namespace fs = std::filesystem;
    amrtest::TempDir tmp("card-error-XXXXXX");
    const auto root = fs::path(tmp.path);
    auto write = [&](const char* path) {
        fs::create_directories((root / path).parent_path());
        std::ofstream(root / path) << "[Section]\nKey=Value\n";
    };
    write("src/file");
    write("audio/INT/audio.vap");
    write("Engine/Config/BaseEngine.ini");
    write("TdGame/Config/DefaultEngine.ini");
    for (auto owner : {"Engine","TdGame"}) {
        write((std::string(owner) + "/Localization/INT/Game.int").c_str());
    }
    write("TdGame/Localization/POR/Game.por");
    const auto archive = (root / "bad.mpk2").string();
    amr::mpk2::pack(archive, {root / "src", {}});
    amr::ConfigDb db;
    std::string error;
    const auto audio = (root / "audio").generic_string();
    CHECK(amr::me_voice_dir(audio, amr::MeHudLanguage::FRA) == audio + "/INT");
    CHECK(!amr::AudioBank::open(audio + "/FRA/audio.vap", error) && error.empty());
    CHECK(amr::load_pc_config(root.generic_string(), "POR", &db, &error, false));
    CHECK(amr::vfs::mount_pack(archive, audio + "/FRA"));
    fs::resize_file(archive, amr::mpk2::headerSize);
    try {
        amr::me_voice_dir(audio, amr::MeHudLanguage::FRA);
        CHECK(false);
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find("Cannot read voice") != std::string::npos);
    }
    CHECK(!amr::AudioBank::open(audio + "/FRA/audio.vap", error) && !error.empty());
    amr::vfs::unmount_pack(archive);
    fs::remove(archive);
    amr::mpk2::pack(archive, {root / "src", {}});
    CHECK(amr::vfs::mount_pack(archive, (root / "Engine/Localization/POR").generic_string()));
    fs::resize_file(archive, amr::mpk2::headerSize);
    CHECK(!amr::load_pc_config(root.generic_string(), "POR", &db, &error, false));
    CHECK(error == "cannot list Engine/Localization/POR");
    amr::vfs::unmount_pack(archive);
}

TEST(mpk2_clients_packed_package_budget) {
    namespace fs = std::filesystem;
    amrtest::TempDir tmp("package-budget-XXXXXX");
    const auto root = fs::path(tmp.path);
    fs::create_directory(root / "src");
    const auto path = (root / "view/chunk.upk").generic_string();
    std::ofstream(root / "src/chunk.upk", std::ios::binary) << std::string(65536, 'X') << 'Y';
    const auto archive = (root / "packages.mpk2").string();
    amr::mpk2::pack(archive, {root / "src", {}, amr::mpk2::Common, true});
    CHECK(amr::vfs::mount_pack(archive, (root / "view").generic_string()));
    auto next_fd = [&]() {
        FILE* file = std::fopen((root / "probe").string().c_str(), "wb");
        if (!file) throw std::runtime_error("descriptor probe");
        int fd = fileno(file);
        std::fclose(file);
        return fd;
    };
    const int initial = next_fd();
    std::vector<std::unique_ptr<amr::PackageFile>> readers;
    for (unsigned i = 0; i < 36; ++i) {
        readers.push_back(amr::PackageFile::open(path, nullptr));
        CHECK(readers.back() && amr::PackageFile::counts().live_open_files <= 24);
    }
    for (auto& reader : readers) {
        char c = 0;
        CHECK(reader && reader->read(65536, &c, 1) && c == 'Y');
        CHECK(reader && reader->read(0, &c, 1) && c == 'X');
    }
    CHECK_EQ(amr::PackageFile::counts().live_open_files, 24u);
    CHECK_EQ(next_fd(), initial);
    readers.clear();
    CHECK_EQ(amr::PackageFile::counts().live_open_files, 0u);
    CHECK_EQ(next_fd(), initial);
    amr::vfs::unmount_pack(archive);
}
